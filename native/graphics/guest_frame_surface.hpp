// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>

namespace harmosail::graphics {
bool startFrameSurface(uint64_t surfaceId);
void stopFrameSurface(uint64_t surfaceId);
}
