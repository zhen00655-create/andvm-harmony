// SPDX-License-Identifier: GPL-2.0-only
#ifndef HARMOSAIL_NATIVE_HOST_H
#define HARMOSAIL_NATIVE_HOST_H
#include <stddef.h>
#include <string.h>

struct harmosail_host {
	int ram_fd;
	void (*write)(const char *, size_t);
	int (*stopping)(void);
};
enum harmosail_guest_end { HARMOSAIL_END_UNKNOWN, HARMOSAIL_END_POWER_OFF, HARMOSAIL_END_HALT, HARMOSAIL_END_RESTART, HARMOSAIL_END_BOOTLOADER };
enum harmosail_guest_end harmosail_guest_end_kind(void);
static inline size_t harmosail_strlcpy(char *dst, const char *src, size_t cap)
{
	size_t len = strlen(src);
	if (cap) {
		size_t copied = len < cap ? len : cap - 1;
		memcpy(dst, src, copied);
		dst[copied] = 0;
	}
	return len;
}
int harmosail_gnss_start(char *option, size_t length, void (*wake)(void));
void harmosail_gnss_stop(void);
int harmosail_vsock_start(char *option, size_t length);
void harmosail_vsock_stop(void);
int harmosail_guest_asleep(void);
void harmosail_guest_wake(void);
void harmosail_pressure_deadline(long long deadline_ns);
int harmosail_pressure_held(void);
void harmosail_space_monitor_enable(int enable);
int harmosail_space_resume(void);
void harmosail_guest_background(int hidden);
int harmosail_disk_free_mib(int test_limit);
unsigned harmosail_guest_ram_mib(void);
int harmosail_ram_fd(void);
int harmosail_disk_start(const char *dir, unsigned root_mib, const char *image);
int harmosail_disk_for_path(const char *path);
void harmosail_disk_close(void);
int harmosail_space_monitor_enabled(void);
void harmosail_marker_open(int directory, const char *image);
void harmosail_marker_close(void);
void harmosail_marker_transition(int pending);
void harmosail_session_visible(int visible);
int harmosail_take_restart_notice(void);
void harmosail_net_poll(void);
void harmosail_net_close(void);
int harmosail_battery_start(char *option, size_t length);
void harmosail_battery_stop(void);
int harmosail_display_start(char *option, size_t length);
void harmosail_display_stop(void);
int harmosail_touch_start(char *option, size_t length);
void harmosail_touch_stop(void);
int harmosail_keyboard_start(char *option, size_t length);
int harmosail_pointer_start(char *option, size_t length);
int harmosail_mouse_start(char *option, size_t length);
int harmosail_audio_start(char *option, size_t length);
int harmosail_video_start(char *option, size_t length);
int harmosail_encoder_start(char *option, size_t length);
void harmosail_video_stop(void);
void harmosail_audio_stop(void);
int harmosail_native_run_v2(const struct harmosail_host *host, int argc, char **argv, const char *dir);
int harmosail_native_run_v3(const struct harmosail_host *host, int argc, char **argv, const char *dir, unsigned root_mib);
int harmosail_native_run_v4(const struct harmosail_host *host, int argc, char **argv, const char *dir, unsigned root_mib, const char *image);
void harmosail_print(const char *s, size_t n);
void harmosail_end(int code) __attribute__((noreturn));
int harmosail_native_run(const struct harmosail_host *host, int argc, char **argv);
void harmosail_poll_stop(void);
unsigned harmosail_guest_max_cpus(void);
long long harmosail_secondary_cpu_us(void);
#ifdef CONFIG_SMP
int harmosail_carriers_ending(void);
int harmosail_finish_carrier(int code);
int darwin_join_cpu_carriers(void);
void harmosail_park_stopped_cpu(void) __attribute__((noreturn));
#endif
#endif
