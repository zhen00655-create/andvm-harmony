// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace harmosail::graphics {
// Versioned C export, shared by the GPU service and the optional runtime reader.
// A zero budget means the corresponding device capability is unavailable.
struct DisplayMemory {
    uint64_t legacyBytes, legacyBudget;
    uint64_t virglBytes, virglBudget;
    uint64_t blobBytes, blobBudget;
    uint64_t refusals;
};
struct GraphicsHolder {
    uint64_t bytes;
    uint32_t pid, contextId;
    char name[65];
};
struct GraphicsHolders {
    static constexpr unsigned capacity = 8;
    uint32_t count;
    uint64_t totalBytes;
    GraphicsHolder rows[capacity];
};
}
extern "C" bool harmosail_display_memory_v1(harmosail::graphics::DisplayMemory* result);
extern "C" bool harmosail_virgl_holders_v1(harmosail::graphics::GraphicsHolders* result);
extern "C" bool harmosail_venus_holders_v1(harmosail::graphics::GraphicsHolders* result);
