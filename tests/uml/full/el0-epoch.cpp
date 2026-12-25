// SPDX-License-Identifier: GPL-2.0-only
#include <cassert>
#include <chrono>
#include <future>
extern "C" {
#include "el0_epoch.h"
}

int main()
{
    using namespace std::chrono_literals;
    harmosail_el0_begin(1);
    std::promise<void> entered;
    auto retired = std::async(std::launch::async, [&] {
        entered.set_value();
        harmosail_el0_synchronize(0);
    });
    entered.get_future().wait();
    assert(retired.wait_for(40ms) == std::future_status::timeout);
    harmosail_el0_end(1);
    assert(retired.wait_for(3s) == std::future_status::ready);
    // Forced teardown may also be reached from outside an EL0 dispatch.
    harmosail_el0_end(1);
    harmosail_el0_synchronize(0);
}
