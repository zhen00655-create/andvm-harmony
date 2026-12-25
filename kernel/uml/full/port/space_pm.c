// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/kthread.h>
#include <linux/suspend.h>

extern int harmosail_pressure_held(void);
extern void page_cache_trim_enable(int);
extern int harmosail_space_monitor_enabled(void);
extern int harmosail_space_poll_ms(void);
extern void harmosail_space_suspend_finished(void);

static int monitor_space(void *unused)
{
	int trimming = 0;
	while (!kthread_should_stop()) {
		int delay = harmosail_space_poll_ms();

		if (delay < 0)
			break;
		int critical = harmosail_pressure_held();
		if (critical != trimming) {
			page_cache_trim_enable(critical);
			trimming = critical;
		}
		if (!delay) {
			int err = pm_suspend(PM_SUSPEND_MEM);
			harmosail_space_suspend_finished();
			if (err)
				pr_warn_ratelimited("HarmoSail system suspend failed (%d)\n", err);
			delay = 2000;
		}
		msleep(delay);
	}
	if (trimming)
		page_cache_trim_enable(0);
	return 0;
}

static int __init start_space_monitor(void)
{
	struct task_struct *task;

	if (!harmosail_space_monitor_enabled())
		return 0;
	task = kthread_run(monitor_space, NULL, "harmosail-space");
	return PTR_ERR_OR_ZERO(task);
}
late_initcall(start_space_monitor);
