// SPDX-License-Identifier: GPL-2.0-only
#ifndef HARMOSAIL_CARRIER_EVENTS_H
#define HARMOSAIL_CARRIER_EVENTS_H

/* Owned by the cooperative UML host port. Clock events are addressed by
 * Linux CPU number. Device descriptors are polled only by the boot CPU. */
int harmosail_take_tick(int cpu, unsigned long long now);
int harmosail_take_device_wake(int cpu);
#endif
