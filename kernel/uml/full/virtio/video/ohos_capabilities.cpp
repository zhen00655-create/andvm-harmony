// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_encoder.hpp"
#include <multimedia/player_framework/native_avcapability.h>
#include <multimedia/player_framework/native_avcodec_base.h>
#include <algorithm>
#include <array>
#include <span>

namespace uml::platform {
const char *harmosailCodecMime(VideoCodec codec) noexcept {
    switch (codec) {
        case VideoCodec::h264: return OH_AVCODEC_MIMETYPE_VIDEO_AVC;
        case VideoCodec::hevc: return OH_AVCODEC_MIMETYPE_VIDEO_HEVC;
        default: return nullptr;
    }
}

namespace {
unsigned maximumLevel(VideoCodec codec, OH_AVCapability *caps, int profile) {
    // Values in NDK enum order, expressed in the stream's level_idc units.
    constexpr std::array<unsigned, 20> avcLevels{10, 9, 11, 12, 13, 20, 21, 22, 30, 31, 32, 40, 41, 42, 50, 51, 52, 60, 61, 62};
    constexpr std::array<unsigned, 13> hevcLevels{30, 60, 63, 90, 93, 120, 123, 150, 153, 156, 180, 183, 186};
    const int32_t *levels = nullptr;
    uint32_t levelCount = 0;
    unsigned maximum = 0;
    if (OH_AVCapability_GetSupportedLevelsForProfile(caps, profile, &levels, &levelCount) != AV_ERR_OK || !levels)
        return 0;
    const std::span<const unsigned> table = codec == VideoCodec::h264 ?
        std::span<const unsigned>(avcLevels) : std::span<const unsigned>(hevcLevels);
    for (int32_t level : std::span(levels, levelCount)) {
        if (level >= 0 && static_cast<size_t>(level) < table.size())
            maximum = std::max(maximum, table[level]);
    }
    return maximum;
}
}

std::vector<VideoDecodeCapability> videoDecodeCapabilities() {
    struct Profile { VideoCodec codec; int native; VideoProfile profile; };
    constexpr Profile profiles[] = {
        {VideoCodec::h264, AVC_PROFILE_BASELINE, VideoProfile::h264Baseline},
        {VideoCodec::h264, AVC_PROFILE_MAIN, VideoProfile::h264Main},
        {VideoCodec::h264, AVC_PROFILE_HIGH, VideoProfile::h264High},
        {VideoCodec::hevc, HEVC_PROFILE_MAIN, VideoProfile::hevcMain}
    };
    std::vector<VideoDecodeCapability> result;
    for (const auto &p : profiles) {
        auto *caps = OH_AVCodec_GetCapabilityByCategory(harmosailCodecMime(p.codec), false, HARDWARE);
        if (!caps || !OH_AVCapability_IsHardware(caps)) continue;
        const int32_t *formats = nullptr, *supported = nullptr;
        uint32_t count = 0, formatCount = 0;
        OH_AVRange width{}, height{};
        if (OH_AVCapability_GetVideoWidthRange(caps, &width) != AV_ERR_OK ||
            OH_AVCapability_GetVideoHeightRange(caps, &height) != AV_ERR_OK ||
            width.maxVal <= 0 || height.maxVal <= 0 ||
            OH_AVCapability_GetVideoSupportedPixelFormats(caps, &formats, &formatCount) != AV_ERR_OK ||
            !formats || std::find(formats, formats + formatCount, AV_PIXEL_FORMAT_NV12) == formats + formatCount ||
            OH_AVCapability_GetSupportedProfiles(caps, &supported, &count) != AV_ERR_OK ||
            !supported || std::find(supported, supported + count, p.native) == supported + count)
            continue;
        const unsigned maximum = maximumLevel(p.codec, caps, p.native);
        if (!maximum) continue;
        result.push_back({p.codec, p.profile, static_cast<uint32_t>(width.maxVal),
                          static_cast<uint32_t>(height.maxVal), maximum, 8});
    }
    return result;
}
std::vector<VideoEncodeCapability> videoEncodeCapabilities() {
    std::vector<VideoEncodeCapability> result;
    for (auto codec : {VideoCodec::h264, VideoCodec::hevc}) {
        auto *caps = OH_AVCodec_GetCapabilityByCategory(harmosailCodecMime(codec), true, HARDWARE);
        if (!caps || !OH_AVCapability_IsHardware(caps) ||
            !OH_AVCapability_IsEncoderBitrateModeSupported(caps, BITRATE_MODE_VBR)) continue;
        const int32_t *formats = nullptr;
        uint32_t count = 0;
        if (OH_AVCapability_GetVideoSupportedPixelFormats(caps, &formats, &count) != AV_ERR_OK ||
            !formats || std::find(formats, formats+count, AV_PIXEL_FORMAT_NV12) == formats+count) continue;
        const auto profile = codec == VideoCodec::h264 ? VideoEncodeProfile::h264Main : VideoEncodeProfile::hevcMain;
        const unsigned level = maximumLevel(codec, caps, codec == VideoCodec::h264 ? int(AVC_PROFILE_MAIN) : int(HEVC_PROFILE_MAIN));
        OH_AVRange width{}, height{}, bitrate{};
        int32_t wa = 0, ha = 0;
        if (!level || OH_AVCapability_GetVideoWidthRange(caps,&width) != AV_ERR_OK ||
            OH_AVCapability_GetVideoHeightRange(caps,&height) != AV_ERR_OK ||
            OH_AVCapability_GetEncoderBitrateRange(caps,&bitrate) != AV_ERR_OK ||
            OH_AVCapability_GetVideoWidthAlignment(caps,&wa) != AV_ERR_OK ||
            OH_AVCapability_GetVideoHeightAlignment(caps,&ha) != AV_ERR_OK ||
            width.minVal <= 0 || height.minVal <= 0 || width.maxVal < width.minVal ||
            height.maxVal < height.minVal || bitrate.maxVal <= 0 || wa <= 0 || ha <= 0) continue;
        VideoEncodeCapability c{};
        c.codec = codec;
        c.profiles.push_back({profile,{RawVideoLayout::nv12},level,false});
        c.minimumWidth = width.minVal; c.maximumWidth = width.maxVal;
        c.minimumHeight = height.minVal; c.maximumHeight = height.maxVal;
        c.sizeAlignment = std::max({2,wa,ha});
        c.rateControls = {VideoRateControl::variableBitrate};
        c.maximumBitrate = bitrate.maxVal;
        c.concurrentSessions = 1;
        result.push_back(std::move(c));
    }
    return result;
}
} // namespace uml::platform
