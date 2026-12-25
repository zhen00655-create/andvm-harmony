// SPDX-License-Identifier: GPL-2.0-only
#include "cursor_plane.hpp"
#include <cassert>

int main() {
    harmosail::graphics::CursorPlane cursor;
    std::array<uint8_t, 16> frame{};
    frame.fill(80);
    cursor.x = cursor.y = -1;
    auto* pixel = cursor.pixels.data() + (cursor.side + 1) * 4;
    pixel[0] = 100;
    pixel[3] = 128;
    cursor.composite(frame.data(), 2, 2);
    assert(frame[0] == 80);
    cursor.visible = true;
    cursor.composite(frame.data(), 2, 2);
    assert(frame[0] == 140 && frame[1] == 40 && frame[3] == 255 && frame[4] == 80);
    cursor.x = cursor.y = 0;
    cursor.composite(frame.data(), 2, 2);
    assert(frame[12] == 140 && frame[13] == 40);
    auto before = frame;
    cursor.x = INT32_MIN;
    cursor.y = INT32_MAX;
    cursor.composite(frame.data(), 2, 2);
    assert(frame == before);
}
