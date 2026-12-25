// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "device/gpu/protocol.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace harmosail::graphics {
inline constexpr size_t maximumVirglResourceBytes = 64U << 20;
inline size_t virglResourceCharge(const uml::gpu::protocol::GpuResourceCreate3d& q) {
    using uml::gpu::protocol::GpuFormat;
    if (!q.width || !q.height || !q.depth || !q.arraySize || q.target > 8 || q.lastLevel > 15)
        return 0;
    // Account the ordinary 32-bit desktop formats at their real texel size.
    // Unknown formats retain the conservative 128-bit upper bound.
    size_t bytes = 16;
    switch (static_cast<GpuFormat>(q.format)) {
    case GpuFormat::b8g8r8a8Unorm: case GpuFormat::b8g8r8x8Unorm:
    case GpuFormat::a8r8g8b8Unorm: case GpuFormat::x8r8g8b8Unorm:
    case GpuFormat::r8g8b8a8Unorm: case GpuFormat::x8b8g8r8Unorm:
    case GpuFormat::a8b8g8r8Unorm: case GpuFormat::r8g8b8x8Unorm:
        bytes = 4; break;
    }
    // Virgl's packed 10-bit RGB formats are 32 bits per texel too. They
    // are not part of the legacy virtio 2D GpuFormat enum. Mesa may select
    // B10G10R10X2 for an EGL window even when only 8-bit channels are required.
    switch (q.format) {
    case 8:   // VIRGL_FORMAT_R10G10B10A2_UNORM
    case 131: // VIRGL_FORMAT_B10G10R10A2_UNORM
    case 233: // VIRGL_FORMAT_B10G10R10X2_UNORM
    case 308: // VIRGL_FORMAT_R10G10B10X2_UNORM
        bytes = 4; break;
    }
    if (q.target == 0) bytes = 1; // Buffer width is already in bytes.
    const uint32_t factors[] = {q.width, q.height, q.depth, q.arraySize,
        std::max(uint32_t(q.sampleCount), 1U), q.lastLevel ? 2U : 1U};
    for (uint32_t factor : factors) {
        if (factor > maximumVirglResourceBytes / bytes) return 0;
        bytes *= factor;
    }
    return bytes;
}
}
