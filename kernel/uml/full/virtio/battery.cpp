// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/battery/virtio_battery_device.hpp"
#include "device/vhost_user/in_process_vhost_user_service.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#ifdef __OHOS__
#include <BasicServicesKit/ohbattery_info.h>
#endif

namespace {
using namespace uml::platform;
class Battery final : public HostBatteryProvider {
public:
    HostBatteryState state() noexcept override {
#ifdef __OHOS__
        int level = OH_BatteryInfo_GetCapacity();
        auto plugged = OH_BatteryInfo_GetPluggedType();
        bool external = plugged == PLUGGED_TYPE_AC || plugged == PLUGGED_TYPE_USB || plugged == PLUGGED_TYPE_WIRELESS;
        if (level < 0 || level > 100) return {0, HostBatteryStatus::unknown, false, external};
        HostBatteryStatus status = HostBatteryStatus::unknown;
        if (level == 100 && external) status = HostBatteryStatus::full;
        else if (plugged == PLUGGED_TYPE_NONE) status = HostBatteryStatus::discharging;
        return {static_cast<std::uint8_t>(level), status, true, external};
#else
        // Only the explicitly selected ARM64 Linux test fixture reaches this path.
        return {73, HostBatteryStatus::discharging, true, false};
#endif
    }
};
std::unique_ptr<uml::gpu::InProcessVhostUserService> battery;
}

// The inherited descriptor is consumed by the kernel's virtio_uml transport.
extern "C" int harmosail_battery_start(char* option, std::size_t length) {
#ifndef __OHOS__
    const char* fixture = std::getenv("HARMOSAIL_TEST_BATTERY");
    if (!fixture || std::strcmp(fixture, "1")) return 0;
#endif
    if (!option || length < 64 || battery) return -EINVAL;
    try {
        battery = std::make_unique<uml::gpu::InProcessVhostUserService>("Virtio battery", "harmosail-battery", [] {
            return std::make_unique<uml::battery::VirtioBatteryDevice>(std::make_unique<Battery>());
        });
        auto name = battery->takeConnectionName();
        std::snprintf(option, length, "virtio_uml.device=%s:65535", name.c_str());
        return 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "HarmoSail battery: %s\n", error.what());
        battery.reset();
        return -EIO;
    }
}
extern "C" void harmosail_battery_stop() { battery.reset(); }
