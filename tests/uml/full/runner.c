// SPDX-License-Identifier: GPL-2.0-only
#include <dlfcn.h>
#include <stdio.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <pthread.h>
#include <unistd.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"

#include "phase-profile.h"

static void *mobile_input(void *library) {
    const char *path = getenv("HARMOSAIL_TEST_MOBILE_INPUT");
    bool (*key)(unsigned, bool) = dlsym(library, "harmosail_keyboard_event");
    void (*desktop)(int) = dlsym(library, "harmosail_set_desktop_requested");
    void (*capture)(int) = dlsym(library, "harmosail_set_capture_allowed");
    int (*ssh)(int) = dlsym(library, "harmosail_ssh_forward");
    bool (*resize)(unsigned,unsigned) = dlsym(library, "harmosail_display_request_mode");
    void (*touch)(unsigned,unsigned,unsigned,unsigned) = dlsym(library, "harmosail_touch_event");
    bool (*mouse)(int,int,unsigned,int,int) = dlsym(library, "harmosail_mouse_event");
    if (!key || !desktop || !touch) return NULL;
    for (;;) {
        FILE *file = fopen(path, "r");
        if (file) {
            char line[64]; unsigned usage, width, height; int dx,dy;
            if (fgets(line, sizeof(line), file)) {
                if (!strncmp(line,"desktop",7)) desktop(1);
                else if (sscanf(line,"capture %u", &usage)==1 && capture) capture(usage != 0);
                else if (sscanf(line,"ssh %u", &usage)==1 && ssh) fprintf(stderr,"SSH_FORWARD=%d\n", ssh(usage != 0));
                else if (sscanf(line,"tap %u %u",&width,&height)==2) { touch(0,width,height,1); usleep(80000); touch(0,width,height,0); }
                else if (sscanf(line,"mouse %d %d %u",&dx,&dy,&usage)==3 && mouse) mouse(dx,dy,usage,0,0);
                else if (sscanf(line,"touch %u %u %u",&width,&height,&usage)==3) touch(0,width,height,usage);
                else if (sscanf(line,"mode %u %u",&width,&height)==2 && resize) resize(width,height);
                else if (sscanf(line,"down %u",&usage)==1) key(usage,true);
                else if (sscanf(line,"up %u",&usage)==1) key(usage,false);
                else if (sscanf(line,"key %u",&usage)==1) { key(usage,true); usleep(40000); key(usage,false); }
            }
            fclose(file); unlink(path);
        }
        usleep(10000);
    }
    return NULL;
}

