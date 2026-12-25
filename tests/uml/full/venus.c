// SPDX-License-Identifier: GPL-2.0-or-later
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <virgl/virtgpu_drm.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    char *end;
    uint32_t nonce = strtoul(argv[1], &end, 16);
    if (*end) return 2;
    int dev = open("/dev/dri/renderD128", O_RDWR);
    if (dev < 0) { perror("open render node"); return 1; }
    struct drm_virtgpu_context_set_param param = {VIRTGPU_CONTEXT_PARAM_CAPSET_ID, 4};
    struct drm_virtgpu_context_init init = {.num_params=1, .ctx_set_params=(uintptr_t)&param};
    if (ioctl(dev, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &init)) { perror("Venus context"); return 1; }
    enum { size = 65536 };
    struct drm_virtgpu_resource_create_blob blob = {.size=size, .blob_mem=VIRTGPU_BLOB_MEM_HOST3D,
        .blob_flags=VIRTGPU_BLOB_FLAG_USE_MAPPABLE};
    if (ioctl(dev, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &blob)) { perror("Venus blob"); return 1; }
    struct drm_virtgpu_map range = {.handle=blob.bo_handle};
    if (ioctl(dev, DRM_IOCTL_VIRTGPU_MAP, &range)) { perror("map offset"); return 1; }
    volatile uint32_t *first = mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,dev,range.offset);
    volatile uint32_t *second = mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,dev,range.offset);
    if (first == MAP_FAILED || second == MAP_FAILED) { perror("map shared memory"); return 1; }
    for (size_t i = 0; i < size/sizeof(*first); i++) {
        first[i] = nonce ^ i;
        if (second[i] != (nonce ^ i)) return 1;
        second[i] = ~(nonce ^ (uint32_t)i);
        if (first[i] != ~(nonce ^ (uint32_t)i)) return 1;
    }
    if (munmap((void *)first,size) || munmap((void *)second,size)) return 1;
    struct drm_gem_close close_blob = {.handle=blob.bo_handle};
    if (ioctl(dev, DRM_IOCTL_GEM_CLOSE, &close_blob)) { perror("close blob"); return 1; }
    close(dev);
    printf("DRM Venus mapped and verified 65536 bytes seed %08x\n", nonce);
    return 0;
}
