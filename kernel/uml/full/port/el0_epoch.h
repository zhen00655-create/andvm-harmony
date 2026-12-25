// SPDX-License-Identifier: GPL-2.0-only
#ifndef HARMOSAIL_EL0_EPOCH_H
#define HARMOSAIL_EL0_EPOCH_H
void harmosail_el0_begin(int cpu);
void harmosail_el0_end(int cpu);
void harmosail_el0_synchronize(int cpu);
#endif
