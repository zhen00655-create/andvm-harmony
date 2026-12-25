// SPDX-License-Identifier: GPL-2.0-only
// Diagnostic include for the public ARM64 CLI fixture's compact predecoder.
#include <stdio.h>
struct DecoderTrace {
    unsigned count, linear, slots[3];
    u64 previous_pc;
};
static void write_decoder_trace(struct DecoderTrace *s)
{
    if (!s->count) return;
    fprintf(stderr, "\nHS_DECODER_TRACE %u %u %u %u %u\n",
            s->count, s->linear, s->slots[0], s->slots[1], s->slots[2]);
    s->count = s->linear = 0;
}
static void trace_decoder_entry(struct DecoderTrace *s, const PDEnt *e, u64 pc)
{
    if (s->count && s->previous_pc + 4 == pc) s->linear |= 1U << (s->count - 1);
    s->previous_pc = pc;
    s->slots[s->count++] = e->op + ((e->rn == 31 &&
            (e->op == PD_LDP64 || e->op == PD_STP64)) ? 256U : 0);
    if (s->count == 3) write_decoder_trace(s);
}
