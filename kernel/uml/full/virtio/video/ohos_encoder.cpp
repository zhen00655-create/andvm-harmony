// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_encoder.hpp"
#include "unique_descriptor.hpp"
#include <multimedia/player_framework/native_avbuffer.h>
#include <multimedia/player_framework/native_avcapability.h>
#include <multimedia/player_framework/native_avcodec_videoencoder.h>
#include <multimedia/player_framework/native_avformat.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace uml::platform {
const char *harmosailCodecMime(VideoCodec codec) noexcept;
namespace {
using Codec = std::shared_ptr<OH_AVCodec>;
using Format = std::unique_ptr<OH_AVFormat, decltype(&OH_AVFormat_Destroy)>;
using Slot = std::pair<uint32_t, OH_AVBuffer *>;

void check(OH_AVErrCode rc, const char *what) {
    if (rc != AV_ERR_OK) throw std::runtime_error(std::string(what) + " returned " + std::to_string(rc));
}
int nativeProfile(VideoEncodeProfile profile) {
    switch (profile) {
    case VideoEncodeProfile::h264Baseline: return AVC_PROFILE_BASELINE;
    case VideoEncodeProfile::h264Main: return AVC_PROFILE_MAIN;
    case VideoEncodeProfile::h264High: return AVC_PROFILE_HIGH;
    case VideoEncodeProfile::hevcMain: return HEVC_PROFILE_MAIN;
    default: return -1;
    }
}
int readInt(OH_AVFormat *f, const char *key) {
    int32_t n = 0;
    if (!f || !OH_AVFormat_GetIntValue(f, key, &n)) throw std::runtime_error(key);
    return n;
}

struct Input {
    Codec codec;
    Slot slot;
    uint8_t *address;
    unsigned stride, slice, height;
    int32_t used;
};
class NativeFrame final : public WritableVideoFrame {
public:
    explicit NativeFrame(std::shared_ptr<Input> owner) : input(std::move(owner)) {}
    std::size_t planeCount() const noexcept override { return 2; }
    std::span<uint8_t> plane(std::size_t i) noexcept override {
        if (i >= planeCount()) return {};
        const auto offset = i ? std::size_t(input->slice) * input->stride : 0;
        return {input->address + offset, std::size_t(rows(i)) * input->stride};
    }
    uint32_t stride(std::size_t i) const noexcept override { return i < 2 ? input->stride : 0; }
    uint32_t rows(std::size_t i) const noexcept override {
        return i == 0 ? input->height : (i == 1 ? input->height / 2 : 0);
    }
    std::shared_ptr<Input> input;
};

class HardwareEncoder final : public VideoEncoder {
public:
    HardwareEncoder() : timer_(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK)) {
        if (timer_.get() < 0) throw std::runtime_error("create video encoder timer");
    }
    int readinessDescriptor() const noexcept override { return timer_.get(); }
    VideoEncodeStatus configure(const VideoEncodeSettings &s) override {
        reset();
        const auto *mime = harmosailCodecMime(s.codec);
        const int profile = nativeProfile(s.profile);
        if (!mime || profile < 0 || s.input != RawVideoLayout::nv12 || s.hdr || s.bFrames ||
            s.temporalLayers > 1 || s.bufferBits || s.peakBitrate ||
            !s.width || !s.height || s.width > 8192 || s.height > 8192 ||
            ((s.width | s.height) & 1) || !s.frameRateNumerator ||
            !s.frameRateDenominator || !s.bitrate || s.bitrate > INT32_MAX ||
            (s.rateControl != VideoRateControl::constantBitrate && s.rateControl != VideoRateControl::variableBitrate))
            return VideoEncodeStatus::unsupported;
        auto *caps = OH_AVCodec_GetCapabilityByCategory(mime, true, HARDWARE);
        if (!caps || !OH_AVCapability_IsHardware(caps) ||
            !OH_AVCapability_IsVideoSizeSupported(caps, s.width, s.height)) return VideoEncodeStatus::unsupported;
        const char *name = OH_AVCapability_GetName(caps);
        Format f(OH_AVFormat_Create(), OH_AVFormat_Destroy);
        Codec codec(name ? OH_VideoEncoder_CreateByName(name) : nullptr, OH_VideoEncoder_Destroy);
        if (!codec || !f) return VideoEncodeStatus::exhausted;
        const double fps = double(s.frameRateNumerator) / s.frameRateDenominator;
        const double interval = s.keyFrameInterval ? std::max(1.0, std::round(1000.0*s.keyFrameInterval/fps)) : -1;
        if (interval > INT32_MAX ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_WIDTH, s.width) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_HEIGHT, s.height) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_PIXEL_FORMAT, AV_PIXEL_FORMAT_NV12) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_PROFILE, profile) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_VIDEO_ENCODE_BITRATE_MODE,
                s.rateControl == VideoRateControl::constantBitrate ? BITRATE_MODE_CBR : BITRATE_MODE_VBR) ||
            !OH_AVFormat_SetLongValue(f.get(), OH_MD_KEY_BITRATE, s.bitrate) ||
            !OH_AVFormat_SetDoubleValue(f.get(), OH_MD_KEY_FRAME_RATE, fps) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_I_FRAME_INTERVAL, static_cast<int32_t>(interval)) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_ENABLE_SYNC_MODE, 1))
            return VideoEncodeStatus::invalid;
        if ((s.minimumQp && !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_VIDEO_ENCODER_QP_MIN, *s.minimumQp)) ||
            (s.maximumQp && !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_VIDEO_ENCODER_QP_MAX, *s.maximumQp)) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_RANGE_FLAG, s.color.fullRange))
            return VideoEncodeStatus::invalid;
        // The NDK expects the H.273 identifiers for the stream color fields.
        constexpr int primaries[] = {2, 1, 5, 6, 9, 12};
        constexpr int transfer[] = {2, 1, 13, 16, 18, 8};
        constexpr int matrix[] = {2, 6, 1, 9};
        if (!OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_COLOR_PRIMARIES, primaries[static_cast<unsigned>(s.color.primaries)]) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_TRANSFER_CHARACTERISTICS, transfer[static_cast<unsigned>(s.color.transfer)]) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_MATRIX_COEFFICIENTS, matrix[static_cast<unsigned>(s.color.matrix)]))
            return VideoEncodeStatus::invalid;
        if (OH_VideoEncoder_Configure(codec.get(), f.get()) != AV_ERR_OK) return VideoEncodeStatus::unsupported;
        if (OH_VideoEncoder_Prepare(codec.get()) != AV_ERR_OK || OH_VideoEncoder_Start(codec.get()) != AV_ERR_OK)
            return VideoEncodeStatus::failed;
        Format layout(OH_VideoEncoder_GetInputDescription(codec.get()), OH_AVFormat_Destroy);
        const int stride = readInt(layout.get(), OH_MD_KEY_VIDEO_STRIDE);
        const int slice = readInt(layout.get(), OH_MD_KEY_VIDEO_SLICE_HEIGHT);
        if (stride < int(s.width) || slice < int(s.height) || stride > 32768 || slice > 16384)
            return VideoEncodeStatus::failed;
        stride_ = stride;
        slice_ = slice;
        settings_ = s;
        codec_ = std::move(codec);
        return VideoEncodeStatus::ok;
    }
    VideoEncodeStatus update(const VideoEncodeUpdate &u) override {
        if (!codec_ || u.quality || u.peakBitrate || u.jpegQuality) return VideoEncodeStatus::unsupported;
        Format f(OH_AVFormat_Create(), OH_AVFormat_Destroy);
        if (!f) return VideoEncodeStatus::exhausted;
        if (u.bitrate && (!*u.bitrate || *u.bitrate > INT32_MAX ||
            !OH_AVFormat_SetLongValue(f.get(), OH_MD_KEY_BITRATE, *u.bitrate))) return VideoEncodeStatus::invalid;
        if (u.maximumQp && !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_VIDEO_ENCODER_QP_MAX, *u.maximumQp))
            return VideoEncodeStatus::invalid;
        auto numerator = u.frameRateNumerator.value_or(settings_.frameRateNumerator);
        auto denominator = u.frameRateDenominator.value_or(settings_.frameRateDenominator);
        if ((u.frameRateNumerator || u.frameRateDenominator) && (!numerator || !denominator ||
            !OH_AVFormat_SetDoubleValue(f.get(), OH_MD_KEY_FRAME_RATE, double(numerator) / denominator)))
            return VideoEncodeStatus::invalid;
        if (OH_VideoEncoder_SetParameter(codec_.get(), f.get()) != AV_ERR_OK) return VideoEncodeStatus::unsupported;
        // Draining creates a new native codec on resume. Carry successful
        // live control changes into the next native session.
        if (u.bitrate) settings_.bitrate = *u.bitrate;
        if (u.maximumQp) settings_.maximumQp = *u.maximumQp;
        settings_.frameRateNumerator = numerator;
        settings_.frameRateDenominator = denominator;
        return VideoEncodeStatus::ok;
    }
    std::unique_ptr<WritableVideoFrame> acquireFrame() override {
        if (resume_ && configure(settings_) != VideoEncodeStatus::ok)
            throw std::runtime_error("resume encoder after drain");
        if (!codec_ || draining_ || inflight_.size() >= 32) return {};
        if (!input_) {
            uint32_t index;
            // After Start (including resume) the hardware publishes its input
            // pool asynchronously. With no frame in flight, Virtio needs the
            // first slot before it can submit anything that would wake it.
            const int64_t timeoutUs = inflight_.empty() ? 2000000 : 0;
            auto rc = OH_VideoEncoder_QueryInputBuffer(codec_.get(), &index, timeoutUs);
            if (rc == AV_ERR_TRY_AGAIN_LATER) { wakeLater(); return {}; }
            check(rc, "query encoder input");
            auto *b = OH_VideoEncoder_GetInputBuffer(codec_.get(), index);
            const int64_t length = int64_t(stride_) * (slice_ + settings_.height / 2);
            auto *addr = b ? OH_AVBuffer_GetAddr(b) : nullptr;
            if (!addr || length > OH_AVBuffer_GetCapacity(b)) throw std::runtime_error("encoder input extent");
            input_ = std::make_shared<Input>(Input{codec_, {index,b}, addr, stride_, slice_,
                                                   settings_.height, static_cast<int32_t>(length)});
        }
        if (input_.use_count() != 1) return {};
        return std::make_unique<NativeFrame>(input_);
    }
    void submit(std::unique_ptr<WritableVideoFrame> frame, uint64_t stamp, bool key) override {
        const auto *native = dynamic_cast<const NativeFrame *>(frame.get());
        if (!native || !input_ || native->input != input_ || draining_)
            throw std::invalid_argument("foreign or inactive encoder input");
        if (key) {
            Format f(OH_AVFormat_Create(), OH_AVFormat_Destroy);
            if (!f || !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_REQUEST_I_FRAME, 1))
                throw std::runtime_error("request encoder key frame");
            check(OH_VideoEncoder_SetParameter(codec_.get(), f.get()), "request encoder key frame");
        }
        // Native timestamps identify submissions, even if guest timestamps repeat.
        // Zero is reserved for the empty end-of-stream input.
        if (sequence_ == INT64_MAX) throw std::overflow_error("encoder input sequence exhausted");
        int64_t seq = ++sequence_;
        auto it = inflight_.emplace(seq, stamp).first;
        OH_AVCodecBufferAttr a{seq, input_->used, 0, AVCODEC_BUFFER_FLAGS_NONE};
        try {
            check(OH_AVBuffer_SetBufferAttr(input_->slot.second, &a), "encoder input attributes");
            check(OH_VideoEncoder_PushInputBuffer(codec_.get(), input_->slot.first), "submit encoder picture");
        } catch (...) {
            inflight_.erase(it);
            throw;
        }
        input_.reset();
        wakeLater();
    }
    void drain() override { draining_ = true; wakeLater(); }
    void reset() override {
        itimerspec off{};
        timerfd_settime(timer_.get(), 0, &off, nullptr);
        timerArmed_ = draining_ = eosQueued_ = resume_ = false;
        input_.reset();
        codec_.reset();
        inflight_.clear();
        headers_.clear();
        sentHeaders_ = false;
    }
    std::vector<EncodedVideoFrame> takeFrames() override {
        uint64_t ticks;
        if (read(timer_.get(), &ticks, sizeof(ticks)) == sizeof(ticks)) timerArmed_ = false;
        std::vector<EncodedVideoFrame> result;
        if (resume_ && draining_) {
            draining_ = false;
            return {{EncodedVideoFrameKind::drained}};
        }
        if (!codec_) return result;
        if (draining_ && !eosQueued_) queueEnd();
        for (;;) {
            uint32_t index;
            auto rc = OH_VideoEncoder_QueryOutputBuffer(codec_.get(), &index, 0);
            if (rc == AV_ERR_TRY_AGAIN_LATER) break;
            if (rc == AV_ERR_STREAM_CHANGED) continue;
            check(rc, "query encoder output");
            bool end;
            try { end = collect(OH_VideoEncoder_GetOutputBuffer(codec_.get(), index), result); }
            catch (...) { OH_VideoEncoder_FreeOutputBuffer(codec_.get(), index); throw; }
            check(OH_VideoEncoder_FreeOutputBuffer(codec_.get(), index), "release encoder output");
            if (end) {
                for (auto [seq,stamp] : inflight_) result.push_back({EncodedVideoFrameKind::error, {}, stamp});
                result.push_back({EncodedVideoFrameKind::drained});
                reset();
                resume_ = true;
                break;
            }
        }
        if (!inflight_.empty() || draining_) wakeLater();
        return result;
    }
