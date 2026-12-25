#!/usr/bin/env python3
"""Measure decoded runs in the pinned Node scanner, without logging guest data."""
from collections import Counter
from pathlib import Path
import re
import struct
import subprocess
import sys

SYMBOL = "_ZN2v88internal7Scanner4NextEv"


def instrument(directory, node):
    listing = subprocess.check_output(["llvm-nm", "-S", str(node)], text=True)
    [(start, size)] = re.findall(r"^(\w+)\s+(\w+)\s+[tT] " + SYMBOL + "$", listing, re.M)
    start, size = int(start, 16), int(size, 16)
    with node.open("rb") as f:
        h = f.read(64)
        assert h[:6] == b"\x7fELF\x02\x01" and struct.unpack_from("<HH", h, 16) == (2, 183)
        off = struct.unpack_from("<Q", h, 32)[0]
        stride, count = struct.unpack_from("<HH", h, 54)
        low, high = start & ~4095, (start + size + 4095) & ~4095
        for i in range(count):
            f.seek(off + i * stride)
            kind, flags, pos, va, _, length, _, _ = struct.unpack("<II6Q", f.read(56))
            if kind == 1 and flags & 1 and va <= low and high <= va + length:
                f.seek(pos + low - va)
                pages = f.read(high - low)
                break
        else:
            raise ValueError("scanner outside executable segment")
    (directory / "scanner-image.h").write_text(
        f"#define SCAN_START {start}ULL\n#define SCAN_SIZE {size}U\n"
        + "static const unsigned char scan_pages[] = {" + ",".join(map(str, pages)) + "};\n")
    p = directory / "predecode.c"
    s = p.read_text()
    for old, new in [
        ('#include "predecode.h"', '#include "predecode.h"\n#include "scanner-spans.h"'),
        ('    u64 pc = c->pc, current;', '    struct ScanSpan span = {0};\n    u64 pc = c->pc, current;'),
        ('        goto *pd_tab[e->op];', '        scan_visit(&span, current, code.host); \\\n        goto *pd_tab[e->op];'),
        ('\nleave:\n', '\nleave:\n    scan_finish(&span);\n'),
    ]:
        if s.count(old) != 1:
            raise ValueError(old)
        s = s.replace(old, new)
    p.write_text(s)
    (directory / "scanner-spans.h").write_bytes(Path(__file__).with_suffix(".h").read_bytes())
    print(f"SCANNER_FIXTURE {start:#x} {size:#x}")


def report(log):
    phase = None
    spans = {p: Counter() for p in ("install", "help")}
    bins = {p: Counter() for p in spans}
    zones = {p: Counter() for p in spans}
    for line in log.read_text(errors="replace").splitlines():
        if line.startswith("HS_PHASE_"):
            phase = {"HS_PHASE_INSTALL": "install", "HS_PHASE_HELP": "help"}.get(line)
        if phase and line.startswith("HS_SCAN_ZONE "):
            zone, _, ticks = map(int, line.split()[1:])
            zones[phase][zone] += ticks
        if phase and line.startswith("HS_SCAN "):
            start, end, count, ticks, hz = map(int, line.split()[1:])
            spans[phase]["samples"] += 1
            spans[phase]["handlers"] += count
            spans[phase]["ns"] += ticks * 1000000000 // hz
            bins[phase][start, end] += ticks
    for phase, totals in spans.items():
        if not totals["samples"]:
            raise ValueError("no scanner spans in " + phase)
        print("SCANNER", phase, dict(totals))
        total = sum(bins[phase].values())
        if not zones[phase]:
            raise ValueError("no region timings in " + phase)
        print(f"SCANNER_ZONE_COVERAGE {phase} {sum(zones[phase].values())/total:.2%}")
        for zone, ticks in zones[phase].most_common(12):
            print(f"SCANNER_ZONE {phase} +0x{zone:x}..+0x{zone+63:x} {ticks/total:.2%}")
        for (start, end), ticks in bins[phase].most_common(12):
            print(f"SCANNER_PATH {phase} +0x{start:x}..+0x{end:x} {ticks/total:.2%}")


if __name__ == "__main__":
    if sys.argv[1] == "instrument":
        instrument(*map(Path, sys.argv[2:]))
    else:
        report(Path(sys.argv[2]))
