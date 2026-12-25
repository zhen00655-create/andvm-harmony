// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "device/audio/capture_source.hpp"
#include "device/audio/period_clock.hpp"

namespace harmosail::audio {
std::unique_ptr<uml::audio::CaptureSource> makeMicrophone(std::shared_ptr<const uml::audio::Waker>);
}
extern "C" bool harmosail_microphone_enable(bool enabled);
