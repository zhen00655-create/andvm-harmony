// SPDX-License-Identifier: GPL-2.0-or-later
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <virgl/virgl_hw.h>
#include <virgl/virtgpu_drm.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    int virgl = open("/dev/dri/renderD128", O_RDWR);
    int venus = open("/dev/dri/renderD128", O_RDWR);
    if (virgl < 0 || venus < 0) { perror("open DRM render node"); return 1; }

    struct drm_virtgpu_resource_create texture = {
        .target=2, .format=VIRGL_FORMAT_R8G8B8A8_UNORM, .bind=2,
        .width=256, .height=256, .depth=1, .array_size=1, .size=256*256*4, .stride=256*4
    };
    if (ioctl(virgl, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, &texture)) { perror("create texture"); return 1; }
    struct drm_virtgpu_context_set_param param = {VIRTGPU_CONTEXT_PARAM_CAPSET_ID, 4};
    struct drm_virtgpu_context_init init = {.num_params=1, .ctx_set_params=(uintptr_t)&param};
    if (ioctl(venus, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &init)) { perror("init Venus context"); return 1; }
    struct drm_virtgpu_resource_create_blob blob = {
        .size=1048576, .blob_mem=VIRTGPU_BLOB_MEM_HOST3D, .blob_flags=VIRTGPU_BLOB_FLAG_USE_MAPPABLE
    };
    if (ioctl(venus, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob)) { perror("create Venus blob"); return 1; }

    // The declared texture exceeds HarmoSail's single-resource limit. The guest
    // backing request stays at one page. 8192 * 4096 RGBA8 texels require
    // 128 MiB, exceeding the 64 MiB per-resource limit at four bytes per texel.
    // The UI checks the asynchronous host reply.
    struct drm_virtgpu_resource_create oversized = {
        .target=2, .format=VIRGL_FORMAT_R8G8B8A8_UNORM, .bind=2,
        .width=8192, .height=4096, .depth=1, .array_size=1, .size=4096, .stride=8192*4
    };
    (void)ioctl(virgl, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, &oversized);
    puts("resources-held");
    fflush(stdout);
    for (int second = 0; second < 90; ++second) {
        if (!access(argv[1], F_OK)) {
            close(venus);
            close(virgl);
            puts("resources-released");
            return 0;
        }
        sleep(1);
    }
    return 1;
}
