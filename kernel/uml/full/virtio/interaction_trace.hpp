// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <mutex>
#include <cstdint>

namespace harmosail::graphics::trace {
// One active click. Frame submissions can be unrelated to the click. Keep
// their timestamps separate from the external screen-content comparison.
inline std::atomic<bool> enabled{}, awaiting_cpu{};
inline std::mutex mutex;
inline unsigned long long stamps[5]{};
inline unsigned long long sequence{};
inline unsigned long long now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline void press() {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    for (auto &timestamp : stamps) timestamp = 0;
    ++sequence;
    stamps[0] = now();
    awaiting_cpu.store(true, std::memory_order_release);
}
inline void mark(unsigned stage) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex);
    if (!stamps[0] || stamps[stage] || (stage == 4 && !stamps[3])) return;
    stamps[stage] = now();
}
}
