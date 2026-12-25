// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <stdexcept>
#include <sys/eventfd.h>
#include <unistd.h>

namespace uml::video {
inline int makeWake() noexcept {
    return eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
}

inline void signalWake(int fd) noexcept {
    const std::uint64_t tick = 1;
    while (write(fd, &tick, sizeof(tick)) < 0 && errno == EINTR) {}
}

inline void drainWake(int fd) {
    std::uint64_t ticks;
    ssize_t count;
    do {
        count = read(fd, &ticks, sizeof(ticks));
    } while (count < 0 && errno == EINTR);
    if (count < 0 && errno == EAGAIN) return;
    if (count != sizeof(ticks)) throw std::runtime_error("reading Virtio video wake event failed");
}
} // namespace uml::video
