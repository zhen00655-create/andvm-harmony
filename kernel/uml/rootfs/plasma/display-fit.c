// SPDX-License-Identifier: GPL-2.0-only
// Match the bundled Plasma session to the Virtio monitor's preferred timing.
#include <glob.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include "device.h"
#include "management.h"

struct mode {
    struct kde_output_device_mode_v2 *proxy;
    int width, height;
    struct mode *next;
};

struct monitor {
    struct kde_output_device_v2 *device;
    uint32_t global;
    bool enabled, is_virtual;
    struct mode *modes;
    struct kde_output_device_mode_v2 *current;
};

static struct monitor monitor;
static struct kde_output_management_v2 *manager;
static struct kde_output_configuration_v2 *pending;
static bool dirty;
static int retries;

static bool preferred_size(int *width, int *height)
{
    glob_t paths = {0};
    bool valid = false;
    if (glob("/sys/class/drm/card*-Virtual-1/edid", 0, NULL, &paths) == 0 && paths.gl_pathc == 1) {
        FILE *f = fopen(paths.gl_pathv[0], "rb");
        unsigned char edid[128];
        if (f && fread(edid, 1, sizeof(edid), f) == sizeof(edid) &&
            memcmp(edid, "\x00\xff\xff\xff\xff\xff\xff\x00\x55\xac\x01\x00", 12) == 0 &&
            (edid[54] || edid[55])) {
            *width = edid[56] | ((edid[58] & 0xf0) << 4);
            *height = edid[59] | ((edid[61] & 0xf0) << 4);
            valid = true;
        }
        if (f) fclose(f);
    }
    globfree(&paths);
    return valid;
}

static void size(void *data, struct kde_output_device_mode_v2 *proxy, int32_t w, int32_t h)
{
    struct mode *mode = data;
    mode->width = w;
    mode->height = h;
}

static void refresh(void *data, struct kde_output_device_mode_v2 *proxy, int32_t rate) {}
static void preferred(void *data, struct kde_output_device_mode_v2 *proxy) {}

static void removed(void *data, struct kde_output_device_mode_v2 *proxy)
{
    struct mode *mode = data;
    struct mode **link = &monitor.modes;
    while (*link != mode) link = &(*link)->next;
    *link = mode->next;
    if (monitor.current == proxy) monitor.current = NULL;
    wl_proxy_destroy((struct wl_proxy *)proxy);
    free(mode);
}

static const struct kde_output_device_mode_v2_listener modes = {size, refresh, preferred, removed};

// Bind v2 for the connector name. KWin also sends color, scale and position
// properties; this client only handles mode changes and leaves those alone.
static int output_event(const void *impl, void *target, uint32_t opcode,
                        const struct wl_message *message, union wl_argument *args)
{
    const char *event = message->name;
    if (!strcmp(event, "mode")) {
        struct mode *mode = calloc(1, sizeof(*mode));
        if (!mode) exit(EXIT_FAILURE);
        mode->proxy = (struct kde_output_device_mode_v2 *)args[0].o;
        mode->next = monitor.modes;
        monitor.modes = mode;
        kde_output_device_mode_v2_add_listener(mode->proxy, &modes, mode);
    } else if (!strcmp(event, "name")) {
        monitor.is_virtual = !strcmp(args[0].s, "Virtual-1");
    } else if (!strcmp(event, "enabled")) {
        monitor.enabled = args[0].i != 0;
    } else if (!strcmp(event, "current_mode")) {
        monitor.current = (struct kde_output_device_mode_v2 *)args[0].o;
    } else if (!strcmp(event, "done")) {
        dirty = true;
        retries = 0;
    }
    return 0;
}

static void applied(void *data, struct kde_output_configuration_v2 *config)
{
    kde_output_configuration_v2_destroy(config);
    pending = NULL;
    dirty = true;
}

static void failed(void *data, struct kde_output_configuration_v2 *config)
{
    kde_output_configuration_v2_destroy(config);
    pending = NULL;
    if (++retries < 4) dirty = true;
}

static const struct kde_output_configuration_v2_listener result = {.applied = applied, .failed = failed};

static void fit(void)
{
    int w, h;
    if (pending || !dirty || !manager || !monitor.enabled || !monitor.is_virtual) return;
    dirty = false;
    if (!preferred_size(&w, &h)) return;
    struct mode *match = NULL;
    for (struct mode *mode = monitor.modes; mode; mode = mode->next) {
        if (w == mode->width && h == mode->height) {
            if (mode->proxy == monitor.current) return;
            match = mode;
        }
    }
    if (!match) return;
    pending = kde_output_management_v2_create_configuration(manager);
    kde_output_configuration_v2_add_listener(pending, &result, NULL);
    kde_output_configuration_v2_mode(pending, monitor.device, match->proxy);
    kde_output_configuration_v2_apply(pending);
}

static void global(void *data, struct wl_registry *registry, uint32_t id, const char *name, uint32_t version)
{
    if (!strcmp(name, "kde_output_management_v2") && !manager) {
        manager = wl_registry_bind(registry, id, &kde_output_management_v2_interface, 1);
    } else if (!strcmp(name, "kde_output_device_v2") && !monitor.device && version >= 2) {
        monitor.global = id;
        monitor.device = wl_registry_bind(registry, id, &kde_output_device_v2_interface, 2);
        wl_proxy_add_dispatcher((struct wl_proxy *)monitor.device, output_event, NULL, NULL);
    }
}

static void global_removed(void *data, struct wl_registry *registry, uint32_t id)
{
    if (monitor.device && monitor.global == id) {
        while (monitor.modes) removed(monitor.modes, monitor.modes->proxy);
        wl_proxy_destroy((struct wl_proxy *)monitor.device);
        monitor = (struct monitor){0};
    }
}

int main(void)
{
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) return EXIT_FAILURE;
    struct wl_registry *registry = wl_display_get_registry(display);
    const struct wl_registry_listener globals = {global, global_removed};
    wl_registry_add_listener(registry, &globals, NULL);
    while (wl_display_dispatch(display) >= 0) fit();
    wl_display_disconnect(display);
    return 0;
}
