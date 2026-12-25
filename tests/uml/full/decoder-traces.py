#!/usr/bin/env python3
"""Sample actual handler sequences, including traces cut short by dispatch exit."""
from collections import Counter, defaultdict
from pathlib import Path
import re
import sys

def instrument(directory):
    p = directory / "predecode.c"
    s = p.read_text()
    replacements = {
        '#include "predecode.h"': '#include "predecode.h"\n#include "decoder-trace.h"',
        '    u64 pc = c->pc, current;': '''    struct DecoderTrace trace = {0};
    static _Thread_local unsigned remaining = 131071, random_state = 0x31fc73;
    u64 pc = c->pc, current;''',
        '        goto *pd_tab[e->op];': r'''        if (UNLIKELY(--remaining == 0 || trace.count)) { \
            if (!remaining) { \
                random_state = random_state * 1664525U + 1013904223U; \
                remaining = 65536U + (random_state >> 15); \
            } \
            trace_decoder_entry(&trace, e, current); \
        } \
        goto *pd_tab[e->op];''',
        '\nleave:\n': '\nleave:\n    write_decoder_trace(&trace);\n',
    }
    for old, new in replacements.items():
        if s.count(old) != 1:
            raise ValueError(f"unexpected diagnostic source at {old}")
        s = s.replace(old, new)
    p.write_text(s)
    (directory / "decoder-trace.h").write_bytes(Path(__file__).with_name("decoder-trace.h").read_bytes())

def report(log, header):
    source = re.sub(r"/\*.*?\*/", "", header.read_text(), flags=re.S)
    enum = re.search(r"enum\s*\{\s*(PD_GENERIC\s*=\s*0,.*?)\};", source, re.S)[1]
    names = [s.strip().split("=")[0].strip() for s in enum.split(",") if s.strip()]
    assert len(names) <= 256 and all(re.fullmatch(r"PD_\w+", s) for s in names)
    def name(slot):
        return names[slot % 256][3:] + ("/SP" if slot >= 256 else "")
    lengths, pairs, triples = defaultdict(Counter), defaultdict(Counter), defaultdict(Counter)
    stack_pairs = Counter()
    phase = None
    for line in log.read_text(errors="replace").splitlines():
        if line.startswith("HS_PHASE_"):
            phase = {"HS_PHASE_INSTALL":"install", "HS_PHASE_HELP":"help"}.get(line)
        if not phase or not line.startswith("HS_DECODER_TRACE "):
            continue
        n, linear, *slots = map(int, line.split()[1:])
        assert n in (1, 2, 3) and len(slots) == 3
        lengths[phase][n] += 1
        ops = tuple(map(name, slots[:n]))
        if n >= 2 and linear & 1:
            pairs[phase][ops[:2]] += 1
            if all(s.endswith("/SP") for s in ops[:2]): stack_pairs[phase] += 1
        if n == 3 and linear == 3: triples[phase][ops] += 1
    for phase in ("install", "help"):
        total = sum(lengths[phase].values())
        if not total or not triples[phase]: raise ValueError(f"missing {phase} samples")
        print("DECODER_TRACE", phase, "samples", total, "lengths", sorted(lengths[phase].items()),
              "linear-first-pairs", sum(pairs[phase].values()), "stack-first-pairs", stack_pairs[phase])
        print("DECODER_PAIRS", phase, pairs[phase].most_common(12))
        print("DECODER_TRIPLES", phase, triples[phase].most_common(10))

if __name__ == "__main__":
    if sys.argv[1] == "instrument":
        instrument(Path(sys.argv[2]))
    elif sys.argv[1] == "report":
        report(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        raise SystemExit("expected instrument DIRECTORY or report LOG HEADER")
