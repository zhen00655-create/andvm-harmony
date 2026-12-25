"""Attribute sampled guest PCs to exported functions of the verified Node ELF."""
from bisect import bisect_right
from collections import Counter
from pathlib import Path
import re
import subprocess
import sys

binary, maps, log = sys.argv[1:]
phdrs = subprocess.check_output(["readelf", "-lW", binary], text=True)
segments = []
for line in phdrs.splitlines():
    parts = line.split()
    if parts and parts[0] == "LOAD" and "E" in parts[6:-1]:
        offset, va, _, size = map(lambda s: int(s, 16), parts[1:5])
        segments.append((offset, offset + size, va))

ranges = set()
for line in Path(maps).read_text().splitlines():
    hit = re.match(r"^([\da-f]+)-([\da-f]+) r-x. ([\da-f]+) ", line)
    if hit:
        ranges.add(tuple(int(x, 16) for x in hit.groups()))
if not ranges or not segments:
    raise SystemExit("No executable Node mappings or ELF segments")

symbols = []
rows = subprocess.check_output(["nm", "-n", "-S", "-C", "--defined-only", binary], text=True)
for row in rows.splitlines():
    parts = row.split(maxsplit=3)
    if len(parts) == 4 and parts[2] in ("t", "T", "w", "W"):
        addr, size = (int(s, 16) for s in parts[:2])
        symbols.append((addr, addr + size, parts[3]))
symbols.sort()
starts = [s[0] for s in symbols]
counts = Counter()
total = matched = 0
for word in re.findall(r"^HARMOSAIL_GUEST_PC ([\da-f]+)$", Path(log).read_text(errors="replace"), re.M):
    pc = int(word, 16)
    total += 1
    offsets = {off + pc - lo for lo, hi, off in ranges if lo <= pc < hi}
    if len(offsets) != 1:
        continue
    offset = offsets.pop()
    for start, end, va in segments:
        if start <= offset < end:
            addr = va + offset - start
            index = bisect_right(starts, addr) - 1
            if index >= 0 and addr < symbols[index][1]:
                matched += 1
                counts[symbols[index][2]] += 1
            break
if not total:
    raise SystemExit("No guest PC samples")
print(f"Guest EL0 entry samples: {total}, attributable to Node ELF symbols: {matched}")
for name, count in counts.most_common(15):
    print(f"{count:6d} {100 * count / total:5.1f}% {name[:145]}")
