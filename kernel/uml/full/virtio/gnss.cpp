// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/gnss/in_process_service.hpp"
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>

namespace {
std::mutex lock;
uml::gnss::InProcessService receiver;
}

extern "C" int harmosail_gnss_start(char *option, size_t size, void (*wake)()) {
    if (!option || size < 64) return -EINVAL;
    try {
        std::lock_guard guard(lock);
        if (receiver.service) return -EBUSY;
        auto started = uml::gnss::makeInProcessService();
        std::weak_ptr<uml::gnss::Endpoint> endpoint = started.endpoint;
        started.endpoint->setPowerObserver([endpoint](bool powered) {
            if (!powered) {
                if (auto receiver = endpoint.lock()) receiver->clear();
            }
        });
        started.endpoint->setWakeHook(wake);
        auto name = started.service->takeConnectionName();
        std::snprintf(option, size, "virtio_uml.device=%s:65534", name.c_str());
        receiver = std::move(started);
        return 1;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "HarmoSail GNSS: %s\n", error.what());
        return -EIO;
    }
}

// -1 means the guest has no receiver. A powered receiver has an open reader.
extern "C" int harmosail_gnss_power() {
    std::lock_guard guard(lock);
    return receiver.endpoint ? int(receiver.endpoint->powered()) : -1;
}
extern "C" void harmosail_gnss_clear() {
    std::lock_guard guard(lock);
    if (receiver.endpoint) receiver.endpoint->clear();
}
extern "C" void harmosail_gnss_report(double latitude, double longitude, double accuracy,
                                    int64_t utcMillis, bool approximate) {
    if (!std::isfinite(latitude) || std::abs(latitude) > 90 ||
        !std::isfinite(longitude) || std::abs(longitude) > 180 ||
        utcMillis <= 0 || utcMillis > INT64_MAX / 1000000) return;
    uml::gnss::Fix fix{};
    fix.utcNs = utcMillis * 1000000;
    fix.latitude = latitude;
    fix.longitude = longitude;
    fix.approximate = approximate;
    if (std::isfinite(accuracy) && accuracy >= 0) fix.horizontalAccuracy = accuracy;
    std::lock_guard guard(lock);
    if (receiver.endpoint && receiver.endpoint->powered()) receiver.endpoint->report(fix);
}
extern "C" void harmosail_gnss_stop() {
    uml::gnss::InProcessService stopping;
    {
        std::lock_guard guard(lock);
        stopping = std::move(receiver);
    }
}
