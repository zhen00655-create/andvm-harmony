// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "memory/guest_address_space.hpp"

namespace harmosail::x86 {

// A dispatch reads the current UML task's page table through harmosail_user_page.
// The caller keeps the task active until the interpreter returns to the kernel.
class GuestMemory final : public uml::memory::GuestAddressSpace {
public:
    using Access = uml::memory::MemoryAccess;
    using Resolve = void* (*)(unsigned long, int);
    explicit GuestMemory(Resolve resolve) noexcept : resolve_(resolve) {}

    bool read(std::uint64_t address, std::span<std::byte> bytes) override;
    bool fetch(std::uint64_t address, std::span<std::byte> bytes) override;
    bool write(std::uint64_t address, std::span<const std::byte> bytes) override;
    bool validate_access(std::uint64_t address, std::size_t size, Access access) override;
    std::byte* atomic_pointer(std::uint64_t address, std::size_t size, Access access) override;
    bool is_executable(std::uint64_t address) noexcept override;
    bool has_fault() const noexcept override { return faulted_; }
    uml::memory::MemoryFault last_fault() const noexcept override { return fault_; }

private:
    Resolve resolve_;
    bool faulted_{};
    uml::memory::MemoryFault fault_{};
    std::byte* translate(std::uint64_t address, Access access);
    bool valid_range(std::uint64_t address, std::size_t size, Access access);
    template<class Byte> bool transfer(std::uint64_t address, std::span<Byte> bytes, Access access);
};
}
