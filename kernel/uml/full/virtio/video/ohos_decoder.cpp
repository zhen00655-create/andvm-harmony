// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_decoder.hpp"
#include "h264_stream.hpp"
#include "hevc_stream.hpp"
#include <multimedia/player_framework/native_avbuffer.h>
#include <multimedia/player_framework/native_avcapability.h>
#include <multimedia/player_framework/native_avcodec_videodecoder.h>
#include <multimedia/player_framework/native_avformat.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace uml::platform {
const char *harmosailCodecMime(VideoCodec codec) noexcept;
namespace {
using Format = std::unique_ptr<OH_AVFormat, decltype(&OH_AVFormat_Destroy)>;
using Codec = std::unique_ptr<OH_AVCodec, decltype(&OH_VideoDecoder_Destroy)>;
using Bytes = std::span<const uint8_t>;

void require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void check(OH_AVErrCode code, const char *operation) {
    if (code != AV_ERR_OK)
        throw std::runtime_error(std::string(operation) + " returned " + std::to_string(code));
}
int field(OH_AVFormat *format, const char *key, int fallback = -1) {
    int32_t value;
    return format && OH_AVFormat_GetIntValue(format, key, &value) ? value : fallback;
}

class HardwareDecoder final : public VideoDecoder {
public:
    explicit HardwareDecoder(VideoCodec kind) : kind_(kind) {
        const char *mime = harmosailCodecMime(kind);
        require(mime, "unsupported codec");
        caps_ = OH_AVCodec_GetCapabilityByCategory(mime, false, HARDWARE);
        require(caps_ && OH_AVCapability_IsHardware(caps_), "hardware decoder unavailable");
    }
    VideoFormat format() const noexcept override { return format_; }
    unsigned reorderDepth() const noexcept override { return reorder_; }
    void requestOutputLayout(VideoPixelLayout) override {
        // Virtio packs the decoder's native NV12 for packed capture buffers.
    }
    void inspect(Bytes packet) override { (void)parse(packet); }
    void submit(Bytes packet, uint64_t timestamp) override {
        const auto picture = parse(packet);
        if (!picture.first) return;
        require(format_.width && format_.height, "picture before parameter sets");
        if (!codec_) {
            if (!picture.second) return; // A seek resumes at a random access picture.
            start();
            headersPending_ = true;
        }
        if (headersPending_) {
            std::vector<uint8_t> headers;
            for (const auto &[id, unit] : parameterSets_) {
                headers.insert(headers.end(), {0,0,0,1});
                headers.insert(headers.end(), unit.begin(), unit.end());
            }
            if (!headers.empty()) push(headers, 0, AVCODEC_BUFFER_FLAGS_CODEC_DATA);
            headersPending_ = false;
        }
        push(packet, timestamp, picture.second ? AVCODEC_BUFFER_FLAGS_SYNC_FRAME : 0);
        collect(0);
    }
    void discard() override {
        codec_.reset();
        frames_.clear();
    }
    void drain() override {
        if (!codec_) return;
        push({}, 0, AVCODEC_BUFFER_FLAGS_EOS);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        try {
            while (!collect(200000)) {
                require(std::chrono::steady_clock::now() < deadline, "timed out draining video");
            }
        } catch (...) {
            codec_.reset();
            throw;
        }
        codec_.reset();
    }
    std::vector<DecodedVideoFrame> takeFrames() override {
        if (codec_) collect(0);
        return std::exchange(frames_, {});
    }
private:
    // Parameter sets carry guest-controlled identifiers. Keep their raw units
    // for a new codec session after seek, with a fixed per-stream bound.
    void remember(unsigned type, unsigned id, Bytes unit) {
        require(id < 256 && unit.size() <= 65536, "invalid video parameter set");
        auto &stored = parameterSets_[{type,id}];
        if (!std::equal(stored.begin(), stored.end(), unit.begin(), unit.end())) {
            stored.assign(unit.begin(), unit.end());
            headersPending_ = true;
        }
    }
    void geometry(unsigned width, unsigned height, unsigned depth, unsigned reorder) {
        require(depth == 8 && width && height && width <= 8192 && height <= 8192 &&
                OH_AVCapability_IsVideoSizeSupported(caps_, width, height), "unsupported video geometry");
        format_ = {width,height,depth};
        reorder_ = reorder;
    }
    std::pair<bool,bool> parse(Bytes packet) {
        bool picture = false, key = false;
        for (auto nal : bitstream::splitAnnexB(packet)) {
            if (kind_ == VideoCodec::h264) {
                const unsigned type = h264::nalType(nal);
                if (type == h264::nalSps) {
                    if (auto s = h264::parseSps(nal)) {
                        geometry(s->visibleWidth(), s->visibleHeight(), s->bitDepth, s->reorderFrames());
                        remember(type, s->id, nal);
                    }
                } else if (type == h264::nalPps) {
                    if (auto p = h264::parsePps(nal)) remember(type, p->id, nal);
                }
                picture |= h264::isPicture(type);
                key |= type == h264::nalIdr;
            } else {
                const unsigned type = bitstream::hevcNalType(nal);
                if (type == hevc::nalSps) {
                    if (auto s = hevc::parseSps(nal)) {
                        geometry(s->visibleWidth(), s->visibleHeight(), s->bitDepth, s->maxNumReorder);
                        remember(type, s->id, nal);
                    }
                } else if (type == hevc::nalPps) {
                    if (auto p = hevc::parsePps(nal)) remember(type, p->id, nal);
                } else if (type == hevc::nalVps && nal.size() > 2) {
                    remember(type, nal[2] >> 4, nal);
                }
                picture |= type < 32;
                key |= type >= 16 && type <= 23;
            }
        }
        return {picture,key};
    }
    void start() {
        const char *name = OH_AVCapability_GetName(caps_);
        require(name, "unnamed hardware decoder");
        Codec candidate(OH_VideoDecoder_CreateByName(name), OH_VideoDecoder_Destroy);
        Format cfg(OH_AVFormat_Create(), OH_AVFormat_Destroy);
        require(candidate && cfg &&
                OH_AVFormat_SetIntValue(cfg.get(), OH_MD_KEY_WIDTH, format_.width) &&
                OH_AVFormat_SetIntValue(cfg.get(), OH_MD_KEY_HEIGHT, format_.height) &&
                OH_AVFormat_SetIntValue(cfg.get(), OH_MD_KEY_PIXEL_FORMAT, AV_PIXEL_FORMAT_NV12) &&
                OH_AVFormat_SetIntValue(cfg.get(), OH_MD_KEY_ENABLE_SYNC_MODE, 1), "configure video format");
        check(OH_VideoDecoder_Configure(candidate.get(), cfg.get()), "configure decoder");
        check(OH_VideoDecoder_Prepare(candidate.get()), "prepare decoder");
        check(OH_VideoDecoder_Start(candidate.get()), "start decoder");
        codec_ = std::move(candidate);
    }
    void push(Bytes bytes, uint64_t stamp, uint32_t flags) {
        uint32_t index;
        collect(0);
        check(OH_VideoDecoder_QueryInputBuffer(codec_.get(), &index, 2000000), "query decoder input");
        // There is no NDK call to return an unsubmitted input slot. Destroy
        // this session on failure so the next key frame can open a fresh one.
        auto session = std::move(codec_);
        auto *buf = OH_VideoDecoder_GetInputBuffer(session.get(), index);
        require(buf && bytes.size() <= INT32_MAX &&
                OH_AVBuffer_GetCapacity(buf) >= static_cast<int32_t>(bytes.size()), "video packet exceeds input capacity");
        if (!bytes.empty()) {
            auto *dst = OH_AVBuffer_GetAddr(buf);
            require(dst, "decoder input unavailable");
            std::memcpy(dst, bytes.data(), bytes.size());
        }
        OH_AVCodecBufferAttr attr{static_cast<int64_t>(stamp), static_cast<int32_t>(bytes.size()), 0, flags};
        check(OH_AVBuffer_SetBufferAttr(buf, &attr), "set decoder input");
        check(OH_VideoDecoder_PushInputBuffer(session.get(), index), "queue decoder input");
        codec_ = std::move(session);
    }
    bool collect(int64_t timeout) {
        for (;;) {
            uint32_t index;
            auto rc = OH_VideoDecoder_QueryOutputBuffer(codec_.get(), &index, timeout);
            if (rc == AV_ERR_TRY_AGAIN_LATER) return false;
            if (rc == AV_ERR_STREAM_CHANGED) continue;
            check(rc, "query decoder output");
            auto *buf = OH_VideoDecoder_GetOutputBuffer(codec_.get(), index);
            OH_AVCodecBufferAttr attr{};
            try {
                require(buf, "decoder output unavailable");
                check(OH_AVBuffer_GetBufferAttr(buf, &attr), "read decoder output");
                if (attr.size > 0) frames_.push_back(copyFrame(buf, attr));
            } catch (...) {
                OH_VideoDecoder_FreeOutputBuffer(codec_.get(), index);
                throw;
            }
            check(OH_VideoDecoder_FreeOutputBuffer(codec_.get(), index), "release decoder output");
            if (attr.flags & AVCODEC_BUFFER_FLAGS_EOS) return true;
            timeout = 0;
        }
    }
    DecodedVideoFrame copyFrame(OH_AVBuffer *buf, const OH_AVCodecBufferAttr &attr) const {
        Format fmt(OH_VideoDecoder_GetOutputDescription(codec_.get()), OH_AVFormat_Destroy);
        const int width = field(fmt.get(), OH_MD_KEY_VIDEO_PIC_WIDTH);
        const int height = field(fmt.get(), OH_MD_KEY_VIDEO_PIC_HEIGHT);
        const int stride = field(fmt.get(), OH_MD_KEY_VIDEO_STRIDE);
        const int slice = field(fmt.get(), OH_MD_KEY_VIDEO_SLICE_HEIGHT);
        const int left = field(fmt.get(), OH_MD_KEY_VIDEO_CROP_LEFT, 0);
        const int top = field(fmt.get(), OH_MD_KEY_VIDEO_CROP_TOP, 0);
        require(width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
                left >= 0 && top >= 0 && !((left|top|width|height)&1) &&
                int64_t(left)+width <= stride && int64_t(top)+height <= slice &&
                field(fmt.get(), OH_MD_KEY_PIXEL_FORMAT) == AV_PIXEL_FORMAT_NV12 &&
                attr.offset >= 0, "unsupported decoded surface layout");
        const int64_t chroma = int64_t(stride) * (int64_t(slice) + top/2);
        const int64_t end = chroma + int64_t(stride)*(height/2 - 1) + left + width;
        const auto *addr = OH_AVBuffer_GetAddr(buf);
        require(addr && end + attr.offset <= OH_AVBuffer_GetCapacity(buf), "decoded frame exceeds native buffer");
        addr += attr.offset;
        DecodedVideoFrame frame;
        frame.format = {static_cast<uint32_t>(width),static_cast<uint32_t>(height),8};
        frame.timestamp = static_cast<uint64_t>(attr.pts);
        int matrix = field(fmt.get(), OH_MD_KEY_MATRIX_COEFFICIENTS);
        if (matrix == 5 || matrix == 6) frame.color.matrix = VideoColorMatrix::bt601;
        if (matrix == 9 || matrix == 10) frame.color.matrix = VideoColorMatrix::bt2020;
        frame.color.fullRange = field(fmt.get(), OH_MD_KEY_RANGE_FLAG, 0) == 1;
        auto copy = [&](auto &plane, int rows, int64_t offset) {
            plane.resize(size_t(rows) * width);
            for (int row=0; row<rows; ++row)
                std::memcpy(plane.data()+size_t(row)*width, addr+offset+int64_t(row)*stride+left, width);
        };
        copy(frame.luma, height, int64_t(top)*stride);
        copy(frame.chroma, height/2, chroma);
        return frame;
    }
    VideoCodec kind_;
    OH_AVCapability *caps_{};
    Codec codec_{nullptr, OH_VideoDecoder_Destroy};
    VideoFormat format_{};
    unsigned reorder_{};
    bool headersPending_{};
    std::map<std::pair<unsigned,unsigned>,std::vector<uint8_t>> parameterSets_;
    std::vector<DecodedVideoFrame> frames_;
};
} // namespace
std::unique_ptr<VideoDecoder> makeVideoDecoder(VideoCodec codec) { return std::make_unique<HardwareDecoder>(codec); }
} // namespace uml::platform
