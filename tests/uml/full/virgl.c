// SPDX-License-Identifier: GPL-2.0-or-later
// Submit a real Virgl clear through the Linux DRM render node and check mmap.
#include <drm.h>
#include <virtgpu_drm.h>
#include <virgl/virgl_hw.h>
#include <virgl/virgl_protocol.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static uint32_t channel(unsigned byte) {
    const float value = byte / 255.0f;
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

int main(int argc, char **argv) {
    char *end;
    if (argc != 2 || strlen(argv[1]) != 6) return 2;
    unsigned long rgb = strtoul(argv[1], &end, 16);
    if (*end || rgb > 0xffffff) return 2;
    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("open renderD128"); return 1; }
    uint64_t available = 0;
    struct drm_virtgpu_getparam query = {.param=VIRTGPU_PARAM_3D_FEATURES, .value=(uintptr_t)&available};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_GETPARAM, &query) || !available) {
        fprintf(stderr, "Virtio GPU 3D unavailable\n"); return 1;
    }
    union virgl_caps caps = {0};
    struct drm_virtgpu_get_caps cap = {.cap_set_id=2, .cap_set_ver=2,
        .addr=(uintptr_t)&caps, .size=sizeof(caps)};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_GET_CAPS, &cap)) { perror("get virgl2 caps"); return 1; }
    enum { edge=8, surface=1, texture2d=2, render_target=2, clear_color0=4 };
    struct drm_virtgpu_resource_create r = {.target=texture2d, .format=VIRGL_FORMAT_R8G8B8A8_UNORM,
        .bind=render_target, .width=edge, .height=edge, .depth=1, .array_size=1,
        .size=4096, .stride=edge*4};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, &r)) { perror("create texture"); return 1; }
    unsigned red = (rgb >> 16) & 255, green = (rgb >> 8) & 255, blue = rgb & 255;
    uint32_t commands[] = {
        VIRGL_CMD0(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE, VIRGL_OBJ_SURFACE_SIZE),
        surface, r.res_handle, r.format, 0, 0,
        VIRGL_CMD0(VIRGL_CCMD_SET_FRAMEBUFFER_STATE, 0, VIRGL_SET_FRAMEBUFFER_STATE_SIZE(1)),
        1, 0, surface,
        VIRGL_CMD0(VIRGL_CCMD_CLEAR, 0, VIRGL_OBJ_CLEAR_SIZE),
        clear_color0, channel(red), channel(green), channel(blue), channel(255), 0, 0, 0
    };
    struct drm_virtgpu_execbuffer submit = {.size=sizeof(commands), .command=(uintptr_t)commands,
        .bo_handles=(uintptr_t)&r.bo_handle, .num_bo_handles=1};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_EXECBUFFER, &submit)) { perror("submit clear"); return 1; }
    struct drm_virtgpu_3d_transfer_from_host read = {.bo_handle=r.bo_handle, .box={0,0,0,edge,edge,1}};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_TRANSFER_FROM_HOST, &read)) { perror("transfer from host"); return 1; }
    struct drm_virtgpu_3d_wait wait = {.handle=r.bo_handle};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_WAIT, &wait)) { perror("wait for readback"); return 1; }
    struct drm_virtgpu_map map = {.handle=r.bo_handle};
    if (ioctl(fd, DRM_IOCTL_VIRTGPU_MAP, &map)) { perror("map texture"); return 1; }
    const uint32_t *pixels = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, map.offset);
    if (pixels == MAP_FAILED) { perror("mmap texture"); return 1; }
    const uint32_t expected = red | green << 8 | blue << 16 | UINT32_C(0xff000000);
    for (unsigned i = 0; i < edge * edge; ++i) {
        if (pixels[i] != expected) {
            fprintf(stderr, "pixel %u = %08" PRIx32 ", expected %08" PRIx32 "\n", i, pixels[i], expected);
            return 1;
        }
    }
    printf("DRM Virgl2 clear read back 64 pixels RGB #%06lx\n", rgb);
    munmap((void*)pixels, 4096);
    close(fd);
    return 0;
}
