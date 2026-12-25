// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace harmosail::graphics {
// Virtio GPU cursor resources are 64 x 64. Keep a private copy so later
// resource destruction or scanout flushes cannot leave a dangling sprite.
struct CursorPlane {
    static constexpr unsigned side = 64;
    std::array<uint8_t, side * side * 4> pixels{};
    int32_t x{}, y{};
    bool visible{};
    uint64_t shapeRevision{};

    void composite(uint8_t* dst, unsigned width, unsigned height) const {
        if (!visible) return;
        // Linux virtgpu forwards the DRM plane origin in CRTC coordinates.
        // The compositor already positioned the sprite around its hotspot.
        const int64_t left = x;
        const int64_t top = y;
        const int64_t endX = std::min<int64_t>(width, left + side);
        const int64_t endY = std::min<int64_t>(height, top + side);
        for (int64_t row = std::max<int64_t>(top, 0); row < endY; ++row) {
            for (int64_t col = std::max<int64_t>(left, 0); col < endX; ++col) {
                const auto* src = pixels.data() + 4 * ((row - top) * side + col - left);
                if (!src[3]) continue;
                auto* out = dst + 4 * (row * width + col);
                // DRM cursor color channels are premultiplied by alpha.
                for (int c = 0; c < 3; ++c)
                    out[c] = std::min(255, src[c] + (out[c] * (255 - src[3]) + 127) / 255);
                out[3] = 255;
            }
        }
    }
};
}
