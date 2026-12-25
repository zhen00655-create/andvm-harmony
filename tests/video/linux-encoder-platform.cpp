// SPDX-License-Identifier: GPL-2.0-or-later
// The Linux protocol runner uses Kernarium's synthetic encoder. Hardware
// encoding is a separate test of the signed Harmony application.
#include "video_encoder.hpp"

namespace uml::platform {
std::vector<VideoEncodeCapability> videoEncodeCapabilities() { return {}; }
std::unique_ptr<VideoEncoder> makeVideoEncoder() { return {}; }
}