static void write_log(const char *s, size_t n) { fwrite(s, 1, n, stderr); }
// Only the CI graphics test enables capture. Sample the same host API as ArkUI.
static uint64_t (*read_frame)(uint64_t, void *, size_t);
static const char *frame_path;
static uint32_t top_pixel, bottom_pixel;
static const char *desktop_frame;
static uint32_t (*frame_dimensions)(void);
static volatile sig_atomic_t requested;
static void request_frame(int signal_number) { (void)signal_number; requested = 1; }
static int stopping(void) {
    static unsigned ticks;
    static uint64_t revision = UINT64_MAX;
    static uint32_t pixels[640 * 480];
    if (requested && desktop_frame && read_frame) {
        requested = 0;
        uint32_t size = frame_dimensions ? frame_dimensions() : ((640u << 16) | 480u);
        unsigned w = size >> 16, h = size & 65535;
        size_t bytes = (size_t)w * h * 4;
        void *dynamic = w && h && w <= 4096 && h <= 4096 ? malloc(bytes) : NULL;
        if (dynamic) {
            uint64_t stamp = read_frame(UINT64_MAX, dynamic, bytes);
            FILE *output = stamp != UINT64_MAX ? fopen(desktop_frame, "wb") : NULL;
            if (output) {
                fwrite(dynamic, bytes, 1, output); fclose(output);
                char metadata[4096];
                snprintf(metadata,sizeof(metadata),"%s.dimensions",desktop_frame);
                output=fopen(metadata,"w");
                if(output){fprintf(output,"%u %u\n",w,h);fclose(output);}
            }
            free(dynamic);
        }
    }
    if (!frame_path || !read_frame || (++ticks & 63)) return 0;
    uint64_t next = read_frame(revision, pixels, sizeof(pixels));
    if (next == revision) return 0;
    revision = next;
    if ((pixels[0] & 0xffffff) == top_pixel && (pixels[640*479] & 0xffffff) == bottom_pixel) {
        FILE *file = fopen(frame_path, "wb");
        if (file) {
            fwrite(pixels, sizeof(pixels), 1, file);
            fclose(file);
            frame_path = NULL;
        }
    }
    return 0;
}
static void *wake_sleeping_guest(void *library)
{
	int (*asleep)(void) = dlsym(library, "harmosail_guest_asleep");
	void (*wake)(void) = dlsym(library, "harmosail_guest_wake");
	if (!asleep || !wake) return NULL;
	while (!asleep()) usleep(10000);
	usleep(500000);
	if (asleep()) {
		fprintf(stderr, "Host observed Linux suspended\n");
		wake();
	}
	return NULL;
}
static void wait_for_button(const char *path, int pressed)
{
	while ((access(path, F_OK) == 0) != pressed) usleep(10000);
}
static void *capture_portrait(void *library)
{
    const char *trigger = getenv("HARMOSAIL_PORTRAIT_TRIGGER");
    const char *output = getenv("HARMOSAIL_PORTRAIT_CAPTURE");
    bool (*resize)(unsigned, unsigned) = dlsym(library, "harmosail_display_request_mode");
    uint32_t (*dimensions)(void) = dlsym(library, "harmosail_display_dimensions");
    if (!output || !resize || !dimensions || !read_frame) return NULL;
    wait_for_button(trigger, 1);
    enum { width = 480, height = 800 };
    if (!resize(width, height)) return NULL;
    size_t bytes = width * height * sizeof(uint32_t);
    uint32_t *pixels = malloc(bytes);
    if (!pixels) return NULL;
    uint64_t previous = UINT64_MAX;
    for (int i = 0; i < 400; ++i) {
        usleep(25000);
        if (dimensions() != ((width << 16) | height)) continue;
        uint64_t revision = read_frame(previous, pixels, bytes);
        if (revision == previous) continue;
        previous = revision;
        if ((pixels[0] & 0xffffff) != top_pixel ||
            (pixels[width * (height - 1)] & 0xffffff) != bottom_pixel) continue;
        FILE *file = fopen(output, "wb");
        if (file) { fwrite(pixels, 1, bytes, file); fclose(file); }
        break;
    }
    free(pixels);
    return NULL;
}

