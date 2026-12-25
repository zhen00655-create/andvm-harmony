// SPDX-License-Identifier: GPL-2.0-or-later
#include "interaction_trace.hpp"
#include <algorithm>
#include <array>
#include <cassert>

extern "C" void harmosail_interaction_enable(int);
extern "C" void harmosail_interaction_cpu();
extern "C" unsigned long long harmosail_interaction_read(unsigned long long *);

int main() {
    namespace trace = harmosail::graphics::trace;
    std::array<unsigned long long, 5> sample{};
    trace::press();
    assert(harmosail_interaction_read(sample.data()) == 0);
    harmosail_interaction_enable(1);
    trace::press();
    trace::mark(1);
    harmosail_interaction_cpu();
    // A swap of a cursor-only frame cannot satisfy the content measurement.
    trace::mark(4);
    assert(harmosail_interaction_read(sample.data()) == 1);
    assert(sample[0] && sample[1] >= sample[0] && sample[2] >= sample[0]);
    assert(!sample[3] && !sample[4]);
    trace::mark(3);
    trace::mark(4);
    harmosail_interaction_read(sample.data());
    assert(sample[3] && sample[4] >= sample[3]);
    auto completed = sample;
    trace::mark(3);
    trace::mark(4);
    harmosail_interaction_read(sample.data());
    assert(sample == completed);
    trace::press();
    assert(harmosail_interaction_read(sample.data()) == 2 && sample[0] >= completed[0]);
    assert(std::all_of(sample.begin()+1, sample.end(), [](auto time) { return !time; }));
    harmosail_interaction_enable(0);
    trace::press();
    assert(harmosail_interaction_read(sample.data()) == 2);
    assert(std::all_of(sample.begin(), sample.end(), [](auto time) { return !time; }));
}
