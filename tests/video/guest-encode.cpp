// SPDX-License-Identifier: GPL-2.0-or-later
// Drive both guest V4L2 devices and compare decoded pictures with the input.
#define main kernarium_full_encoder_suite
#include "v4l2_encode_probe.cpp"
#undef main

int main() {
    try {
        Run run;
        require(findNode("stateful-encoder", run.encoder) == 0, "missing stateful encoder");
        require(findNode("stateful-decoder", run.decoder) == 0, "missing stateful decoder");
        for (auto coded : {V4L2_PIX_FMT_H264, V4L2_PIX_FMT_HEVC}) {
            Plan plan;
            plan.coded = coded;
            plan.raw = V4L2_PIX_FMT_NV12M;
            plan.width = 640;
            plan.height = 480;
            plan.frames = 4;
            plan.profileId = coded == V4L2_PIX_FMT_H264 ? V4L2_CID_MPEG_VIDEO_H264_PROFILE : V4L2_CID_MPEG_VIDEO_HEVC_PROFILE;
            plan.profileValue = coded == V4L2_PIX_FMT_H264 ? int(V4L2_MPEG_VIDEO_H264_PROFILE_MAIN) : int(V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN);
            runPlan(run, plan);
        }
        std::puts("ARM64 Linux V4L2 encoded and decoded AVC and HEVC");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "V4L2 encode: %s\n", error.what());
        return 1;
    }
}
