#!/usr/bin/env python3
"""Group flat line samples by the nearest source label in pd_run."""
import collections
import re
import sys
from pathlib import Path

report, source = map(Path, sys.argv[1:])
labels = {}
current = "dispatch setup"
source_lines = source.read_text().splitlines()
for lineno, line in enumerate(source_lines, 1):
    match = re.match(r"^(L_\w+|leave):", line)
    if match:
        current = match[1]
    labels[lineno] = current

samples = collections.Counter()
unresolved = 0
memory_handlers = {"L_LDR64U", "L_LDP64", "L_STP64"}
handler_lines = collections.Counter()
helper_lines = collections.Counter()
memory_source = source.with_name("execute.c").read_text().splitlines()
for line in report.read_text().splitlines():
    helper = re.match(r"\s*(\d+)\s+.*?\b(cached_transfer|cached_pair|translation|cached_address|harmosail_el0_page|harmosail_read_pair|harmosail_write_pair|read_pair_slow|write_pair_slow|transfer|mem_read|mem_write)\b.*?execute\.c:(\d+)", line)
    if helper and int(helper[1]) and 0 < int(helper[3]) <= len(memory_source):
        helper_lines[helper[2], int(helper[3])] += int(helper[1])
    match = re.match(r"\s*(\d+)\s+.*?\bpd_run\b.*?predecode\.c:(\d+)", line)
    if match:
        count, lineno = map(int, match.groups())
        label = labels.get(lineno)
        if label is None:
            # Optimized dispatch code can legitimately have DWARF line zero.
            unresolved += count
        else:
            samples[label] += count
            if label in memory_handlers and count:
                handler_lines[label, lineno] += count
mapped = sum(samples.values())
print(f"pd_run flat samples mapped to source: {mapped}; unresolved predecode.c lines: {unresolved}")
if not mapped:
    # Preserve the profiler's line notation to diagnose missing DWARF data.
    print("\n".join(line for line in report.read_text().splitlines() if "pd_run" in line)[:1500])
else:
    for label, count in samples.most_common(12):
        print(f"decoder label {label}: {count} samples ({count/mapped:.1%} of mapped pd_run)")


# A macro line can represent several machine operations. Keep the original
# text and flat counts so shared dispatch and mixed lines remain identifiable.
for name, counts, lines in (("handler", handler_lines, source_lines),
                            ("memory helper", helper_lines, memory_source)):
    print(f"{name} resolved flat samples: {sum(counts.values())}")
    for (function, lineno), count in counts.most_common(20):
        print(f"{name} source {function}:{lineno}: {count} samples | {lines[lineno - 1].strip()}")
