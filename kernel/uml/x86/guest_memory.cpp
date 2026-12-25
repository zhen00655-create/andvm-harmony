// SPDX-License-Identifier: GPL-2.0-or-later
#include "guest_memory.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>

namespace harmosail::x86 {
namespace {
constexpr std::size_t page_size = 4096;
static_assert(DARWIN_UML_GUEST_PAGE_SIZE == page_size);
static_assert(sizeof(unsigned long) == sizeof(std::uint64_t));
static_assert(static_cast<int>(GuestMemory::Access::read) == 0 &&
              static_cast<int>(GuestMemory::Access::write) == 1 &&
              static_cast<int>(GuestMemory::Access::execute) == 2);

std::size_t chunk(std::uint64_t address, std::size_t remaining)
{
    return std::min(remaining, page_size - (address % page_size));
}
}

std::byte* GuestMemory::translate(std::uint64_t address, Access access)
{
    auto* ptr = static_cast<std::byte*>(resolve_(address, static_cast<int>(access)));
    if (!ptr) {
        fault_ = {address, access};
        faulted_ = true;
    }
    return ptr;
}

bool GuestMemory::valid_range(std::uint64_t address, std::size_t size, Access access)
{
    if (size && size - 1 > std::numeric_limits<std::uint64_t>::max() - address) {
        fault_ = {address, access};
        faulted_ = true;
        return false;
    }
    return true;
}

bool GuestMemory::validate_access(std::uint64_t address, std::size_t size, Access access)
{
    if (!valid_range(address, size, access))
        return false;
    while (size) {
        if (!translate(address, access))
            return false;
        const auto length = chunk(address, size);
        size -= length;
        address += length;
    }
    return true;
}

template<class Byte>
bool GuestMemory::transfer(std::uint64_t address, std::span<Byte> bytes, Access access)
{
    if (bytes.empty())
        return true;
    if (!valid_range(address, bytes.size(), access))
        return false;
    auto* first = translate(address, access);
    if (!first)
        return false;
    const auto copy = [](std::byte* page, std::span<Byte> buffer) {
        if constexpr (std::is_const_v<Byte>)
            std::memcpy(page, buffer.data(), buffer.size());
        else
            std::memcpy(buffer.data(), page, buffer.size());
    };
    const auto head = chunk(address, bytes.size());
    if (head == bytes.size()) {
        copy(first, bytes);
        return true;
    }
    // Resolve the complete access before changing either end of a split store.
    const auto remaining = bytes.size() - head;
    const auto page_count = 2 + (remaining - 1) / page_size;
    std::array<std::byte*, 2> pair{};
    std::vector<std::byte*> large;
    std::span<std::byte*> pages = pair;
    if (page_count > pair.size()) {
        large.resize(page_count);
        pages = large;
    }
    pages[0] = first;
    for (std::size_t i = 1; i < page_count; ++i) {
        pages[i] = translate(address + head + (i - 1) * page_size, access);
        if (!pages[i])
            return false;
    }
    for (auto* page : pages) {
        const auto part = bytes.first(chunk(address, bytes.size()));
        copy(page, part);
        address += part.size();
        bytes = bytes.subspan(part.size());
    }
    return true;
}

bool GuestMemory::read(std::uint64_t address, std::span<std::byte> bytes)
{
    return transfer(address, bytes, Access::read);
}
bool GuestMemory::fetch(std::uint64_t address, std::span<std::byte> bytes)
{
    return transfer(address, bytes, Access::execute);
}
bool GuestMemory::write(std::uint64_t address, std::span<const std::byte> bytes)
{
    return transfer(address, bytes, Access::write);
}

std::byte* GuestMemory::atomic_pointer(std::uint64_t address, std::size_t size, Access access)
{
    if (!size || size != chunk(address, size))
        return nullptr;
    return translate(address, access);
}
bool GuestMemory::is_executable(std::uint64_t address) noexcept
{
    return resolve_(address, static_cast<int>(Access::execute)) != nullptr;
}
}
