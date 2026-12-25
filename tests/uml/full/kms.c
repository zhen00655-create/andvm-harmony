// SPDX-License-Identifier: GPL-2.0-only
// Present two colors through the guest's DRM/KMS API on a disposable test VM.
#include <drm_fourcc.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <linux/netlink.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <errno.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#ifdef HARMOSAIL_TEST_SCANOUT_BLOB
#include <virgl/virgl_hw.h>
#include <virgl/virgl_protocol.h>
#include <virgl/virtgpu_drm.h>

static uint32_t float_channel(uint32_t color, unsigned shift)
{
    float channel = ((color >> shift) & 255) / 255.f;
    uint32_t bits;
    memcpy(&bits, &channel, sizeof(bits));
    return bits;
}

static int clear_blob(int fd, const struct drm_virtgpu_resource_create_blob *blob,
                      uint32_t rgb, uint32_t surface)
{
    uint32_t commands[] = {
        VIRGL_CMD0(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE, VIRGL_OBJ_SURFACE_SIZE),
        surface, blob->res_handle, VIRGL_FORMAT_B8G8R8X8_UNORM, 0, 0,
        VIRGL_CMD0(VIRGL_CCMD_SET_FRAMEBUFFER_STATE, 0, VIRGL_SET_FRAMEBUFFER_STATE_SIZE(1)),
        1, 0, surface,
        VIRGL_CMD0(VIRGL_CCMD_CLEAR, 0, VIRGL_OBJ_CLEAR_SIZE),
        4, float_channel(rgb, 16), float_channel(rgb, 8), float_channel(rgb, 0), float_channel(255, 0), 0, 0, 0
    };
    struct drm_virtgpu_execbuffer submit = {.size = sizeof(commands), .command = (uintptr_t)commands,
        .bo_handles = (uintptr_t)&blob->bo_handle, .num_bo_handles = 1};
    struct drm_virtgpu_3d_wait wait = {.handle = blob->bo_handle};
    return drmIoctl(fd, DRM_IOCTL_VIRTGPU_EXECBUFFER, &submit) || drmIoctl(fd, DRM_IOCTL_VIRTGPU_WAIT, &wait);
}

static int present_blob(int fd, drmModeRes *res, drmModeConnector *conn, drmModeModeInfo *mode, uint32_t color)
{
    struct drm_virtgpu_context_set_param param = {VIRTGPU_CONTEXT_PARAM_CAPSET_ID, 2};
    struct drm_virtgpu_context_init init = {.num_params = 1, .ctx_set_params = (uintptr_t)&param};
    if (drmIoctl(fd, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &init)) { perror("Virgl2 context"); return 1; }
    uint32_t texture[] = {VIRGL_CMD0(VIRGL_CCMD_PIPE_RESOURCE_CREATE, 0, VIRGL_PIPE_RES_CREATE_SIZE),
        2, VIRGL_FORMAT_B8G8R8X8_UNORM, VIRGL_BIND_RENDER_TARGET | VIRGL_BIND_SCANOUT,
        640, 480, 1, 1, 0, 0, 0, 1};
    struct drm_virtgpu_resource_create_blob blob = {.blob_mem = VIRTGPU_BLOB_MEM_HOST3D,
        .blob_id = 1, .size = 640 * 480 * 4, .cmd_size = sizeof(texture), .cmd = (uintptr_t)texture};
    if (drmIoctl(fd, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob)) { perror("create scanout blob"); return 1; }
    uint32_t fb, handles[4] = {blob.bo_handle}, pitches[4] = {640 * 4}, offsets[4] = {0};
    if (drmModeAddFB2(fd, 640, 480, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb, 0) ||
        clear_blob(fd, &blob, color ^ 0xffffff, 1) ||
        drmModeSetCrtc(fd, res->crtcs[0], fb, 0, 0, &conn->connector_id, 1, mode)) {
        perror("set blob scanout"); return 1;
    }
    if (clear_blob(fd, &blob, color, 2) || drmModeDirtyFB(fd, fb, NULL, 0)) {
        perror("flush blob scanout"); return 1;
    }
    printf("DRM Virgl2 blob frame #%06x\n", color);
    fflush(stdout);
    sleep(getenv("HARMOSAIL_HOLD_SCANOUT") ? 90 : 2);
    return 0;
}
#endif

/* A window resize must reach userspace before userspace re-probes the
 * connector. Listen before asking the host test driver to resize it. */
