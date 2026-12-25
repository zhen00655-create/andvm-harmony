// SPDX-License-Identifier: GPL-2.0-or-later
// Check the phone's decoder against one pinned Kernarium 128x96 NV12 reference.
#include <multimedia/player_framework/native_avcapability.h>
#include <multimedia/player_framework/native_avcodec_videodecoder.h>
#include <multimedia/player_framework/native_avbuffer.h>
#include <multimedia/player_framework/native_avformat.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Format = std::unique_ptr<OH_AVFormat, decltype(&OH_AVFormat_Destroy)>;
using Decoder = std::unique_ptr<OH_AVCodec, decltype(&OH_VideoDecoder_Destroy)>;
using Bytes = std::vector<unsigned char>;
constexpr int width = 128;
constexpr int height = 96;

Bytes readFile(const char *path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error(path);
    return Bytes(std::istreambuf_iterator<char>(file), {});
}
void check(OH_AVErrCode rc, const char *operation) {
    if (rc != AV_ERR_OK) throw std::runtime_error(std::string(operation) + " returned " + std::to_string(rc));
}
int field(OH_AVFormat *format, const char *key) {
    int32_t value;
    if (!format || !OH_AVFormat_GetIntValue(format, key, &value)) throw std::runtime_error(key);
    return value;
}
void submit(OH_AVCodec *codec, const Bytes &data, uint32_t flags) {
    uint32_t index;
    check(OH_VideoDecoder_QueryInputBuffer(codec, &index, 2000000), "input query");
    auto *buffer = OH_VideoDecoder_GetInputBuffer(codec, index);
    if (!buffer || OH_AVBuffer_GetCapacity(buffer) < static_cast<int64_t>(data.size()))
        throw std::runtime_error("input capacity");
    if (!data.empty()) {
        auto *dst = OH_AVBuffer_GetAddr(buffer);
        if (!dst) throw std::runtime_error("input address");
        std::memcpy(dst, data.data(), data.size());
    }
    OH_AVCodecBufferAttr attr{0, static_cast<int32_t>(data.size()), 0, flags};
    check(OH_AVBuffer_SetBufferAttr(buffer, &attr), "input attributes");
    check(OH_VideoDecoder_PushInputBuffer(codec, index), "input submit");
}
void compare(OH_AVCodec *codec, OH_AVBuffer *buffer, const OH_AVCodecBufferAttr &attr, const Bytes &expected) {
    Format format(OH_VideoDecoder_GetOutputDescription(codec), OH_AVFormat_Destroy);
    const int stride = field(format.get(), OH_MD_KEY_VIDEO_STRIDE);
    const int slice = field(format.get(), OH_MD_KEY_VIDEO_SLICE_HEIGHT);
    if (field(format.get(), OH_MD_KEY_VIDEO_PIC_WIDTH) != width ||
        field(format.get(), OH_MD_KEY_VIDEO_PIC_HEIGHT) != height ||
        field(format.get(), OH_MD_KEY_PIXEL_FORMAT) != AV_PIXEL_FORMAT_NV12 ||
        stride < width || slice < height || attr.offset < 0)
        throw std::runtime_error("unexpected output geometry or pixel layout");
    const int64_t last = int64_t(stride) * (int64_t(slice) + height/2 - 1) + width;
    const auto *data = OH_AVBuffer_GetAddr(buffer);
    if (!data || int64_t(attr.offset) + last > OH_AVBuffer_GetCapacity(buffer))
        throw std::runtime_error("invalid output extent");
    data += attr.offset;
    for (int row = 0; row < height + height/2; ++row) {
        const int64_t srcRow = row < height ? row : int64_t(slice) + row - height;
        if (std::memcmp(data + srcRow * stride, expected.data() + row * width, width))
            throw std::runtime_error("NV12 reference mismatch on row " + std::to_string(row));
    }
}
void decode(const char *mime, const Bytes &packet, const Bytes &expected) {
    if (expected.size() != width * height * 3 / 2 || packet.empty() || packet.size() > INT32_MAX)
        throw std::runtime_error("unexpected fixture size");
    auto *caps = OH_AVCodec_GetCapabilityByCategory(mime, false, HARDWARE);
    if (!caps || !OH_AVCapability_IsHardware(caps)) throw std::runtime_error("no hardware decoder");
    const char *name = OH_AVCapability_GetName(caps);
    if (!name) throw std::runtime_error("unnamed decoder");
    std::printf("Hardware decoder %s for %s\n", name, mime);
    Decoder codec(OH_VideoDecoder_CreateByName(name), OH_VideoDecoder_Destroy);
    Format format(OH_AVFormat_Create(), OH_AVFormat_Destroy);
    if (!codec || !format) throw std::runtime_error("create decoder or format");
    if (!OH_AVFormat_SetIntValue(format.get(), OH_MD_KEY_WIDTH, width) ||
        !OH_AVFormat_SetIntValue(format.get(), OH_MD_KEY_HEIGHT, height) ||
        !OH_AVFormat_SetIntValue(format.get(), OH_MD_KEY_PIXEL_FORMAT, AV_PIXEL_FORMAT_NV12) ||
        !OH_AVFormat_SetIntValue(format.get(), OH_MD_KEY_ENABLE_SYNC_MODE, 1))
        throw std::runtime_error("set decoder format");
    check(OH_VideoDecoder_Configure(codec.get(), format.get()), "configure");
    check(OH_VideoDecoder_Prepare(codec.get()), "prepare");
    check(OH_VideoDecoder_Start(codec.get()), "start");
    submit(codec.get(), packet, AVCODEC_BUFFER_FLAGS_SYNC_FRAME);
    submit(codec.get(), {}, AVCODEC_BUFFER_FLAGS_EOS);
    unsigned frames = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (std::chrono::steady_clock::now() < deadline) {
        uint32_t index;
        auto rc = OH_VideoDecoder_QueryOutputBuffer(codec.get(), &index, 500000);
        if (rc == AV_ERR_TRY_AGAIN_LATER || rc == AV_ERR_STREAM_CHANGED) continue;
        check(rc, "output query");
        auto *buffer = OH_VideoDecoder_GetOutputBuffer(codec.get(), index);
        OH_AVCodecBufferAttr attr{};
        if (!buffer) throw std::runtime_error("output buffer");
        check(OH_AVBuffer_GetBufferAttr(buffer, &attr), "output attributes");
        if (attr.size > 0) {
            compare(codec.get(), buffer, attr, expected);
            ++frames;
        }
        check(OH_VideoDecoder_FreeOutputBuffer(codec.get(), index), "release output");
        if (attr.flags & AVCODEC_BUFFER_FLAGS_EOS) {
            if (frames != 1) throw std::runtime_error("unexpected frame count");
            check(OH_VideoDecoder_Stop(codec.get()), "stop");
            std::printf("Decoded 128x96 frame, all %zu NV12 samples match\n", expected.size());
            return;
        }
    }
    throw std::runtime_error("decoder did not reach end of stream");
}
}
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    try {
        decode(argv[1], readFile(argv[2]), readFile(argv[3]));
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "Decode test: %s\n", error.what());
        return 1;
    }
}
