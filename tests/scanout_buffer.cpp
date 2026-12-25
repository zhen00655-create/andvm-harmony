// SPDX-License-Identifier: GPL-2.0-only
#include "scanout_buffer.hpp"
#include <vector>

int main() {
    using namespace harmosail::graphics;
    std::vector<uint32_t> source(scanoutWidth * scanoutHeight);
    for (int y = 0; y < scanoutHeight; ++y)
        for (int x = 0; x < scanoutWidth; ++x)
            source[y * scanoutWidth + x] = (y << 10) | x;

    // Actual transition observed on the phone. The final row is a letterbox
    // row and each destination row has padding owned by the allocator.
    constexpr int width = 1182, height = 887, stride = 4864 / 4;
    constexpr uint32_t untouched = 0x12345678;
    std::vector<uint32_t> target(stride * height, untouched);
    const int bytes = stride * height * 4;
    if (copyScanout(source.data(), target.data(), width, height, stride * 4, bytes - 1) ||
        copyScanout(source.data(), target.data(), width, height, width * 4 - 4, bytes))
        return 1;
    if (!copyScanout(source.data(), target.data(), width, height, stride * 4, bytes))
        return 1;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < stride; ++x) {
            uint32_t expected = untouched;
            if (x < width) {
                expected = 0xff000000;
                if (y < 886)
                    expected |= source[(y * scanoutHeight / 886) * scanoutWidth + x * scanoutWidth / width];
            }
            if (target[y * stride + x] != expected) return 1;
        }
    }
    // A reshaped guest can be taller than the PiP surface. Its horizontal
    // bars and row stride must be based on the current guest dimensions.
    const uint32_t portrait[] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint32_t square[16] = {};
    if (!copyScanout(portrait, square, 4, 4, 16, sizeof(square), 2, 4)) return 1;
    if (square[0] != 0xff000000 || square[1] != 0xff000001 ||
        square[14] != 0xff000008 || square[15] != 0xff000000) return 1;
    uint32_t wide[8] = {};
    if (!copyScanout(source.data(), wide, 4, 2, 16, sizeof(wide))) return 1;
    return wide[4] == 0xff000000 && wide[6] == (0xff000000 | source[240 * scanoutWidth + 320]) &&
        wide[7] == 0xff000000 ? 0 : 1;
}
