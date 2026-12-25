#!/usr/bin/env python3
"""Attribute sampled signed branch exits to the next engine within the same batch."""
from collections import Counter, defaultdict
from pathlib import Path
from statistics import median
import sys


def instrument(path):
    source = path.read_text()
    replacements = [
        ("#include <algorithm>", "#include <algorithm>\n#include <cstdio>"),
        ("    unsigned count = 0;\n    // Amortize", """    // Diagnostic builds sample attempts before the outcome is known. No
    // pointers, opcodes or guest PCs leave this public synthetic guest.
    auto thread_ns = []() -> uint64_t {
        timespec ts{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        return uint64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
    };
    static thread_local unsigned until_sample = 2048, rng = 0x344faa93;
    uint64_t branch_end = 0, signed_ns = 0;
    unsigned branch_charge = 0;
    auto finish_branch = [&](const char *route, uint64_t next_start) {
        if (!branch_end) return;
        std::fprintf(stderr, "\\nHS_BRANCH_ROUTE %s %u %llu %llu\\n", route, branch_charge,
                     (unsigned long long)signed_ns, (unsigned long long)(next_start - branch_end));
        branch_end = 0;
    };
    unsigned count = 0;
    // Amortize"""),
        ("            if (harmosail::aot::run(", """            const bool sample = --until_sample == 0;
            if (sample) {
                rng = rng * 1664525U + 1013904223U;
                until_sample = 1024U + (rng >> 21);
            }
            const auto before = (sample || branch_end) ? thread_ns() : 0;
            if (harmosail::aot::run("""),
        ("                const bool step = reason", """                const auto after = sample ? thread_ns() : 0;
                const bool following = branch_end != 0;
                finish_branch(charged || pc != cpu.pc ? "signed-progress" : "signed-zero", before);
                // Exclude neighboring observations to keep fprintf out of intervals.
                if (sample && !following && reason == harmosail::aot::ExitReason::branch) {
                    branch_end = after;
                    signed_ns = after - before;
                    branch_charge = charged;
                }
                const bool step = reason"""),
        ("        const auto event = gadget::execute_preserving_native_fp_environment", """        if (branch_end) finish_branch("gadget-attempt", thread_ns());
        const auto event = gadget::execute_preserving_native_fp_environment"""),
        ("    gadget::restore_native_fp_environment(cpu);", """    if (branch_end) {
        const char *route = result == HARMOSAIL_BLOCK_COLD ? "cold-decoder" :
                            result == 0 ? "one-decoder" :
                            result == DARWIN_UML_EVENT_INTERRUPT ? "kernel-poll" : "kernel-event";
        finish_branch(route, thread_ns());
    }
    gadget::restore_native_fp_environment(cpu);"""),
    ]
    for before, after in replacements:
        if source.count(before) != 1:
            raise ValueError(f"unexpected bridge layout at {before}")
        source = source.replace(before, after)
    path.write_text(source)


def report(path):
    phase = None
    rows = defaultdict(list)
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("HS_PHASE_"):
            phase = {"HS_PHASE_INSTALL": "install", "HS_PHASE_HELP": "help"}.get(line)
        if phase and line.startswith("HS_BRANCH_ROUTE "):
            _, route, charge, run, gap = line.split()
            rows[phase, route].append((int(charge), int(run), int(gap)))
    for phase in ("install", "help"):
        totals = Counter({route: len(v) for (p, route), v in rows.items() if p == phase})
        if not totals:
            raise ValueError("missing " + phase)
        for route, size in totals.most_common():
            charge, run, gap = zip(*rows[phase, route])
            print(f"BRANCH_ROUTE {phase} {route} n={size} pct={size/sum(totals.values()):.1%} "
                  f"median_charge={median(charge):g} median_signed_ns={median(run):g} "
                  f"median_gap_ns={median(gap):g} sum_gap_ns={sum(gap)}")


if __name__ == "__main__":
    {"instrument": instrument, "report": report}[sys.argv[1]](Path(sys.argv[2]))
