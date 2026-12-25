// SPDX-License-Identifier: GPL-2.0-only
#include <linux/console.h>
#include <linux/cpu.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/magic.h>
#include <linux/printk.h>
#include <linux/sched/task_stack.h>
#include <linux/start_kernel.h>
#include <as-layout.h>
#include "boot.h"

/* One boot per process. Up to the banner the boot task needs its real stack
 * and CPU identity. The scheduler's full init_task is needed for later boot. */
struct task_struct init_task;
struct task_struct *cpu_tasks[NR_CPUS] = { &init_task };
static struct harmosail_boot *host;
static bool irqs_blocked;
static bool ram_ready;

static void release_ram(void)
{
	init_task.stack = NULL;
	uml_physmem = uml_reserved = high_physmem = 0;
	host = NULL;
}

static void __noreturn stop_boot(int status)
{
	void (*finish)(int) = host->finish;
	release_ram();
	finish(status);
	__builtin_trap();
}

int harmosail_setup_ram(const char *cmdline);
int start_uml(void);
int harmosail_inspect_rootfs(void);
void __noreturn harmosail_finish_boot(void);
void block_signals(void);
int __wrap_vprintk(const char *fmt, va_list args);
void __noreturn __wrap_exit(int status);
void os_warn(const char *fmt, ...);
void __wrap_warn_slowpath_fmt(const char *file, int line, unsigned int taint,
			      const char *fmt, ...);

unsigned long harmosail_stack_bytes(void)
{
	return THREAD_SIZE;
}

int harmosail_enter(struct harmosail_boot *session, int argc, char **argv)
{
	char *envp[] = { NULL };
	if (host || !session || !session->write || !session->finish ||
	    !session->command_line || !IS_ALIGNED(session->ram, THREAD_SIZE) ||
	    session->stack_bytes != THREAD_SIZE ||
	    session->ram_bytes <= THREAD_SIZE || session->ram + session->ram_bytes < session->ram)
		return -EINVAL;
	host = session;
	int ret = linux_main(argc, argv, envp);
	release_ram();
	return ret;
}

int harmosail_setup_ram(const char *cmdline)
{
	unsigned long sp = (unsigned long)&cmdline;
	host->command_line(cmdline);
	if (physmem_size != host->ram_bytes) {
		os_warn("UML parsed %llu bytes of RAM, host mapped %lu\n", physmem_size, host->ram_bytes);
		return -EMSGSIZE;
	}
	if (sp < host->ram || sp >= host->ram + THREAD_SIZE) {
		os_warn("UML boot thread is outside the supplied stack\n");
		return -EFAULT;
	}
	uml_physmem = host->ram;
	uml_reserved = uml_physmem + THREAD_SIZE;
	high_physmem = uml_physmem + physmem_size;
	init_task.stack = (void *)uml_physmem;
	ram_ready = true;
	return 0;
}

/* The host has no IRQ producer in this phase. Its only vCPU is this thread. */
void block_signals(void)
{
	irqs_blocked = true;
}

/* Pre-scheduler printk backend. Preserve the format/arguments supplied by
 * Linux, stripping the loglevel prefix before writing the serial bytes. */
int __wrap_vprintk(const char *fmt, va_list args)
{
	char buf[512];
	int n = vscnprintf(buf, sizeof(buf), printk_skip_headers(fmt), args);
	host->write(buf, n);
	return n;
}

int start_uml(void)
{
	start_kernel();
}

void __noreturn harmosail_finish_boot(void)
{
	bool valid = ram_ready && early_boot_irqs_disabled && irqs_blocked &&
		     !task_stack_end_corrupted(&init_task) &&
		     (READ_ONCE(cpumask_bits(cpu_online_mask)[0]) & 1UL);
	stop_boot(valid ? harmosail_inspect_rootfs() : -EIO);
}

void os_warn(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	__wrap_vprintk(fmt, args);
	va_end(args);
}

void __noreturn __wrap_exit(int status)
{
	stop_boot(status ? -EINVAL : -ECANCELED);
}

/* RCU and the scheduler do not exist at this checkpoint. Report a genuine
 * WARN site and fail the boot instead of attempting a full task backtrace. */
void __wrap_warn_slowpath_fmt(const char *file, int line, unsigned int taint,
			      const char *fmt, ...)
{
	va_list args;
	os_warn("UML boot warning at %s:%d\n", file, line);
	if (fmt) {
		va_start(args, fmt);
		__wrap_vprintk(fmt, args);
		va_end(args);
	}
	stop_boot(-EIO);
}
