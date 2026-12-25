// SPDX-License-Identifier: GPL-2.0-only
#include <sched.h>
#include <stdint.h>
#include "el0_epoch.h"

/* Each carrier is the only writer of its epoch. Odd identifies a bounded
 * EL0 dispatch that can still hold RAM, page-table or device-view pointers.
 * Even means the carrier has dropped all translations from that dispatch. */
static uint64_t epochs[CONFIG_NR_CPUS];
void harmosail_el0_begin(int cpu)
{
	__atomic_fetch_add(&epochs[cpu], 1, __ATOMIC_SEQ_CST);
}
void harmosail_el0_end(int cpu)
{
	/* Also called when an embedding stop unwinds directly to a native stack. */
	if (__atomic_load_n(&epochs[cpu], __ATOMIC_RELAXED) & 1)
		__atomic_fetch_add(&epochs[cpu], 1, __ATOMIC_SEQ_CST);
}
void harmosail_el0_synchronize(int cpu)
{
	/* Publish changed PTEs before sampling readers. Later dispatches walk
	 * the updated tables. Earlier readers must retire before frames or a
	 * removed device mapping can be reused. No carrier waits on itself. */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	for (int i = 0; i < CONFIG_NR_CPUS; ++i) {
		if (i == cpu) continue;
		uint64_t epoch = __atomic_load_n(&epochs[i], __ATOMIC_SEQ_CST);
		if (epoch & 1)
			while (__atomic_load_n(&epochs[i], __ATOMIC_ACQUIRE) == epoch)
				sched_yield();
	}
}
