// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace harmosail {
// Decode from the current offset into a new, empty application-owned file.
// Both descriptors belong to the caller.
// Return the allocated bytes of the finished sparse image.
// A bounded HAP resource shares its descriptor with other ZIP entries.
int64_t decompressStarter(int source, int destination, int64_t offset = 0, int64_t length = -1);
}
