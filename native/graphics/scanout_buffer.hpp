// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <cstdint>

namespace harmosail::graphics {
constexpr int scanoutWidth = 640;
constexpr int scanoutHeight = 480;

// Fit an opaque BGRA guest scanout inside a potentially padded system surface.
inline bool copyScanout(const uint32_t* pixels, uint32_t* destination, int targetWidth,
                        int targetHeight, int strideBytes, int capacityBytes,
                        int sourceWidth = scanoutWidth, int sourceHeight = scanoutHeight) {
    if (sourceWidth <= 0 || sourceHeight <= 0 || !pixels || !destination || targetWidth <= 0 || targetHeight <= 0 || strideBytes % 4 ||
        targetWidth > strideBytes / 4 || strideBytes > capacityBytes / targetHeight) return false;
    const int drawWidth = std::min<int64_t>(targetWidth, int64_t(targetHeight) * sourceWidth / sourceHeight);
    const int drawHeight = std::min<int64_t>(targetHeight, int64_t(targetWidth) * sourceHeight / sourceWidth);
    if (drawWidth == 0 || drawHeight == 0) return false;
    const int left = (targetWidth - drawWidth) / 2;
    const int top = (targetHeight - drawHeight) / 2;
    auto* row = destination;
    constexpr uint32_t opaque = 0xff000000;
    for (int y = 0; y < targetHeight; ++y, row += strideBytes / 4) {
        if (y < top || y >= top + drawHeight) {
            std::fill_n(row, targetWidth, opaque);
            continue;
        }
        std::fill_n(row, left, opaque);
        const auto* src = pixels + (int64_t(y - top) * sourceHeight / drawHeight) * sourceWidth;
        for (int x = 0; x < drawWidth; ++x)
            row[left + x] = opaque | src[int64_t(x) * sourceWidth / drawWidth];
        std::fill(row + left + drawWidth, row + targetWidth, opaque);
    }
    return true;
}
}
