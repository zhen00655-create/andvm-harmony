// SPDX-License-Identifier: GPL-2.0-or-later
#include <cstddef>
#ifdef __OHOS__
#include "device/video/virtio_video_device.hpp"
#include "device/video/virtio_video_encoder_device.hpp"
#include "device/vhost_user/in_process_vhost_user_service.hpp"
#include <cerrno>
#include <cstdio>
#include <utility>

namespace {
std::unique_ptr<uml::gpu::InProcessVhostUserService> decoder;
std::unique_ptr<uml::gpu::InProcessVhostUserService> encoder;
}

extern "C" int harmosail_video_start(char *option, std::size_t size) {
    if (!option || size < 64 || decoder) return -EINVAL;
    try {
        auto caps = uml::platform::videoDecodeCapabilities();
        if (caps.empty()) return 0;
        decoder = std::make_unique<uml::gpu::InProcessVhostUserService>(
            "Virtio video decoder", "harmosail-video", [caps = std::move(caps)] {
                return std::make_unique<uml::video::VirtioVideoDevice>(caps, uml::platform::makeVideoDecoder);
            });
        auto name = decoder->takeConnectionName();
        std::snprintf(option, size, "virtio_uml.device=%s:%u", name.c_str(), uml::video::deviceId);
        return 1;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "HarmoSail video: %s\n", error.what());
        decoder.reset();
        return -EIO;
    }
}
extern "C" int harmosail_encoder_start(char *option, std::size_t size) {
    if (!option || size < 64 || encoder) return -EINVAL;
    try {
        auto caps = uml::platform::videoEncodeCapabilities();
        if (caps.empty()) return 0;
        encoder = std::make_unique<uml::gpu::InProcessVhostUserService>(
            "Virtio video encoder", "harmosail-encoder", [caps = std::move(caps)] {
                return std::make_unique<uml::video::VirtioVideoEncoderDevice>(caps, uml::platform::makeVideoEncoder);
            });
        auto name = encoder->takeConnectionName();
        std::snprintf(option, size, "virtio_uml.device=%s:%u", name.c_str(), uml::video::encoderDeviceId);
        return 1;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "HarmoSail encoder: %s\n", error.what());
        encoder.reset();
        return -EIO;
    }
}
extern "C" void harmosail_video_stop() {
    encoder.reset();
    decoder.reset();
}
#else
extern "C" int harmosail_video_start(char *, std::size_t) { return 0; }
extern "C" int harmosail_encoder_start(char *, std::size_t) { return 0; }
extern "C" void harmosail_video_stop() {}
#endif
