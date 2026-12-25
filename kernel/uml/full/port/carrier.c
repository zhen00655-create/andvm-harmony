// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#include <signal.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <as-layout.h>
#include <kern_util.h>
#include <irq_user.h>
#include <os.h>
#include <smp.h>
#include "carrier_events.h"
#include <longjmp.h>
#include "bridge.h"
#include "host.h"
#ifdef __OHOS__
#include "device_region.h"
#endif

extern const char harmosail_android_args_begin[] __attribute__((weak));
extern const char harmosail_android_args_end[] __attribute__((weak));
extern char __harmosail_window_begin[], __harmosail_window_end[];
static const struct harmosail_host *host;
static jmp_buf return_to_host;
static int exit_status, used;
static enum harmosail_guest_end guest_end;
unsigned harmosail_guest_max_cpus(void)
{
#ifdef HARMOSAIL_DUAL_CPU
	return !harmosail_android_args_begin && sysconf(_SC_NPROCESSORS_ONLN) >= 2 ? 2 : 1;
#else
	return 1;
#endif
}
int harmosail_native_run_v4(const struct harmosail_host *ops, int argc, char **argv, const char *dir, unsigned root_mib, const char *image)
{
	char *env[] = {NULL};
	if (!ops || !ops->write || !ops->stopping || ops->ram_fd < 0) return -EINVAL;
	if (__atomic_exchange_n(&used, 1, __ATOMIC_ACQ_REL)) return -EALREADY;
	/* The loader reserves this whole NOBITS segment. Only the ranges Linux
	 * maps are accessible, leaving stack guard pages inaccessible. */
	if (mprotect(__harmosail_window_begin, (unsigned long)__harmosail_window_end -
		     (unsigned long)__harmosail_window_begin, PROT_NONE) != 0)
		return -errno;
	host = ops;
#ifdef __OHOS__
	if (harmosail_gpu_region_directory) harmosail_gpu_region_directory(dir);
#endif
	exit_status = dir ? harmosail_disk_start(dir, root_mib, image) : 0;
	char serial_arg[96];
#ifdef CONFIG_SMP
	unsigned cpu_limit = harmosail_guest_max_cpus();
	unsigned cpus = cpu_limit;
	char cpu_arg[32];
	int has_cpu_arg = 0;
#endif
	int starter = image && *image;
	int android = harmosail_disk_for_path("harmosail-android-data") >= 0;
	int layered = harmosail_disk_for_path("harmosail-overlay") >= 0;
	char lower_arg[] = "ubd0r=harmosail-starter", upper_arg[] = "ubd1=harmosail-overlay";
	char android_data_arg[] = "ubd1=harmosail-android-data";
	char root_arg[] = "ubd1=harmosail-root";
	char starter_arg[] = "ubd0=harmosail-starter", console_arg[] = "console=hvc0", hvc_arg[] = "harmosail_hvc=1";
	char battery_arg[64], display_arg[64], touch_arg[64], keyboard_arg[64], sound_arg[64], mouse_arg[64], vsock_arg[64];
	char pointer_arg[64], video_arg[64], encoder_arg[64], gnss_arg[64];
	size_t limit = (size_t)argc + 17 + (android ? 64 : 0);
	char *android_args = NULL;
	char **boot_args = calloc(limit, sizeof(*boot_args));
	if (!boot_args) exit_status = -ENOMEM;
	if (!exit_status) {
		memcpy(boot_args, argv, (size_t)argc * sizeof(*argv));
		for (int i = 0; i < argc; i++) {
#ifdef CONFIG_SMP
			if (!strncmp(argv[i], "ncpus=", 6)) {
				char *end;
				long requested = strtol(argv[i] + 6, &end, 10);
				if (end != argv[i] + 6 && !*end)
					cpus = requested < 1 ? 1 : requested > cpu_limit ? cpu_limit : (unsigned)requested;
				boot_args[i] = cpu_arg;
				has_cpu_arg = 1;
				continue;
			}
#endif
			if (!strcmp(argv[i], "console=tty0"))
				boot_args[i] = starter ? console_arg : "console=ttyS0";
			else if (!strncmp(argv[i], "con0=", 5)) {
				if (strlen(argv[i]) >= sizeof(serial_arg)) {
					exit_status = -E2BIG;
					goto cleanup;
				}
				snprintf(serial_arg, sizeof(serial_arg), "ssl%s", argv[i] + 3);
				boot_args[i] = serial_arg;
			} else if (!strcmp(argv[i], "con=null")) boot_args[i] = "ssl=null";
			else if (starter && !strcmp(argv[i], "ubd0=harmosail-data")) boot_args[i] = (layered || android) ? lower_arg : starter_arg;
		}

#ifdef CONFIG_SMP
		snprintf(cpu_arg, sizeof(cpu_arg), "ncpus=%u", cpus);
		/* Direct runner calls may omit the setting. */
		if (!has_cpu_arg) boot_args[argc++] = cpu_arg;
#endif
		if (starter) boot_args[argc++] = hvc_arg;
		else if (dir) boot_args[argc++] = root_arg;
		if (layered) boot_args[argc++] = upper_arg;
        if (layered && harmosail_disk_for_path("harmosail-migration-source") >= 0)
            boot_args[argc++] = "ubd2r=harmosail-migration-source";
		if (android) boot_args[argc++] = android_data_arg;
		/* Stock Android labels Virtio GPU at slot 0 and battery at slot 1. */
		int display = harmosail_display_start(display_arg, sizeof(display_arg));
		if (display > 0) boot_args[argc++] = display_arg;
		else if (display < 0) {
			static const char message[] = "HarmoSail: display unavailable\n";
			harmosail_print(message, sizeof(message) - 1);
		}
		int battery = harmosail_battery_start(battery_arg, sizeof(battery_arg));
		if (battery > 0) boot_args[argc++] = battery_arg;
		else if (battery < 0) {
			static const char warning[] = "HarmoSail: host battery unavailable\n";
			harmosail_print(warning, sizeof(warning) - 1);
		}
		if (display > 0 && harmosail_touch_start(touch_arg, sizeof(touch_arg)) > 0)
			boot_args[argc++] = touch_arg;
		if (display > 0 && harmosail_keyboard_start(keyboard_arg, sizeof(keyboard_arg)) > 0)
			boot_args[argc++] = keyboard_arg;
		if (harmosail_audio_start(sound_arg, sizeof(sound_arg)) > 0) boot_args[argc++] = sound_arg;
		if (harmosail_video_start(video_arg, sizeof(video_arg)) > 0) boot_args[argc++] = video_arg;
		if (harmosail_encoder_start(encoder_arg, sizeof(encoder_arg)) > 0) boot_args[argc++] = encoder_arg;
		if (display > 0 && harmosail_mouse_start(mouse_arg, sizeof(mouse_arg)) > 0)
			boot_args[argc++] = mouse_arg;
		if (display > 0 && harmosail_pointer_start(pointer_arg, sizeof(pointer_arg)) > 0)
			boot_args[argc++] = pointer_arg;
		if (harmosail_vsock_start(vsock_arg, sizeof(vsock_arg)) > 0)
			boot_args[argc++] = vsock_arg;
		if (harmosail_gnss_start(gnss_arg, sizeof(gnss_arg), harmosail_guest_wake) > 0)
			boot_args[argc++] = gnss_arg;
		if (android && harmosail_android_args_begin && harmosail_android_args_end) {
			android_args = strndup(harmosail_android_args_begin, harmosail_android_args_end - harmosail_android_args_begin);
			if (!android_args) { exit_status = -ENOMEM; goto cleanup; }
			char *cursor = NULL;
			const char *spaces = " \t\r\n";
			for (char *arg = strtok_r(android_args, spaces, &cursor); arg; arg = strtok_r(NULL, spaces, &cursor)) {
				if ((size_t)argc + 1 >= limit) { exit_status = -E2BIG; goto cleanup; }
				if (strcmp(arg, "console=ttyS0")) boot_args[argc++] = arg;
			}
		}
		if (!UML_SETJMP(&return_to_host)) exit_status = linux_main(argc, boot_args, env);
	}
cleanup:
#ifdef CONFIG_SMP
	harmosail_finish_carrier(exit_status);
	if (darwin_join_cpu_carriers()) abort();
#endif
	free(android_args);
	free(boot_args);
	harmosail_gnss_stop();
	harmosail_vsock_stop();
	harmosail_audio_stop();
	harmosail_touch_stop();
	harmosail_display_stop();
#ifdef __OHOS__
	if (harmosail_gpu_region_directory) harmosail_gpu_region_directory(NULL);
#endif
	harmosail_video_stop();
	harmosail_battery_stop();
	harmosail_net_close();
	harmosail_disk_close();
	os_close_epoll_fd();
	host = NULL;
	return exit_status;
}
int harmosail_native_run_v3(const struct harmosail_host *ops, int argc, char **argv, const char *dir, unsigned root_mib)
{
	return harmosail_native_run_v4(ops, argc, argv, dir, root_mib, NULL);
}
int harmosail_native_run_v2(const struct harmosail_host *ops, int argc, char **argv, const char *dir)
{
	return harmosail_native_run_v3(ops, argc, argv, dir, 0);
}
int harmosail_native_run(const struct harmosail_host *ops, int argc, char **argv)
{
	return harmosail_native_run_v2(ops, argc, argv, NULL);
}
void harmosail_print(const char *s, size_t n) { host->write(s, n); }
void harmosail_end(int code)
{
#ifdef CONFIG_SMP
	code = harmosail_finish_carrier(code);
#endif
	exit_status = code;
	UML_LONGJMP(&return_to_host, 1);
	__builtin_unreachable();
}
void harmosail_poll_stop(void)
{
#ifdef CONFIG_SMP
	if (harmosail_carriers_ending()) harmosail_end(0);
#endif
	if (uml_curr_cpu() == 0 && host->stopping()) harmosail_end(-ECANCELED);
}
unsigned harmosail_guest_ram_mib(void) { return harmosail_android_args_begin ? 2048 : 256; }
unsigned harmosail_guest_max_ram_mib(void) { return 2048; }
#ifndef CONFIG_SMP
long long harmosail_secondary_cpu_us(void) { return 0; }
#endif
int harmosail_ram_fd(void) { return host->ram_fd; }
void __wrap_exit(int code) { harmosail_end(code ? -EIO : 0); }
void darwin_uml_abort(void) { harmosail_end(-EFAULT); }
void darwin_uml_exit(int status, void *caller) { harmosail_end(status); }

