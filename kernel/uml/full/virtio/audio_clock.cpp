// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/audio/period_clock.hpp"
#include "platform/descriptor.hpp"
#include <algorithm>
#include <cstdint>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <system_error>
#include <unistd.h>

namespace uml::audio {
namespace {
class AudioClock final : public PeriodClock {
    platform::UniqueDescriptor timer_{timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK)};
    platform::UniqueDescriptor wake_{eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)};
    platform::UniqueDescriptor poll_{epoll_create1(EPOLL_CLOEXEC)};

  public:
    AudioClock() {
        for (int fd : {timer_.get(), wake_.get()}) {
            epoll_event ready{};
            ready.events = EPOLLIN;
            ready.data.fd = fd;
            if (epoll_ctl(poll_.get(), EPOLL_CTL_ADD, fd, &ready))
                throw std::system_error(errno, std::generic_category(), "audio event registration");
        }
    }
    ClockTime now() const noexcept override { return std::chrono::steady_clock::now(); }
    int descriptor() const noexcept override { return poll_.get(); }
    void wakeAt(ClockTime deadline) noexcept override {
        auto ns = std::max<int64_t>(
            1, std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now()).count());
        itimerspec spec{};
        spec.it_value = {ns / 1000000000, ns % 1000000000};
        timerfd_settime(timer_.get(), 0, &spec, nullptr);
    }
    void cancel() noexcept override {
        itimerspec spec{};
        timerfd_settime(timer_.get(), 0, &spec, nullptr);
    }
    void notify() const noexcept override {
        const uint64_t tick = 1;
        while (write(wake_.get(), &tick, sizeof(tick)) < 0 && errno == EINTR) {
        }
    }
    void drain() noexcept override {
        epoll_event ready[2];
        int count;
        do {
            count = epoll_wait(poll_.get(), ready, 2, 0);
        } while (count < 0 && errno == EINTR);
        for (int i = 0; i < count; ++i) {
            uint64_t ticks;
            while (read(ready[i].data.fd, &ticks, sizeof(ticks)) < 0 && errno == EINTR) {
            }
        }
    }
};
} // namespace
std::shared_ptr<PeriodClock> makePeriodClock() { return std::make_shared<AudioClock>(); }
} // namespace uml::audio
