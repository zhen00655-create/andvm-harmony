// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "unique_descriptor.hpp"
#include <cstdint>
#include <vector>

namespace uml::vsock {
// Each direction is a separate one-shot watch. The service polls a single
// epoll descriptor that becomes readable for either direction or a wake.
class HostEvents final {
public:
    enum class Kind : std::uint8_t { wake, readable, writable };
    struct Event { Kind kind; std::uint64_t id; };
    HostEvents();
    int descriptor() const noexcept { return queue_.get(); }
    void trigger() noexcept;
    void watch(int, std::uint64_t) {}
    void setReadEnabled(int, std::uint64_t, bool);
    void setWriteEnabled(int, std::uint64_t, bool);
    void collect(std::vector<Event>&);
private:
    uml::gpu::UniqueDescriptor queue_, reads_, writes_, wake_;
};
}
