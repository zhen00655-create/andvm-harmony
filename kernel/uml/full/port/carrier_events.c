// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <pthread.h>
#include "carrier_events.h"

#ifndef CONFIG_NR_CPUS
#define CONFIG_NR_CPUS 1
#endif

/* os_nsecs is provided by the host clock, or by the deterministic host test. */
extern long long os_nsecs(void);
static _Thread_local int irq_enabled = 1;
int um_get_signals(void) { return irq_enabled; }
void block_signals(void) { irq_enabled = 0; }
void unblock_signals(void) { irq_enabled = 1; }
int um_set_signals(int on)
{
	int old = irq_enabled;
	irq_enabled = !!on;
	return old;
}
int um_set_signals_trace(int on) { return um_set_signals(on); }
void block_signals_hard(void) { block_signals(); }
void unblock_signals_hard(void) { unblock_signals(); }

struct clock_event {
	unsigned long long deadline, period;
};
static struct clock_event clocks[CONFIG_NR_CPUS];
static pthread_mutex_t clock_lock = PTHREAD_MUTEX_INITIALIZER;
static int device_wake;

void send_sigio_to_self(void)
{
	__atomic_store_n(&device_wake, 1, __ATOMIC_RELEASE);
}

int harmosail_take_device_wake(int cpu)
{
	if (cpu != 0 || !irq_enabled || !__atomic_load_n(&device_wake, __ATOMIC_ACQUIRE))
		return 0;
	return __atomic_exchange_n(&device_wake, 0, __ATOMIC_ACQ_REL);
}

static int program(int cpu, unsigned long long deadline, unsigned long long period)
{
	if ((unsigned)cpu >= CONFIG_NR_CPUS) return -EINVAL;
	pthread_mutex_lock(&clock_lock);
	clocks[cpu].period = period;
	__atomic_store_n(&clocks[cpu].deadline, deadline, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&clock_lock);
	return 0;
}

/* The table starts disarmed and a native kernel instance boots only once.
 * Secondary registration must not reset a live boot-CPU timer. */
int os_timer_create(void) { return 0; }
int os_timer_set_interval(int cpu, unsigned long long ns)
{
	return ns ? program(cpu, os_nsecs() + ns, ns) : -EINVAL;
}
int os_timer_one_shot(int cpu, unsigned long long ns)
{
	return program(cpu, os_nsecs() + ns, 0);
}
void os_timer_disable(int cpu) { program(cpu, 0, 0); }

int harmosail_take_tick(int cpu, unsigned long long now)
{
	if (!irq_enabled || (unsigned)cpu >= CONFIG_NR_CPUS) return 0;
	struct clock_event *clock = &clocks[cpu];
	unsigned long long due = __atomic_load_n(&clock->deadline, __ATOMIC_ACQUIRE);
	if (!due || now < due) return 0;

	/* Another CPU may reprogram or disable this clock before we claim it. */
	pthread_mutex_lock(&clock_lock);
	due = __atomic_load_n(&clock->deadline, __ATOMIC_RELAXED);
	int expired = due && now >= due;
	if (expired)
		__atomic_store_n(&clock->deadline, clock->period ? now + clock->period : 0, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&clock_lock);
	return expired;
}