void timer_set_signal_handler(void) {}
void os_idle_prepare(void)
{
#ifdef CONFIG_SMP
	extern void darwin_ipi_poll(void);
	darwin_ipi_poll();
#endif
}
void darwin_mc_set_rip(void *mc, void *target)
{
	(void)mc; (void)target;
	os_warn("Unexpected synchronous host fault in UML\n");
	harmosail_end(-EFAULT);
}

static long long clock_ns(clockid_t id)
{
	struct timespec now;
	if (clock_gettime(id, &now)) harmosail_end(-errno);
	return (long long)now.tv_sec * 1000000000LL + now.tv_nsec;
}
long long os_nsecs(void) { return clock_ns(CLOCK_MONOTONIC); }
long long os_persistent_clock_emulation(void) { return clock_ns(CLOCK_REALTIME); }
void darwin_timer_enable_cooperative(void) {}
static void poll_devices(struct uml_pt_regs *regs)
{
	static int dispatching;
	if (uml_curr_cpu() != 0 || dispatching) return;
	dispatching = 1;
	harmosail_net_poll();
	sigio_handler(SIGIO, NULL, regs, NULL);
	dispatching = 0;
}
void darwin_timer_poll(struct uml_pt_regs *regs)
{
	unsigned long long now = os_nsecs();
	harmosail_poll_stop();
	int cpu = uml_curr_cpu();
	int tick_due = harmosail_take_tick(cpu, now);
	int io_due = harmosail_take_device_wake(cpu);
	if (!tick_due && !io_due) return;
	int old = um_set_signals(0);
	/* A runnable task can keep the boot CPU out of idle indefinitely.
	 * Service pending device interrupts at the same safe point as the tick. */
	poll_devices(regs);
	if (tick_due) timer_handler(SIGALRM, NULL, regs);
	um_set_signals(old);
}
void darwin_cpu_relax(void)
{
#ifdef CONFIG_SMP
	extern void darwin_ipi_poll(void);
	darwin_ipi_poll();
#endif
	struct uml_pt_regs regs = {};
	darwin_timer_poll(&regs);
}
void os_idle_sleep(void)
{
	struct timespec delay = {0, 1000000};
	nanosleep(&delay, NULL);
	struct uml_pt_regs regs = {};
	int old = um_set_signals(1);
	os_idle_prepare();
	darwin_timer_poll(&regs);
	um_set_signals(0);
	poll_devices(&regs);
	um_set_signals(old);
}