static void *resume_space_guest(void *library)
{
	int (*state)(void) = dlsym(library, "harmosail_guest_asleep");
	void (*wake)(void) = dlsym(library, "harmosail_guest_wake");
	int (*resume)(void) = dlsym(library, "harmosail_space_resume");
	if (!state || !wake || !resume) return NULL;
	while (state() != 2) usleep(10000);
	wake();
	usleep(250000);
	if (state() != 2 || resume()) return NULL;
	fprintf(stderr, "Host observed low-space suspend and rejected wake\n");
	const char *button = getenv("HARMOSAIL_TEST_SPACE_SUSPEND");
	wait_for_button(button, 1);
	if (state() != 2 || !resume()) return NULL;
	fprintf(stderr, "Host accepted storage resume\n");

	void (*background)(int) = dlsym(library, "harmosail_guest_background");
	if (!background) return NULL;
	wait_for_button(button, 0);
	background(1);
	background(0);
	background(1);
	while (state() != 3) usleep(10000);
	wake();
	usleep(250000);
	if (state() != 3) return NULL;
	fprintf(stderr, "Background deep sleep held across ordinary wake\n");
	wait_for_button(button, 1);
	background(0);
	if (state() != 2 || resume()) return NULL;
	fprintf(stderr, "Foreground retained low-space hold\n");
	wait_for_button(button, 0);
	if (resume()) fprintf(stderr, "Host resumed after foreground storage recovery\n");
	return NULL;
}
static void *check_vsock(void *library)
{
    const char *challenge = getenv("HARMOSAIL_TEST_VSOCK");
    int (*connect_guest)(uint32_t, unsigned) = dlsym(library, "harmosail_vsock_connect");
    const char *receipt = getenv("HARMOSAIL_VSOCK_RECEIPT");
    if (!receipt || !challenge || strlen(challenge) != 12 || !connect_guest) return NULL;
    for (int i = 0; i < 400; ++i) {
        usleep(250000);
        int fd = connect_guest(4168, 500);
        if (fd < 0) continue;
        struct timeval timeout = {.tv_sec=3};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        char reply[12];
        int ok = send(fd, challenge, 12, MSG_NOSIGNAL) == 12 &&
                 recv(fd, reply, 12, MSG_WAITALL) == 12;
        close(fd);
        for (int j = 0; ok && j < 12; ++j) ok = reply[j] == challenge[11-j];
        if (ok) {
            FILE *file = fopen(receipt, "w");
            if (file) {
                fprintf(file, "Host received vsock reply %.*s\n", 12, reply);
                fclose(file);
            }
        }
        return NULL;
    }
    return NULL;
}
int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 1; }
    if (!getenv("HARMOSAIL_TEST_MOBILE_INPUT") && !configure_phase_profile(lib)) {
        fprintf(stderr, "Requested execution profiler is unavailable\n"); return 1;
    }
	int (*run)(const struct harmosail_host *, int, char **, const char *) = dlsym(lib, "harmosail_native_run_v2");
    if (getenv("HARMOSAIL_TEST_VSOCK")) {
        pthread_t stream;
        if (pthread_create(&stream, NULL, check_vsock, lib)) return 1;
        pthread_detach(stream);
    }
	if (getenv("HARMOSAIL_TEST_SPACE_SUSPEND")) {
		void (*enable)(int) = dlsym(lib, "harmosail_space_monitor_enable");
		pthread_t probe;
		if (!enable || pthread_create(&probe, NULL, resume_space_guest, lib)) return 1;
		enable(0);
		pthread_detach(probe);
	}
	if (getenv("HARMOSAIL_TEST_SUSPEND")) {
		pthread_t probe;
		if (pthread_create(&probe, NULL, wake_sleeping_guest, lib)) return 1;
		pthread_detach(probe);
	}
    if (getenv("HARMOSAIL_TEST_MOBILE_INPUT")) {
        void (*desktop)(int) = dlsym(lib, "harmosail_set_desktop_requested");
        pthread_t thread;
        if (!desktop || !dlsym(lib, "harmosail_keyboard_event")) {
            fprintf(stderr, "Mobile test requires desktop and keyboard exports\n"); return 1;
        }
        desktop(0);
        if (pthread_create(&thread,NULL,mobile_input,lib)) return 1;
        pthread_detach(thread);
    }
    desktop_frame = getenv("HARMOSAIL_DESKTOP_FRAME");
    if (desktop_frame) {
        frame_dimensions = dlsym(lib, "harmosail_display_dimensions");
        read_frame = dlsym(lib, "harmosail_display_frame");
        struct sigaction action = {.sa_handler = request_frame, .sa_flags = SA_RESTART};
        sigemptyset(&action.sa_mask);
        if (!read_frame || sigaction(SIGUSR1, &action, NULL) < 0) {
            fprintf(stderr, "Mobile test cannot capture display frames\n"); return 1;
        }
    }
	frame_path = getenv("HARMOSAIL_FRAME_CAPTURE");
    if (frame_path) {
        read_frame = dlsym(lib, "harmosail_display_frame");
        if (!read_frame || !getenv("HARMOSAIL_FRAME_TOP") || !getenv("HARMOSAIL_FRAME_BOTTOM")) return 1;
        top_pixel = strtoul(getenv("HARMOSAIL_FRAME_TOP"), NULL, 16);
        bottom_pixel = strtoul(getenv("HARMOSAIL_FRAME_BOTTOM"), NULL, 16);
    }
	FILE *ram = tmpfile();
	if (!ram || !run) return 1;
	struct harmosail_host host = {fileno(ram), write_log, stopping};
    if (getenv("HARMOSAIL_PORTRAIT_TRIGGER")) {
        pthread_t probe;
        if (pthread_create(&probe, NULL, capture_portrait, lib)) return 1;
        pthread_detach(probe);
    }
	char args[][64] = {"linux", "mem=96M", "rdinit=/init", "console=tty0",
			   "con0=fd:0,fd:1", "lpj=1000000", "earlyprintk", "con=null", "ubd0=harmosail-data"};
	unsigned (*ram_mib)(void) = dlsym(lib, "harmosail_guest_ram_mib");
	if (ram_mib) snprintf(args[1], sizeof(args[1]), "mem=%uM", ram_mib());
	if (getenv("HARMOSAIL_TEST_MAX_RAM")) {
		unsigned (*max_ram)(void) = dlsym(lib, "harmosail_guest_max_ram_mib");
		if (!max_ram || max_ram() != 2048) {
			fprintf(stderr, "Expected a 2048 MiB UML RAM window\n");
			return 2;
		}
		snprintf(args[1], sizeof(args[1]), "mem=%uM", max_ram());
	}
	int count = sizeof(args)/sizeof(args[0]);
	char *params[sizeof(args)/sizeof(args[0])+3] = {0};
	for (size_t i=0; i<sizeof(args)/sizeof(args[0]); ++i) params[i] = args[i];
	const char *option = getenv("HARMOSAIL_TEST_BOOT_OPTION");
	if (option) {
		if (!strcmp(option, "single-cpu")) params[count++] = "ncpus=1";
		else if (!strcmp(option, "two-cpus")) params[count++] = "ncpus=2";
		else if (!strcmp(option, "writable-node")) params[count++] = "hsbench.writable_node=1";
		else if (!strcmp(option, "jitless")) params[count++] = "hsbench.jitless=1";
		else if (!strcmp(option, "tier1")) params[count++] = "hsbench.runtime=tier1";
		else if (!strcmp(option, "tier2")) params[count++] = "hsbench.runtime=tier2";
		else if (!strcmp(option, "writeback-tier1")) params[count++] = "hsbench.runtime=writeback-tier1";
		else if (!strcmp(option, "writeback-tier2")) params[count++] = "hsbench.runtime=writeback-tier2";
		else if (!strcmp(option, "writeback")) params[count++] = "hsbench.writeback=1";
		else if (!strcmp(option, "readahead")) params[count++] = "hsbench.readahead=1";
		else if (!strcmp(option, "verify-writeback")) params[count++] = "hsbench.verify_writeback=1";
		else if (!strcmp(option, "two-workers")) params[count++] = "hsbench.worker=2";
		else if (!strcmp(option, "semispace")) params[count++] = "hsbench.semispace=16";
		else if (!strcmp(option, "single-worker")) params[count++] = "hsbench.worker=1";
		else return 2;
	}
	if (getenv("HARMOSAIL_TEST_MOBILE_INPUT")) params[count++] = "harmosail_desktop=on-demand";
	const char *image = getenv("HARMOSAIL_TEST_STARTER");
	if (image) {
		int (*boot_image)(const struct harmosail_host *, int, char **, const char *, unsigned, const char *) =
			dlsym(lib, "harmosail_native_run_v4");
		int status = boot_image ? boot_image(&host, count, params, getenv("HARMOSAIL_DATA_DIR"), 0, image) : 1;
		void (*profile)(void) = dlsym(lib, "harmosail_print_execution_profile");
		if (profile) profile();
        if (status) fprintf(stderr, "Guest startup returned %d (%s)\n", status, status < 0 ? strerror(-status) : "guest exit");
		return status;
	}
	if (getenv("HARMOSAIL_TEST_GROW_ROOT")) {
		int (*grow)(const struct harmosail_host *, int, char **, const char *, unsigned) =
			dlsym(lib, "harmosail_native_run_v3");
		return grow ? grow(&host, count, params, getenv("HARMOSAIL_DATA_DIR"), 1024) : 1;
	}
	int code = run(&host, count, params, getenv("HARMOSAIL_DATA_DIR"));
	enum harmosail_guest_end (*end_kind)(void) = dlsym(lib, "harmosail_guest_end_kind");
	if (end_kind)
		fprintf(stderr, "HarmoSail guest end kind %d, status %d\n", end_kind(), code);
	return code;
}
