// SPDX-License-Identifier: GPL-2.0-or-later
#include "microphone.hpp"
#include "device/audio/microphone_capture_source.hpp"
#include <accesstoken/ability_access_control.h>
#include <ohaudio/native_audiocapturer.h>
#include <ohaudio/native_audiostreambuilder.h>

namespace {
using namespace uml::audio;
using uml::platform::MicrophonePermission;
std::atomic<bool> enabled{false};

class Authorization final : public uml::platform::MicrophoneAuthorization {
public:
    MicrophonePermission permission() const noexcept override {
        return OH_AT_CheckSelfPermission("ohos.permission.MICROPHONE")
            ? MicrophonePermission::granted : MicrophonePermission::denied;
    }
    // ArkUI owns the foreground permission prompt. A guest open only reads its result.
    void request(std::function<void(MicrophonePermission)> done) override { done(permission()); }
};

auto microphoneSwitch() {
    static auto setting = std::make_shared<MicrophoneSwitch>(std::make_shared<Authorization>());
    return setting;
}

class Microphone final : public MicrophoneInput {
    OH_AudioCapturer *capturer_{};
    CaptureRing *ring_{};
    unsigned frameBytes_{};

    static void captured(OH_AudioCapturer *, void *user, void *data, int32_t bytes) {
        auto &input = *static_cast<Microphone *>(user);
        if (!enabled.load() || !data || bytes <= 0) return;
        size_t size = static_cast<size_t>(bytes);
        size -= size % input.frameBytes_;
        if (size) input.ring_->write({static_cast<const uint8_t *>(data), size}, input.ring_->epoch());
    }

public:
    ~Microphone() override { stop(); }
    bool start(uint8_t channels, CaptureRing &ring) noexcept override {
        if (capturer_ || (channels != 1 && channels != 2) || !enabled.load()) return false;
        OH_AudioStreamBuilder *builder = nullptr;
        if (OH_AudioStreamBuilder_Create(&builder, AUDIOSTREAM_TYPE_CAPTURER) != AUDIOSTREAM_SUCCESS)
            return false;
        ring_ = &ring;
        frameBytes_ = channels * sizeof(int16_t);
        bool ok = OH_AudioStreamBuilder_SetSamplingRate(builder, 48000) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetChannelCount(builder, channels) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetSampleFormat(builder, AUDIOSTREAM_SAMPLE_S16LE) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetCapturerInfo(builder, AUDIOSTREAM_SOURCE_TYPE_MIC) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetCapturerReadDataCallback(builder, captured, this) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_GenerateCapturer(builder, &capturer_) == AUDIOSTREAM_SUCCESS;
        OH_AudioStreamBuilder_Destroy(builder);
        if (ok && enabled.load() && OH_AudioCapturer_Start(capturer_) == AUDIOSTREAM_SUCCESS) return true;
        stop();
        return false;
    }
    void stop() noexcept override {
        if (capturer_) {
            OH_AudioCapturer_Stop(capturer_);
            OH_AudioCapturer_Release(capturer_);
            capturer_ = nullptr;
        }
        ring_ = nullptr;
    }
};
}

std::unique_ptr<uml::audio::CaptureSource> harmosail::audio::makeMicrophone(std::shared_ptr<const uml::audio::Waker> waker) {
    return uml::audio::makeMicrophoneCaptureSource(microphoneSwitch(), std::make_unique<Microphone>(), std::move(waker));
}

extern "C" bool harmosail_microphone_enable(bool on) {
    auto setting = microphoneSwitch();
    if (on && Authorization{}.permission() == MicrophonePermission::granted) {
        enabled.store(true);
        setting->restore();
        return true;
    }
    enabled.store(false);
    setting->disable();
    return false;
}
