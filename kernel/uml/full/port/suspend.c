// SPDX-License-Identifier: GPL-2.0-only
/* Linux freezes tasks and devices before the platform reports sleep. The
 * carrier then waits in the host, retaining the guest's RAM and threads. */
#include <pthread.h>
#include <time.h>
#include <kern_util.h>
#include <os.h>
#include "host.h"
#include "uml_darwin_host.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static int asleep, button_wake, suspend_owner, background, monitor_enabled, test_limit;
extern const char harmosail_android_args_begin[] __attribute__((weak));

static long long pressure_deadline_ns;

void harmosail_pressure_deadline(long long deadline_ns)
{
    __atomic_store_n(&pressure_deadline_ns, deadline_ns, __ATOMIC_RELEASE);
}

int harmosail_pressure_held(void)
{
    long long until = __atomic_load_n(&pressure_deadline_ns, __ATOMIC_ACQUIRE);
    struct timespec now;
    return until && clock_gettime(CLOCK_MONOTONIC, &now) == 0 &&
        (long long)now.tv_sec * 1000000000LL + now.tv_nsec < until;
}

int harmosail_guest_asleep(void)
{
	return __atomic_load_n(&asleep, __ATOMIC_ACQUIRE);
}

void harmosail_space_monitor_enable(int use_test_limit)
{
	monitor_enabled = 1;
	test_limit = use_test_limit;
}

int harmosail_space_monitor_enabled(void)
{
	return monitor_enabled && !harmosail_android_args_begin;
}

enum { guest_sleep = 1, storage_sleep, background_sleep };

/* One carrier samples storage on its adaptive interval. A short sleep also
 * lets lifecycle changes reach the PM kthread without a host-thread IRQ. */
int harmosail_space_poll_ms(void)
{
	static long long next_space_check;
	if (darwin_uml_stop_requested()) return -1;
	const int hidden = __atomic_load_n(&background, __ATOMIC_ACQUIRE);
	long long now = os_nsecs();
	if (hidden || now >= next_space_check) {
		int free_mib = harmosail_disk_free_mib(test_limit);
		if (free_mib >= 0 && free_mib < 1024) {
			suspend_owner = storage_sleep;
			return 0;
		}
		int margin = free_mib < 1024 ? 0 : free_mib - 1024;
		int delay_ms = margin >= 3840 ? 30000 : margin < 256 ? 2000 : margin * 1000 / 128;
		next_space_check = now + (long long)delay_ms * 1000000;
	}
	if (hidden) {
		harmosail_marker_transition(1);
		suspend_owner = background_sleep;
		return 0;
	}
	return 500;
}

void harmosail_space_suspend_finished(void)
{
	if (suspend_owner == background_sleep) harmosail_marker_transition(0);
	suspend_owner = 0;
}

static void wake_locked(void)
{
	button_wake = 1;
	pthread_cond_signal(&changed);
}

void harmosail_guest_background(int hidden)
{
	pthread_mutex_lock(&lock);
	__atomic_store_n(&background, hidden, __ATOMIC_RELEASE);
	if (!hidden && harmosail_guest_asleep() == background_sleep) {
		int free_mib = harmosail_disk_free_mib(test_limit);
		if (free_mib >= 0 && free_mib < 1024) {
			__atomic_store_n(&asleep, storage_sleep, __ATOMIC_RELEASE);
			harmosail_marker_transition(0);
		} else
			wake_locked();
	}
	pthread_mutex_unlock(&lock);
}

void harmosail_guest_wake(void)
{
	pthread_mutex_lock(&lock);
	if (harmosail_guest_asleep() == guest_sleep) wake_locked();
	pthread_mutex_unlock(&lock);
}

int harmosail_space_resume(void)
{
	pthread_mutex_lock(&lock);
	int ready = harmosail_guest_asleep() == storage_sleep && harmosail_disk_free_mib(test_limit) >= 1536;
	if (ready) wake_locked();
	pthread_mutex_unlock(&lock);
	return ready;
}

void register_pm_wake_signal(void) {}
int um_suspend_host_requested(void) { return suspend_owner != 0; }
int um_suspend_wake_requested(void) { return 0; }
void um_suspend_notify_entered(void)
{
	pthread_mutex_lock(&lock);
	/* The owner may return to the app while Linux is still freezing tasks. */
	button_wake = suspend_owner == background_sleep && !__atomic_load_n(&background, __ATOMIC_ACQUIRE);
	__atomic_store_n(&asleep, suspend_owner ? suspend_owner : guest_sleep, __ATOMIC_RELEASE);
	while (!button_wake && !darwin_uml_stop_requested()) {
		struct timespec limit;
		clock_gettime(CLOCK_REALTIME, &limit);
		limit.tv_sec++;
		pthread_cond_timedwait(&changed, &lock, &limit);
	}
	__atomic_store_n(&asleep, 0, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&lock);
}

int os_irq_wake_pending(void)
{
	return button_wake || darwin_uml_stop_requested();
}
