// SPDX-License-Identifier: GPL-2.0-only
/* One host pthread per secondary Linux CPU. The boot CPU already owns the
 * caller's pthread. Linux changes guest task stacks within these carriers. */
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <kern_util.h>
#include <longjmp.h>
#include <skas.h>
#include <smp.h>
#include "internal.h"
#include "host.h"
#include "el0_epoch.h"

struct secondary {
	int cpu;
	pthread_t thread;
	int started;
	clockid_t clock_id;
	int clock_live;
	long long retired_us;
	jmp_buf native_stack;
};
static struct secondary secondaries[CONFIG_NR_CPUS];
static _Thread_local struct secondary *local;
static unsigned int pending[CONFIG_NR_CPUS], sequence[CONFIG_NR_CPUS];
static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t state_changed = PTHREAD_COND_INITIALIZER;
static int ending, result;
int uml_curr_cpu(void) { return local ? local->cpu : 0; }
int darwin_carrier_cpu(void) { return uml_curr_cpu(); }
void os_init_smp(void) {}

void set_sigstack(void *address, int size)
{
	if (!address && !size) return;
	if (!address || size <= 0) harmosail_end(-EINVAL);
	stack_t stack = { .ss_sp = address, .ss_size = (size_t)size };
	if (sigaltstack(&stack, NULL)) harmosail_end(-errno);
}

static long long cpu_microseconds(clockid_t clock)
{
	struct timespec value;
	return clock_gettime(clock, &value) ? -1 :
		(long long)value.tv_sec * 1000000 + value.tv_nsec / 1000;
}

long long harmosail_secondary_cpu_us(void)
{
	long long total = 0;
	pthread_mutex_lock(&state_lock);
	for (int cpu = 1; cpu < CONFIG_NR_CPUS; ++cpu) {
		const struct secondary *carrier = &secondaries[cpu];
		long long sample = carrier->clock_live ?
			cpu_microseconds(carrier->clock_id) : carrier->retired_us;
		if (sample < 0) { total = -1; break; }
		total += sample;
	}
	pthread_mutex_unlock(&state_lock);
	return total;
}

static void *run_secondary(void *argument)
{
	local = argument;
	pthread_mutex_lock(&state_lock);
	local->clock_live = pthread_getcpuclockid(pthread_self(), &local->clock_id) == 0;
	if (!local->clock_live) local->retired_us = -1;
	pthread_mutex_unlock(&state_lock);
	block_signals();
	if (!UML_SETJMP(&local->native_stack))
		uml_start_secondary(local);
	pthread_mutex_lock(&state_lock);
	if (local->clock_live) local->retired_us = cpu_microseconds(local->clock_id);
	local->clock_live = 0;
	pthread_mutex_unlock(&state_lock);
	return NULL;
}

int os_start_cpu_thread(int cpu)
{
	if (cpu <= 0 || cpu >= uml_ncpus || cpu >= CONFIG_NR_CPUS) return -EINVAL;
	struct secondary *carrier = &secondaries[cpu];
	if (carrier->started) return -EALREADY;
	carrier->cpu = cpu;
	int error = pthread_create(&carrier->thread, NULL, run_secondary, carrier);
	if (!error) carrier->started = 1;
	return -error;
}

int os_send_ipi(int cpu, int vector)
{
	if ((unsigned)cpu >= (unsigned)uml_ncpus || (unsigned)vector >= 32) return -EINVAL;
	__atomic_fetch_or(&pending[cpu], 1U << vector, __ATOMIC_RELEASE);
	__atomic_add_fetch(&sequence[cpu], 1, __ATOMIC_RELEASE);
	return 0;
}
void os_raise_local_ipi(int vector) { (void)os_send_ipi(uml_curr_cpu(), vector); }
void darwin_ipi_poll(void)
{
	int cpu = uml_curr_cpu();
	if (!um_get_signals() || !__atomic_load_n(&pending[cpu], __ATOMIC_ACQUIRE)) return;
	int previous = um_set_signals(0);
	uml_ipi_handler_mask(__atomic_exchange_n(&pending[cpu], 0, __ATOMIC_ACQUIRE));
	um_set_signals(previous);
}
unsigned int darwin_ipi_guest_snapshot(const unsigned int **out)
{
	*out = &sequence[uml_curr_cpu()];
	return __atomic_load_n(*out, __ATOMIC_ACQUIRE);
}
void darwin_ipi_guest_begin(void) { harmosail_el0_begin(uml_curr_cpu()); }
void darwin_ipi_guest_end(void) { harmosail_el0_end(uml_curr_cpu()); }
void os_local_ipi_enable(void) {}
void os_local_ipi_disable(void) {}

void darwin_wake_cpu_threads_for_shutdown(void)
{
	pthread_mutex_lock(&state_lock);
	pthread_cond_broadcast(&state_changed);
	pthread_mutex_unlock(&state_lock);
}
int harmosail_carriers_ending(void) { return __atomic_load_n(&ending, __ATOMIC_ACQUIRE); }

/* The first caller chooses the exit status. Every secondary must unwind to
 * its own native stack, even when the guest initiates reboot on that CPU. */
int harmosail_finish_carrier(int code)
{
	harmosail_el0_end(uml_curr_cpu());
	pthread_mutex_lock(&state_lock);
	if (!ending) {
		result = code;
		__atomic_store_n(&ending, 1, __ATOMIC_RELEASE);
		pthread_cond_broadcast(&state_changed);
	}
	pthread_mutex_unlock(&state_lock);
	if (local) UML_LONGJMP(&local->native_stack, 1);
	return result;
}

int darwin_join_cpu_carriers(void)
{
	for (int cpu = 1; cpu < CONFIG_NR_CPUS; ++cpu) {
		struct secondary *carrier = &secondaries[cpu];
		if (carrier->started) {
			int error = pthread_join(carrier->thread, NULL);
			if (error) return -error;
			carrier->started = 0;
		}
	}
	return 0;
}

void os_start_secondary(void *arg, jmp_buf *buffer)
{
	if (!local || arg != local) harmosail_end(-EINVAL);
	UML_LONGJMP(buffer, 1);
	__builtin_unreachable();
}
void os_restart_secondary(void *stack, jmp_buf *buffer)
{
	if (!local) harmosail_end(-EINVAL);
	new_thread(stack, buffer, new_thread_handler);
	UML_LONGJMP(buffer, 1);
	__builtin_unreachable();
}

int os_futex_wait(void *address, unsigned int value)
{
	pthread_mutex_lock(&state_lock);
	while (!harmosail_carriers_ending() &&
	       __atomic_load_n((unsigned int *)address, __ATOMIC_ACQUIRE) == value)
		pthread_cond_wait(&state_changed, &state_lock);
	pthread_mutex_unlock(&state_lock);
	if (harmosail_carriers_ending()) harmosail_end(0);
	return 0;
}
int os_futex_wake(void *address)
{
	(void)address;
	pthread_mutex_lock(&state_lock);
	pthread_cond_broadcast(&state_changed);
	pthread_mutex_unlock(&state_lock);
	return 0;
}

/* Linux's STOP IPI parks the CPU until its embedding instance shuts down. */
void harmosail_park_stopped_cpu(void)
{
	pthread_mutex_lock(&state_lock);
	while (!harmosail_carriers_ending())
		pthread_cond_wait(&state_changed, &state_lock);
	pthread_mutex_unlock(&state_lock);
	harmosail_end(0);
}
