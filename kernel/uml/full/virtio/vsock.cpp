// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/vsock/in_process_service.hpp"
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <mutex>

namespace {
std::mutex lock;
uml::vsock::InProcessService vsock;
}
extern "C" int harmosail_vsock_start(char* option, size_t size) {
    std::lock_guard guard(lock);
    if (!option || size < 64 || vsock.service) return -EINVAL;
    try {
        auto started = uml::vsock::makeInProcessService();
        auto connection = started.service->takeConnectionName();
        std::snprintf(option, size, "virtio_uml.device=%s:19", connection.c_str());
        vsock = std::move(started);
        return 1;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "HarmoSail vsock: %s\n", e.what());
        return -EIO;
    }
}
// Return a stream to a service in this guest. Only this process has the
// endpoint. No host TCP port or Unix listener is created.
extern "C" int harmosail_vsock_connect(uint32_t port, unsigned timeoutMs) {
    std::shared_ptr<uml::vsock::Endpoint> endpoint;
    {
        std::lock_guard guard(lock);
        endpoint = vsock.endpoint;
    }
    if (!endpoint) return -ENODEV;
    try {
        return endpoint->connect(port, std::chrono::milliseconds(timeoutMs));
    } catch (const std::bad_alloc &) { return -ENOMEM; }
    catch (const std::exception &) { return -EIO; }
}
extern "C" void harmosail_vsock_stop() {
    uml::vsock::InProcessService stopping;
    {
        std::lock_guard guard(lock);
        stopping = std::move(vsock);
    }
}
