#!/usr/bin/env python3
"""Match only sampled public-fixture code digests, without emitting guest memory or PCs."""
from collections import Counter, defaultdict
from bisect import bisect_right
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys

serial, root = map(Path, sys.argv[1:3])
samples = {name: Counter() for name in ("install", "help")}
decoder = len(sys.argv) > 3 and sys.argv[3] == "--decoder"
routes = {name: Counter() for name in samples}
phase = None
for line in serial.read_text().splitlines():
    if line.startswith("HS_PHASE_"):
        phase = {"HS_PHASE_INSTALL": "install", "HS_PHASE_HELP": "help"}.get(line)
    elif phase:
        if decoder:
            match = re.fullmatch(r"HS_DECODE_PAGE ([0-9a-f]{64}) (\d+) ([01])(?: (single|cold|other) ([a-z-]+))?", line)
            if match:
                digest, offset, proven, source, status = match.groups()
                if source: routes[phase][source, status] += 1
                assert 0 <= int(offset) < 4096 and int(offset) % 4 == 0
                samples[phase][digest, int(offset), int(proven)] += 1
        elif match := re.fullmatch(r"HS_MISSING_TEXT ([0-9a-f]{64})", line):
            samples[phase][match[1], 0, 1] += 1
wanted = {digest for counts in samples.values() for digest, _, _ in counts}
assert all(samples.values()), "no code-page samples for a CLI phase"
owners = defaultdict(set)
seen = set()
for directory in (root / "usr/bin", root / "usr/lib/aarch64-linux-gnu", root / "opt/node/bin"):
    for path in sorted(directory.glob("*")):
        if not path.is_file(): continue
        resolved = path.resolve()
        if not resolved.is_relative_to(root.resolve()) or resolved in seen: continue
        seen.add(resolved)
        with resolved.open("rb") as binary:
            header = binary.read(64)
            if len(header) < 64 or header[:6] != b"\x7fELF\x02\x01": continue
            if struct.unpack_from("<H", header, 18)[0] != 183: continue
            phoff = struct.unpack_from("<Q", header, 32)[0]
            size, count = struct.unpack_from("<HH", header, 54)
            for index in range(count):
                binary.seek(phoff + index * size)
                kind, flags, offset, address, _, length, _, _ = struct.unpack("<II6Q", binary.read(56))
                if kind != 1 or not (flags & 1) or not length: continue
                for pos in range(offset & ~4095, offset + length, 4096):
                    binary.seek(pos)
                    digest = hashlib.sha256(binary.read(4096).ljust(4096, b"\0")).hexdigest()
                    if digest in wanted: owners[digest].add((resolved.name, address + pos - offset))
symbols = []
if decoder:
    listing = subprocess.check_output(["llvm-nm", "--numeric-sort", "--print-size", "--demangle", "--defined-only",
                                       root / "opt/node/bin/node"], text=True)
    for row in listing.splitlines():
        fields = row.split(maxsplit=3)
        if len(fields) == 4 and fields[2] in ("T", "t", "W", "w") and int(fields[1], 16):
            symbols.append((int(fields[0], 16), int(fields[1], 16), fields[3]))
    symbols.sort()
starts = [a for a, _, _ in symbols]
for phase, counts in samples.items():
    totals, functions = Counter(), Counter()
    for (digest, offset, proven), count in counts.items():
        hits = owners[digest]
        names = {name for name, _ in hits}
        image = next(iter(names)) if len(names) == 1 else ("shared-by-multiple-images" if names else "unattributed")
        label = (image, "proven" if proven else "unproven") if decoder else image
        totals[label] += count
        if decoder and image == "node" and len(hits) == 1:
            address = next(iter(hits))[1] + offset
            index = bisect_right(starts, address) - 1
            if index >= 0 and address < starts[index] + symbols[index][1]:
                functions[symbols[index][2][:140]] += count
    print("DECODER_PAGES" if decoder else "IMMUTABLE_MISSES", phase, sum(counts.values()), totals.most_common(15))
    if decoder:
        if routes[phase]: print("DECODER_ROUTES", phase, sum(routes[phase].values()), routes[phase].most_common())
        print("DECODER_NODE_SYMBOLS", phase, sum(functions.values()), functions.most_common(10))
