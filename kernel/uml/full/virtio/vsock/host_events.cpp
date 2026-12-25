// SPDX-License-Identifier: GPL-2.0-or-later
#include "host_events.hpp"
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <system_error>

namespace uml::vsock {
namespace {
int queue() { return epoll_create1(EPOLL_CLOEXEC); }
void check(int status) {
    if (status < 0) throw std::system_error(errno, std::generic_category(), "vsock epoll");
}
void monitor(int queue, int fd, uint32_t flags, uint64_t id, bool enabled) {
    epoll_event ev{};
    ev.events = flags | EPOLLONESHOT;
    ev.data.u64 = id;
    if (!enabled) {
        if (epoll_ctl(queue, EPOLL_CTL_DEL, fd, nullptr) < 0 && errno != ENOENT) check(-1);
    } else if (epoll_ctl(queue, EPOLL_CTL_MOD, fd, &ev) < 0) {
        if (errno != ENOENT) check(-1);
        check(epoll_ctl(queue, EPOLL_CTL_ADD, fd, &ev));
    }
}
void appendReady(int descriptor, HostEvents::Kind kind, std::vector<HostEvents::Event>& out) {
    std::array<epoll_event, 64> entries{};
    for (;;) {
        int n = epoll_wait(descriptor, entries.data(), entries.size(), 0);
        if (n < 0 && errno == EINTR) continue;
        check(n);
        for (int i = 0; i < n; ++i) out.push_back({kind, entries[i].data.u64});
        if (static_cast<size_t>(n) < entries.size()) break;
    }
}
}
HostEvents::HostEvents() : queue_(queue()), reads_(queue()), writes_(queue()),
                           wake_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    for (int fd : {reads_.get(), writes_.get(), wake_.get()}) {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = fd;
        check(epoll_ctl(queue_.get(), EPOLL_CTL_ADD, fd, &ev));
    }
}
void HostEvents::trigger() noexcept {
    uint64_t one = 1;
    while (write(wake_.get(), &one, sizeof(one)) < 0 && errno == EINTR) {}
}
void HostEvents::setReadEnabled(int fd, uint64_t id, bool enable) {
    monitor(reads_.get(), fd, EPOLLIN | EPOLLRDHUP, id, enable);
}
void HostEvents::setWriteEnabled(int fd, uint64_t id, bool enable) {
    monitor(writes_.get(), fd, EPOLLOUT, id, enable);
}
void HostEvents::collect(std::vector<Event>& events) {
    // Consume the batched wake counter. Eventfd coalesces concurrent opens.
    uint64_t count{};
    ssize_t n;
    do { n = read(wake_.get(), &count, sizeof(count)); } while (n < 0 && errno == EINTR);
    if (n > 0) events.push_back({Kind::wake, 0});
    else if (n < 0 && errno != EAGAIN) check(-1);
    appendReady(reads_.get(), Kind::readable, events);
    appendReady(writes_.get(), Kind::writable, events);
}
}
