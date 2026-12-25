// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <new>

#if __has_include(<memory_resource>)
#include <memory_resource>
#endif

namespace harmosail::x86 {
#ifdef __cpp_lib_atomic_ref
using std::atomic_ref;
#else
// The Harmony NDK supports Clang atomic builtins on the shared ABI fields.
template<class T> class atomic_ref {
public:
    explicit atomic_ref(T& value) noexcept : value_(value) {}
    T load(std::memory_order order) const noexcept
    {
        return __atomic_load_n(&value_, static_cast<int>(order));
    }
    void store(T value, std::memory_order order) const noexcept
    {
        __atomic_store_n(&value_, value, static_cast<int>(order));
    }
private:
    T& value_;
};
#endif

#ifdef __cpp_lib_memory_resource
namespace pmr = std::pmr;
#else
// BodyArena requests only the standard aligned new/delete resource.
namespace pmr {
class memory_resource {
public:
    void* allocate(std::size_t size, std::size_t alignment)
    {
        return ::operator new(size, std::align_val_t(alignment));
    }
    void deallocate(void* p, std::size_t, std::size_t alignment) noexcept
    {
        ::operator delete(p, std::align_val_t(alignment));
    }
};
inline memory_resource* new_delete_resource() noexcept
{
    static memory_resource resource;
    return &resource;
}
}
#endif
}
