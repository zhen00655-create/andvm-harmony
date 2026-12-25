// SPDX-License-Identifier: GPL-2.0-or-later
#include "interaction_trace.hpp"
#include <algorithm>
using namespace harmosail::graphics::trace;
extern "C" void harmosail_interaction_enable(int value) {
    std::lock_guard lock(mutex);
    std::fill_n(stamps, 5, 0);
    awaiting_cpu.store(false, std::memory_order_relaxed);
    enabled.store(value != 0, std::memory_order_release);
}
extern "C" void harmosail_interaction_cpu() {
    if (awaiting_cpu.exchange(false, std::memory_order_acq_rel)) mark(2);
}
extern "C" unsigned long long harmosail_interaction_read(unsigned long long values[5]) {
    std::lock_guard lock(mutex);
    std::copy_n(stamps, 5, values);
    return sequence;
}