int darwin_uml_stop_requested(void) { return host && host->stopping(); }
int darwin_uml_stop_fd(void) { return -1; }
void darwin_uml_guest_shutdown(int kind, const char *command)
{
	switch (kind) {
	case UML_SHUTDOWN_POWER_OFF: guest_end = HARMOSAIL_END_POWER_OFF; break;
	case UML_SHUTDOWN_HALT: guest_end = HARMOSAIL_END_HALT; break;
	case UML_SHUTDOWN_RESTART:
        /* Android requests the bootloader when a critical early service fails.
         * Relaunching the same system disk here would repeat the failed boot. */
        if (command && (!strcmp(command, "bootloader") || !strncmp(command, "bootloader,", 11)))
            guest_end = HARMOSAIL_END_BOOTLOADER;
        else
            guest_end = HARMOSAIL_END_RESTART;
        break;
	}
}
enum harmosail_guest_end harmosail_guest_end_kind(void) { return guest_end; }
unsigned long darwin_uml_guest_hwcap(void)
{
	/* ELF feature bits select libc implementations for the entire guest.
	 * Advertise only the profile verified through Debian console login. */
	unsigned long allowed = HWCAP_SHA2 | HWCAP_SHA512;
#ifdef HARMOSAIL_BENCH_LSE
	if (getenv("HARMOSAIL_GUEST_LSE")) allowed |= HWCAP_ATOMICS;
#endif
	return HWCAP_FP | HWCAP_ASIMD | (getauxval(AT_HWCAP) & allowed);
}
unsigned long darwin_uml_guest_hwcap2(void) { return 0; }
extern unsigned long harmosail_a32_hwcap(unsigned word);
unsigned long darwin_uml_guest_compat_hwcap(void) { return harmosail_a32_hwcap(0); }
unsigned long darwin_uml_guest_compat_hwcap2(void) { return harmosail_a32_hwcap(1); }
unsigned long darwin_uml_guest_sme_vector_length(void) { return 0; }
unsigned long darwin_uml_guest_top_byte_ignore(void) { return 1; }
const char *darwin_uml_guest_cpu_model_name(void) { return "HarmoSail ARM64"; }
int darwin_uml_static_guest_interrupt_sequence(const unsigned int *seq, unsigned int snapshot)
{ return seq && __atomic_load_n(seq, __ATOMIC_ACQUIRE) != snapshot; }
int change_sig(int signal, int on) { (void)signal; (void)on; return 0; }
int darwin_irq_set_notification(int fd, int on) { (void)fd; (void)on; return 0; }
