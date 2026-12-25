"""Summarize both replications and the user's 50% full-command threshold."""
from pathlib import Path
import json
import math
import sys

expected = ("fetch-victim", "pc-sets", "lazy-state", "entry-cache", "known-binding",
            "zero-branch", "two-workers", "semispace", "readahead", "writeback",
            "immutable-groups", "cli-libraries", "tier1", "tier2",
            "writeback-tier1", "writeback-tier2", "aa")
groups = {}
for path in Path(sys.argv[1]).glob("matrix-*.json"):
    row = json.loads(path.read_text())
    name = row["study"].removeprefix("shipping-")
    key = (name, row["repeat"])
    if key in groups or name not in expected or key[1] not in ("A", "B"):
        raise ValueError(f"unexpected study or replication {key}")
    groups[key] = row["measurements"]

print("### Full command benchmarks on ARM64\n")
print("Seconds per command, reference → candidate. Each cell contains the medians of four interleaved fresh boots. "
      "A and B are independent runners. Qualification requires both commands to take at most half as long on both runners.\n")
print("| Study | Install A | Install B | Help A | Help B | Meets target |")
print("| --- | ---: | ---: | ---: | ---: | --- |")
for name in expected:
    cells = []
    qualifies = True
    for metric in ("install", "help"):
        for repeat in ("A", "B"):
            data = groups[name, repeat][metric]
            baseline, candidate = data["reference"], data["candidate"]
            if not all(math.isfinite(x) and x > 0 for x in (baseline, candidate)):
                raise ValueError((name, repeat, metric, data))
            cells.append(f"{baseline:.3f} → {candidate:.3f}")
            qualifies &= candidate <= baseline / 2
    verdict = "A/A control" if name == "aa" else ("Yes" if qualifies else "No")
    print("| " + " | ".join([name, *cells, verdict]) + " |")