static int wait_hotplug(void)
{
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    struct sockaddr_nl address = {.nl_family = AF_NETLINK, .nl_groups = 1};
    struct timeval timeout = {.tv_sec = 12};
    if (fd < 0 || bind(fd, (struct sockaddr *)&address, sizeof(address)) ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout))) return -1;
    puts("Listening for DRM hotplug");
    fflush(stdout);
    char message[8192];
    for (;;) {
        ssize_t size = recv(fd, message, sizeof(message), 0);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) { close(fd); return -1; }
        int drm = 0, change = 0, hotplug = 0;
        for (char *field = message; field < message + size;) {
            char *end = memchr(field, 0, (size_t)(message + size - field));
            if (!end) break;
            drm |= !strcmp(field, "SUBSYSTEM=drm");
            change |= !strcmp(field, "ACTION=change");
            hotplug |= !strcmp(field, "HOTPLUG=1");
            field = end + 1;
        }
        if (drm && change && hotplug) break;
    }
    close(fd);
    puts("Linux received DRM hotplug");
    return 0;
}

static int check_edid(int fd, const drmModeConnector *conn, unsigned width, unsigned height)
{
    for (int i = 0; i < conn->count_props; ++i) {
        drmModePropertyPtr prop = drmModeGetProperty(fd, conn->props[i]);
        if (!prop) continue;
        int edid = (prop->flags & DRM_MODE_PROP_BLOB) && !strcmp(prop->name, "EDID");
        drmModeFreeProperty(prop);
        if (!edid) continue;
        drmModePropertyBlobPtr blob = drmModeGetPropertyBlob(fd, conn->prop_values[i]);
        if (!blob) return 0;
        int valid = 0;
        if (blob->length == 128) {
            const uint8_t *p = blob->data;
            uint8_t checksum = 0;
            for (unsigned n = 0; n < blob->length; ++n) checksum += p[n];
            unsigned w = p[56] | (p[58] & 0xf0) << 4;
            unsigned h = p[59] | (p[61] & 0xf0) << 4;
            unsigned clock = p[54] | p[55] << 8;
            unsigned htotal = w + p[57] + ((p[58] & 0xf) << 8);
            unsigned vtotal = h + p[60] + ((p[61] & 0xf) << 8);
            valid = !checksum && p[8] == 0x55 && p[9] == 0xac && w == width && h == height &&
                    labs((long)clock * 10000 - (long)60 * htotal * vtotal) <= (width == 640 ? 0 : 5000) &&
                    p[66] == (width * 254 + 800) / 1600 && p[67] == (height * 254 + 800) / 1600;
            if (valid) printf("DRM EDID %ux%u 60 Hz %ux%u mm\n", w, h, p[66], p[67]);
        }
        drmModeFreePropertyBlob(blob);
        return valid;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int portrait = argc == 4 && !strcmp(argv[3], "--wait-portrait");
    if (argc != 3 && !portrait) return 2;
    unsigned width = portrait ? 480 : 640, height = portrait ? 800 : 480;
    if (portrait && wait_hotplug()) { perror("DRM hotplug"); return 1; }
    const uint32_t colors[2] = {strtoul(argv[1], NULL, 16), strtoul(argv[2], NULL, 16)};
    int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("DRM card"); return 1; }
    drmModeRes *res = drmModeGetResources(fd);
    if (!res || !res->count_connectors || !res->count_crtcs) return 1;
    drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[0]);
    if (!conn || conn->connection != DRM_MODE_CONNECTED || !check_edid(fd, conn, width, height)) return 1;
    drmModeModeInfo *mode = NULL;
    for (int i = 0; i < conn->count_modes; ++i)
        if (conn->modes[i].hdisplay == width && conn->modes[i].vdisplay == height) mode = conn->modes+i;
    if (!mode) return 1;
#ifdef HARMOSAIL_TEST_SCANOUT_BLOB
    if (!strcmp(argv[1], "--blob")) return present_blob(fd, res, conn, mode, colors[1]);
#endif
    struct drm_mode_create_dumb buffer = {.width = width, .height = height, .bpp = 32};
    if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &buffer)) { perror("create dumb"); return 1; }
    uint32_t fb, handles[4] = {buffer.handle}, pitches[4] = {buffer.pitch}, offsets[4] = {0};
    if (drmModeAddFB2(fd, width, height, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb, 0)) {
        perror("add framebuffer"); return 1;
    }
    struct drm_mode_map_dumb map = {.handle = buffer.handle};
    if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map)) { perror("map offset"); return 1; }
    uint8_t *mem = mmap(NULL, buffer.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map.offset);
    if (mem == MAP_FAILED) { perror("mmap framebuffer"); return 1; }
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t *row = (uint32_t *)(mem + y*buffer.pitch);
        for (uint32_t x = 0; x < width; ++x) row[x] = colors[y / (height / 2)];
    }
    if (drmModeSetCrtc(fd, res->crtcs[0], fb, 0, 0, &conn->connector_id, 1, mode)) {
        perror("set CRTC"); return 1;
    }
    if (drmModeDirtyFB(fd, fb, NULL, 0)) { perror("flush scanout"); return 1; }
    puts("KMS frame presented");
    fflush(stdout);
    sleep(2);
    munmap(mem, buffer.size);
    drmModeFreeConnector(conn);
    drmModeFreeResources(res);
    close(fd);
    return 0;
}
