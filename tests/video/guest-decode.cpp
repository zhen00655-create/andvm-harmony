// SPDX-License-Identifier: GPL-2.0-or-later
// Use the same V4L2 negotiation, dequeue and reference comparison as Kernarium.
#define main kernarium_full_video_suite
#include "v4l2_decode_probe.cpp"
#undef main

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        decode(argv[1], argv[2], "h264-baseline", V4L2_PIX_FMT_H264, V4L2_PIX_FMT_NV12M);
        decode(argv[1], argv[2], "hevc-main", V4L2_PIX_FMT_HEVC, V4L2_PIX_FMT_NV12M);
        std::puts("ARM64 Linux V4L2 decoded the H.264 and HEVC reference frames");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "V4L2 decode: %s\n", error.what());
        return 1;
    }
}