private:
    // Poll the synchronous codec only while a queue is waiting. Its timer fd
    // participates in the upstream device's ordinary epoll readiness loop.
    void wakeLater() {
        if (timerArmed_) return;
        itimerspec next{};
        next.it_value.tv_nsec = 4 * 1000 * 1000;
        if (timerfd_settime(timer_.get(), 0, &next, nullptr)) throw std::runtime_error("arm encoder timer");
        timerArmed_ = true;
    }
    void queueEnd() {
        uint32_t index;
        OH_AVBuffer *b;
        if (input_) {
            if (input_.use_count() != 1) return;
            index = input_->slot.first;
            b = input_->slot.second;
        } else {
            auto rc = OH_VideoEncoder_QueryInputBuffer(codec_.get(), &index, 0);
            if (rc == AV_ERR_TRY_AGAIN_LATER) return;
            check(rc, "query encoder end slot");
            b = OH_VideoEncoder_GetInputBuffer(codec_.get(), index);
        }
        OH_AVCodecBufferAttr a{0,0,0,AVCODEC_BUFFER_FLAGS_EOS};
        if (!b) throw std::runtime_error("encoder end slot unavailable");
        check(OH_AVBuffer_SetBufferAttr(b, &a), "encoder end attributes");
        check(OH_VideoEncoder_PushInputBuffer(codec_.get(), index), "queue encoder end");
        input_.reset();
        eosQueued_ = true;
    }
    bool collect(OH_AVBuffer *b, std::vector<EncodedVideoFrame> &out) {
        if (!b) throw std::runtime_error("encoder output unavailable");
        OH_AVCodecBufferAttr a{};
        check(OH_AVBuffer_GetBufferAttr(b,&a), "encoder output attributes");
        bool end = a.flags & AVCODEC_BUFFER_FLAGS_EOS;
        // Some hardware encodes an extra picture for the empty EOS slot.
        // A real picture always carries its own nonzero submission number.
        if (a.size == 0 || (end && !a.pts)) return end;
        auto *address = OH_AVBuffer_GetAddr(b);
        if (!address || a.offset < 0 || a.size < 0 || int64_t(a.offset)+a.size > OH_AVBuffer_GetCapacity(b))
            throw std::runtime_error("encoder output extent");
        const auto *p = address + a.offset;
        if (a.flags & AVCODEC_BUFFER_FLAGS_CODEC_DATA) {
            headers_.assign(p,p+a.size);
            sentHeaders_ = false;
            return end;
        }
        auto it = inflight_.find(a.pts);
        if (it == inflight_.end()) throw std::runtime_error("unexpected encoder timestamp");
        bool key = a.flags & AVCODEC_BUFFER_FLAGS_SYNC_FRAME;
        EncodedVideoFrame frame{EncodedVideoFrameKind::frame,
            key ? VideoFrameType::key : VideoFrameType::predicted, it->second};
        if (key && !headers_.empty() && (!sentHeaders_ || settings_.parameterSetsWithEveryKeyFrame)) {
            if (settings_.separateParameterSets)
                out.push_back({EncodedVideoFrameKind::parameterSets, VideoFrameType::key, frame.timestamp, 0, headers_});
            else frame.bytes = headers_;
            sentHeaders_ = true;
        }
        frame.bytes.insert(frame.bytes.end(),p,p+a.size);
        out.push_back(std::move(frame));
        inflight_.erase(it);
        return end;
    }
    uml::gpu::UniqueDescriptor timer_;
    Codec codec_;
    std::shared_ptr<Input> input_;
    VideoEncodeSettings settings_{};
    std::map<int64_t,uint64_t> inflight_;
    std::vector<uint8_t> headers_;
    unsigned stride_{}, slice_{};
    int64_t sequence_{};
    bool timerArmed_{}, draining_{}, eosQueued_{}, sentHeaders_{}, resume_{};
};
} // namespace
std::unique_ptr<VideoEncoder> makeVideoEncoder() { return std::make_unique<HardwareEncoder>(); }
} // namespace uml::platform
