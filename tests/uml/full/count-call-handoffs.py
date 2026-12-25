#!/usr/bin/env python3
"""Observe a bounded sample of scheduler hints on a separate diagnostic boot."""
from pathlib import Path
import sys

p = Path(sys.argv[1]) / "execute.c"
s = p.read_text()
edits = [
    ('bool harmosail_recent_code_call(CPU *cpu, u64 pc)', '''#include <stdio.h>
static _Thread_local struct {
    u64 target, generation;
    unsigned countdown, sequence;
    bool pending;
} call_probe;
bool harmosail_recent_code_call(CPU *cpu, u64 pc)'''),
    ('return bytes && harmosail_code_stamp && harmosail_code_stamp(d->call_generation, page, bytes);',
     '''if (!bytes || !harmosail_code_stamp || !harmosail_code_stamp(d->call_generation, page, bytes)) return false;
    if (!call_probe.countdown) {
        call_probe.sequence = call_probe.sequence * 1664525U + 1013904223U;
        call_probe.countdown = 32 + (call_probe.sequence >> 26);
        call_probe.target = pc;
        call_probe.generation = d->call_generation;
        call_probe.pending = true;
        fprintf(stderr, "\\nHS_CALL_HINT\\n");
    }
    --call_probe.countdown;
    return true;'''),
    ('\t\tint reason;', '''        bool observe_call = call_probe.pending && call_probe.target == regs->pc &&
                            call_probe.generation == generation;
        call_probe.pending = false;
        int reason;'''),
    ('unsigned long entered = harmosail_aot_enters();', '''unsigned long entered = harmosail_aot_enters();
            if (observe_call) fprintf(stderr, "\\nHS_CALL_REENTRY %s\\n", entered ? "progress" : "no-progress");'''),
]
for old, new in edits:
    if s.count(old) != 1:
        raise ValueError(old)
    s = s.replace(old, new)
p.write_text(s)
