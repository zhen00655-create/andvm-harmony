// SPDX-License-Identifier: GPL-2.0-or-later
// Verify the in-process Venus service and both views of its shared command memory.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>
#include <virgl/virglrenderer.h>

int main(void) {
    const uint32_t venus = 4, ctx = 1, resource = 1;
    const size_t bytes = 4096;
    int status = 1, fd = -1;
    bool has_context = false, has_blob = false, mapped = false;
    void *view = MAP_FAILED, *renderer_view = NULL;
    uint64_t size = 0;
    uint32_t version = 0, length = 0, type = 0;
    struct virgl_renderer_callbacks callbacks = {.version = 3};
    const int flags = VIRGL_RENDERER_NO_VIRGL | VIRGL_RENDERER_VENUS | VIRGL_RENDERER_RENDER_SERVER;
    if (virgl_renderer_init(&status, flags, &callbacks)) return 1;
    virgl_renderer_get_cap_set(venus, &version, &length);
    if (!length || length > 4096 || version != 0) goto finish;
    if (virgl_renderer_context_create_with_flags(ctx, venus, 5, "check")) goto finish;
    has_context = true;
    const struct virgl_renderer_resource_create_blob_args blob = {
        .res_handle = resource, .ctx_id = ctx, .blob_mem = VIRGL_RENDERER_BLOB_MEM_HOST3D,
        .blob_flags = VIRGL_RENDERER_BLOB_FLAG_USE_MAPPABLE, .blob_id = 0, .size = bytes,
    };
    if (virgl_renderer_resource_create_blob(&blob)) goto finish;
    has_blob = true;
    if (virgl_renderer_resource_export_blob(resource, &type, &fd) ||
        type != VIRGL_RENDERER_BLOB_FD_TYPE_SHM || fd < 0) goto finish;
    view = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (view == MAP_FAILED || virgl_renderer_resource_map(resource, &renderer_view, &size)) goto finish;
    mapped = true;
    if (size != bytes) goto finish;
    volatile uint32_t *client = view, *server = renderer_view;
    for (size_t i = 0; i < bytes / sizeof(*client); ++i) {
        client[i] = (uint32_t)i ^ 0x73fa21;
        if (server[i] != client[i]) goto finish;
        server[i] = ~client[i];
        if (client[i] != ~((uint32_t)i ^ 0x73fa21)) goto finish;
    }
    printf("Venus context exported %zu shared bytes with bidirectional readback\n", bytes);
    status = 0;
finish:
    if (mapped) virgl_renderer_resource_unmap(resource);
    if (view != MAP_FAILED) munmap(view, bytes);
    if (fd >= 0) close(fd);
    if (has_blob) virgl_renderer_resource_unref(resource);
    if (has_context) virgl_renderer_context_destroy(ctx);
    virgl_renderer_cleanup(&status);
    return status;
}
