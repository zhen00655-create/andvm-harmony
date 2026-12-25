// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/audio/capture_source.hpp"
#include "device/audio/period_clock.hpp"
#include "device/audio/playback_sink.hpp"
#include "device/audio/protocol.hpp"
#include "device/audio/virtio_sound_device.hpp"
#include "device/vhost_user/in_process_vhost_user_service.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#ifdef __OHOS__
#include "microphone.hpp"
#include <hilog/log.h>
#include <ohaudio/native_audiorenderer.h>
#include <ohaudio/native_audiostreambuilder.h>
#endif

namespace {
using namespace uml::audio;
std::unique_ptr<uml::gpu::InProcessVhostUserService> sound;
#ifdef __OHOS__
class Speaker final : public PlaybackSink {
    struct Period {
        uint64_t request{};
        PlaybackOutcome outcome{};
        std::vector<uint8_t> bytes;
    };
    std::shared_ptr<Waker> waker_;
    OH_AudioRenderer *renderer_{};
    std::mutex mutex_;
    std::vector<Period> periods_;
    size_t periodBytes_{}, offset_{};
    uint64_t submitted_{}, consumed_{}, returned_{}, frames_{};
    bool logged_{};

    static OH_AudioData_Callback_Result render(OH_AudioRenderer *, void *user, void *dest,
                                               int32_t size) {
        if (!dest || size <= 0)
            return AUDIO_DATA_CALLBACK_RESULT_INVALID;
        static_cast<Speaker *>(user)->renderInto(static_cast<uint8_t *>(dest),
                                                 static_cast<size_t>(size));
        return AUDIO_DATA_CALLBACK_RESULT_VALID;
    }
    void renderInto(uint8_t *dest, size_t size) noexcept {
        std::memset(dest, 0, size);
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock)
            return;
        bool complete = false;
        while (size && consumed_ < submitted_) {
            auto &period = periods_[consumed_ % periods_.size()];
            size_t count = std::min(size, periodBytes_ - offset_);
            std::memcpy(dest, period.bytes.data() + offset_, count);
            offset_ += count;
            dest += count;
            size -= count;
            if (offset_ == periodBytes_) {
                period.outcome = PlaybackOutcome::played;
                frames_ += periodBytes_ / 4;
                ++consumed_;
                offset_ = 0;
                complete = true;
            }
        }
        lock.unlock();
        if (complete)
            waker_->notify();
    }

  public:
    explicit Speaker(std::shared_ptr<Waker> waker) : waker_(std::move(waker)) {}
    ~Speaker() override { release(); }
    bool configure(const PlaybackParameters &p) override {
        release();
        if (p.sampleRate != 48000 || p.channels != 2 || p.bytesPerSample != 2 || !p.periodBytes ||
            p.periodBytes % 4 || p.bufferBytes < p.periodBytes ||
            p.bufferBytes > protocol::maximumBufferBytes)
            return false;
        const size_t count = p.bufferBytes / p.periodBytes;
        if (count > protocol::maximumPeriods)
            return false;
        std::lock_guard lock(mutex_);
        if (submitted_ != returned_)
            return false;
        periods_.resize(count);
        for (auto &entry : periods_)
            entry.bytes.resize(p.periodBytes);
        periodBytes_ = p.periodBytes;
        return true;
    }
    bool prepare() override {
        if (renderer_)
            return true;
        OH_AudioStreamBuilder *builder = nullptr;
        if (OH_AudioStreamBuilder_Create(&builder, AUDIOSTREAM_TYPE_RENDERER) != AUDIOSTREAM_SUCCESS)
            return false;
        bool ok = OH_AudioStreamBuilder_SetSamplingRate(builder, 48000) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetChannelCount(builder, 2) == AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetSampleFormat(builder, AUDIOSTREAM_SAMPLE_S16LE) ==
                      AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetRendererInfo(builder, AUDIOSTREAM_USAGE_MUSIC) ==
                      AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_SetRendererWriteDataCallback(builder, render, this) ==
                      AUDIOSTREAM_SUCCESS &&
                  OH_AudioStreamBuilder_GenerateRenderer(builder, &renderer_) == AUDIOSTREAM_SUCCESS;
        OH_AudioStreamBuilder_Destroy(builder);
        return ok;
    }
    bool start() override {
        return renderer_ && OH_AudioRenderer_Start(renderer_) == AUDIOSTREAM_SUCCESS;
    }
    void stop() noexcept override {
        if (renderer_)
            OH_AudioRenderer_Stop(renderer_);
    }
    void release() noexcept override {
        if (renderer_) {
            OH_AudioRenderer_Release(renderer_);
            renderer_ = nullptr;
        }
        std::lock_guard lock(mutex_);
        while (consumed_ < submitted_) {
            periods_[consumed_ % periods_.size()].outcome = PlaybackOutcome::discarded;
            ++consumed_;
        }
        offset_ = 0;
        if (consumed_ > returned_)
            waker_->notify();
    }
    void reset() noexcept override {
        release();
        std::lock_guard lock(mutex_);
        periods_.clear();
        submitted_ = consumed_ = returned_ = frames_ = 0;
        logged_ = false;
    }
    PlaybackEnqueueResult enqueue(uint64_t request, std::span<const uint8_t> pcm) override {
        std::lock_guard lock(mutex_);
        if (!renderer_ || pcm.size() != periodBytes_ || periods_.empty())
            return PlaybackEnqueueResult::failed;
        if (submitted_ - returned_ >= periods_.size())
            return PlaybackEnqueueResult::retry;
        auto &entry = periods_[submitted_ % periods_.size()];
        entry.request = request;
        std::memcpy(entry.bytes.data(), pcm.data(), pcm.size());
        ++submitted_;
        return PlaybackEnqueueResult::accepted;
    }
    void handleEvents() override {}
    bool takeCompletion(PlaybackCompletion &result) override {
        std::lock_guard lock(mutex_);
        if (returned_ == consumed_)
            return false;
        auto &entry = periods_[returned_ % periods_.size()];
        result = {entry.request, 0, entry.outcome};
        ++returned_;
        if (!logged_ && result.outcome == PlaybackOutcome::played) {
            OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HarmoSailAudio",
                         "OH_AudioRenderer consumed %{public}llu guest PCM frames at 48000 Hz",
                         static_cast<unsigned long long>(frames_));
            logged_ = true;
        }
        return true;
    }
};
#endif
} // namespace
extern "C" int harmosail_audio_start(char *option, size_t length) {
    if (!option || length < 64 || sound)
        return -EINVAL;
    try {
        sound =
            std::make_unique<uml::gpu::InProcessVhostUserService>("Virtio Sound", "harmosail-audio", [] {
                auto clock = makePeriodClock();
#ifdef __OHOS__
                std::unique_ptr<PlaybackSink> sink = std::make_unique<Speaker>(clock);
                auto source = harmosail::audio::makeMicrophone(clock);
#else
                auto sink = makeNullPlaybackSink();
                auto source = makeSilentCaptureSource();
#endif
                return std::make_unique<VirtioSoundDevice>(std::move(sink), std::move(source), clock);
            });
        auto name = sound->takeConnectionName();
        std::snprintf(option, length, "virtio_uml.device=%s:%u", name.c_str(), protocol::deviceId);
        return 1;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "HarmoSail audio: %s\n", e.what());
        sound.reset();
        return -EIO;
    }
}
extern "C" void harmosail_audio_stop() { sound.reset(); }
