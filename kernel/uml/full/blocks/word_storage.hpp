// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

namespace harmosail {
// Kernarium's ProgramWords grows buffers from 34 machine words by doubling.
// HarmonyOS SDK 26 lacks <memory_resource>. The only allocations requested
// through this interface are arrays of uintptr_t owned by one interpreter.
class WordStorage {
public:
    static constexpr std::size_t header_bytes = 16;
    static std::byte *header(const void *words) noexcept {
        return static_cast<std::byte *>(const_cast<void *>(words)) - header_bytes;
    }

    explicit WordStorage(bool recycle = true) noexcept : recycle_(recycle) {}
    WordStorage(const WordStorage &) = delete;
    WordStorage &operator=(const WordStorage &) = delete;

    ~WordStorage() {
        for (auto &bin : bins_)
            while (bin.head) ::operator delete(header(pop(bin)));
    }

    void *allocate(std::size_t bytes, std::size_t alignment) {
        if (alignment > alignof(std::max_align_t)) std::abort();
        if (auto *bin = bucket(bytes); bin && bin->head) return pop(*bin);
        if (bytes > SIZE_MAX - header_bytes) std::abort();
        return static_cast<std::byte *>(::operator new(bytes + header_bytes)) + header_bytes;
    }

    void deallocate(void *ptr, std::size_t bytes, std::size_t) noexcept {
        if (auto *bin = bucket(bytes); bin && bin->count < 32) {
            std::memcpy(ptr, &bin->head, sizeof(void *));
            bin->head = ptr;
            ++bin->count;
        } else {
            ::operator delete(header(ptr));
        }
    }

private:
    struct Bin { void *head{}; unsigned count{}; };
    static void *pop(Bin &bin) noexcept {
        auto *allocation = bin.head;
        std::memcpy(&bin.head, allocation, sizeof(void *));
        --bin.count;
        return allocation;
    }
    Bin *bucket(std::size_t bytes) noexcept {
        constexpr auto first = 34 * sizeof(std::uintptr_t);
        if (!recycle_ || bytes % first != 0) return nullptr;
        auto ratio = bytes / first;
        if (!std::has_single_bit(ratio)) return nullptr;
        auto slot = static_cast<unsigned>(std::countr_zero(ratio));
        return slot < bins_.size() ? &bins_[slot] : nullptr;
    }
    std::array<Bin, 5> bins_{};
    bool recycle_;
};

inline WordStorage *default_word_storage() noexcept {
    // The default resource can be shared across threads and needs no freelist.
    static WordStorage resource(false);
    return &resource;
}
} // namespace harmosail
