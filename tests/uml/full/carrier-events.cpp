// SPDX-License-Identifier: GPL-2.0-only
#include <cassert>
#include <cerrno>
#include <future>
#include <thread>

extern "C" {
#include "carrier_events.h"
long long os_nsecs() { return 100; }
int um_set_signals(int);
int um_get_signals();
int os_timer_create();
int os_timer_set_interval(int, unsigned long long);
int os_timer_one_shot(int, unsigned long long);
void os_timer_disable(int);
void send_sigio_to_self();
}

int main() {
    assert(os_timer_create() == 0);
    assert(os_timer_set_interval(0, 10) == 0);
    assert(os_timer_set_interval(1, 0) == -EINVAL);
    assert(os_timer_one_shot(2, 1) == -EINVAL);
    assert(um_set_signals(0) == 1);
    std::promise<void> secondaryReady, primaryDone;
    auto done = primaryDone.get_future();
    std::thread secondary([&] {
        assert(um_get_signals() == 1);
        assert(os_timer_create() == 0);
        assert(os_timer_one_shot(1, 5) == 0);
        send_sigio_to_self();
        assert(harmosail_take_device_wake(1) == 0);
        assert(harmosail_take_tick(1, 104) == 0);
        assert(harmosail_take_tick(1, 105) == 1);
        assert(harmosail_take_tick(1, 106) == 0);
        assert(um_set_signals(0) == 1);
        secondaryReady.set_value();
        done.wait();
        assert(um_get_signals() == 0);
        assert(um_set_signals(1) == 0);
        assert(harmosail_take_tick(1, 150) == 1);
        assert(harmosail_take_tick(1, 151) == 0);
    });
    secondaryReady.get_future().wait();
    assert(um_get_signals() == 0);
    assert(harmosail_take_tick(0, 111) == 0);
    assert(harmosail_take_device_wake(0) == 0);
    assert(um_set_signals(1) == 0);
    assert(harmosail_take_device_wake(0) == 1);
    assert(harmosail_take_device_wake(0) == 0);
    assert(harmosail_take_tick(0, 111) == 1);
    assert(harmosail_take_tick(0, 120) == 0);
    assert(harmosail_take_tick(0, 121) == 1);
    os_timer_disable(0);
    assert(harmosail_take_tick(0, 1000) == 0);
    assert(os_timer_one_shot(1, 50) == 0);
    primaryDone.set_value();
    secondary.join();
}
