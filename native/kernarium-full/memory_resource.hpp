// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <new>
#include <vector>

namespace harmosail::pmr {
// SDK 26's libc++ lacks C++17 PMR. This implements only the resource API used
// by the pinned upstream executor, without adding declarations to namespace std.
class memory_resource {
public:
    virtual ~memory_resource() = default;
    void *allocate(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) {
        return do_allocate(bytes, alignment);
    }
    void deallocate(void *p, std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) {
        do_deallocate(p, bytes, alignment);
    }
protected:
    virtual void *do_allocate(std::size_t, std::size_t) = 0;
    virtual void do_deallocate(void *, std::size_t, std::size_t) = 0;
};
class heap_resource final : public memory_resource {
    void *do_allocate(std::size_t bytes, std::size_t alignment) override {
        void *p = nullptr;
        if (posix_memalign(&p, std::max(alignment, sizeof(void *)), std::max(bytes, std::size_t(1))))
            throw std::bad_alloc();
        return p;
    }
    void do_deallocate(void *p, std::size_t, std::size_t) override { std::free(p); }
};
inline memory_resource *new_delete_resource() { static heap_resource resource; return &resource; }
inline memory_resource *get_default_resource() { return new_delete_resource(); }
class monotonic_buffer_resource final : public memory_resource {
public:
    monotonic_buffer_resource(void *buffer, std::size_t size) noexcept
        : initial_(buffer), initial_size_(size), cursor_(buffer), remaining_(size) {}
    monotonic_buffer_resource(const monotonic_buffer_resource &) = delete;
    monotonic_buffer_resource &operator=(const monotonic_buffer_resource &) = delete;
    ~monotonic_buffer_resource() override { release(); }
    void release() noexcept {
        for (auto &block : blocks_) std::free(block);
        blocks_.clear(); cursor_ = initial_; remaining_ = initial_size_;
    }
private:
    void *do_allocate(std::size_t bytes, std::size_t alignment) override {
        bytes = std::max(bytes, std::size_t(1));
        if (void *p = std::align(alignment, bytes, cursor_, remaining_)) {
            cursor_ = static_cast<std::byte *>(p) + bytes;
            remaining_ -= bytes;
            return p;
        }
        void *p = new_delete_resource()->allocate(bytes, alignment);
        try { blocks_.push_back(p); } catch (...) { std::free(p); throw; }
        return p;
    }
    void do_deallocate(void *, std::size_t, std::size_t) override {}
    void *initial_; std::size_t initial_size_; void *cursor_; std::size_t remaining_;
    std::vector<void *> blocks_;
};
}
