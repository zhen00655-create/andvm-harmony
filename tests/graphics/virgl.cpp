// SPDX-License-Identifier: GPL-2.0-or-later
#include "virgl_host.hpp"
#include <virgl/virgl_hw.h>
#include <virgl/virgl_protocol.h>
#include <sys/uio.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <vector>

int main() {
    harmosail::graphics::VirglHost renderer;
    if (!renderer.start()) return 1;
    uint32_t version{}, size{};
    virgl_renderer_get_cap_set(2, &version, &size);
    if (!version || !size || size > 65536) return 2;
    std::vector<uint32_t> caps((size + 3) / 4);
    virgl_renderer_fill_caps(2, version, caps.data());

    constexpr uint32_t context = 1, texture = 2, surface = 3;
    if (!caps.front() || virgl_renderer_context_create_with_flags(context, 2, 6, "harmosail")) return 3;
    std::printf("Virgl2 context passed with capset version %u and %u bytes\n", version, size);
    constexpr uint32_t texture2d = 2, clearColor0 = 1U << 2, format = VIRGL_FORMAT_R8G8B8A8_UNORM;
    constexpr uint32_t edge = 8;
    virgl_renderer_resource_create_args resource{texture, texture2d, format,
        VIRGL_RES_BIND_RENDER_TARGET, edge, edge, 1, 1, 0, 0, 0};
    std::array<uint32_t, edge * edge> result{};
    iovec backing{result.data(), sizeof(result)};
    if (virgl_renderer_resource_create(&resource, nullptr, 0) ||
        virgl_renderer_resource_attach_iov(texture, &backing, 1)) return 4;
    virgl_renderer_ctx_attach_resource(context, texture);
    constexpr uint32_t one = std::bit_cast<uint32_t>(1.0f);
    uint32_t commands[] = {
        VIRGL_CMD0(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE, VIRGL_OBJ_SURFACE_SIZE),
        surface, texture, format, 0, 0,
        VIRGL_CMD0(VIRGL_CCMD_SET_FRAMEBUFFER_STATE, 0, VIRGL_SET_FRAMEBUFFER_STATE_SIZE(1)),
        1, 0, surface,
        VIRGL_CMD0(VIRGL_CCMD_CLEAR, 0, VIRGL_OBJ_CLEAR_SIZE),
        clearColor0, 0, one, 0, one, 0, 0, 0
    };
    if (virgl_renderer_submit_cmd(commands, context, std::size(commands))) return 5;
    virgl_box box{0, 0, 0, edge, edge, 1};
    if (virgl_renderer_transfer_read_iov(texture, context, 0, edge * 4, 0, &box, 0, nullptr, 0))
        return 6;
    if (!std::all_of(result.begin(), result.end(), [](uint32_t pixel) { return pixel == 0xff00ff00; }))
        return 7;
    std::printf("Virgl2 framebuffer clear read back %zu green pixels\n", result.size());
    virgl_renderer_ctx_detach_resource(context, texture);
    virgl_renderer_resource_unref(texture);
    virgl_renderer_context_destroy(context);
    return 0;
}
