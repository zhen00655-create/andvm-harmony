// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <atomic>
#include <cstdlib>
#include <type_traits>
namespace harmosail {
// Only the pinned executor's integral load/store subset is needed. Compiler
// atomic builtins operate on the original object and preserve its memory order.
template<class T> class AtomicRef {
    static_assert(std::is_integral_v<T>);
public:
    explicit AtomicRef(T &value) noexcept : value_(&value) {}
    T load(std::memory_order order) const noexcept {
        return __atomic_load_n(value_, builtin(order));
    }
    void store(T value, std::memory_order order) const noexcept {
        __atomic_store_n(value_, value, builtin(order));
    }
private:
    static int builtin(std::memory_order order) noexcept {
        switch(order) {
        case std::memory_order_relaxed: return __ATOMIC_RELAXED;
        case std::memory_order_consume: return __ATOMIC_CONSUME;
        case std::memory_order_acquire: return __ATOMIC_ACQUIRE;
        case std::memory_order_release: return __ATOMIC_RELEASE;
        case std::memory_order_acq_rel: return __ATOMIC_ACQ_REL;
        case std::memory_order_seq_cst: return __ATOMIC_SEQ_CST;
        }
        std::abort();
    }
    T *value_;
};
}
