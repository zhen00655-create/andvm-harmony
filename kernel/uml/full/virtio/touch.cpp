// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/input/virtio/in_process_service.hpp"
#include "device/input/virtio/touchscreen.hpp"
#include "device/input/virtio/hid_keyboard.hpp"
#include "device/input/virtio/hardware_reports.hpp"
#include <cerrno>
#include <cstdio>
#include <mutex>
#include "interaction_trace.hpp"

namespace {
using namespace uml::input::virtio;
std::mutex inputMutex;
std::unique_ptr<InProcessInputService> input;
std::unique_ptr<InProcessInputService> keyboard;
std::unique_ptr<InProcessInputService> mouse;
std::unique_ptr<InProcessInputService> pointer;
Pointer pointerState;
Mouse mouseState;
unsigned previousButtons{};
Touchscreen contacts;
}

static int startInput(std::unique_ptr<InProcessInputService>& service, DeviceKind kind,
                      char* option, size_t length) {
    std::lock_guard lock(inputMutex);
    if (!option || length < 64 || service) return -EINVAL;
    try {
        service = std::make_unique<InProcessInputService>(kind);
        if (kind == DeviceKind::mouse || kind == DeviceKind::pointer) service->events()->setConnected(true);
        auto name = service->takeConnectionName();
        std::snprintf(option, length, "virtio_uml.device=%s:%u", name.c_str(), protocol::deviceId);
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "HarmoSail input: %s\n", e.what());
        service.reset();
        return -EIO;
    }
}

extern "C" int harmosail_touch_start(char* option, size_t length) {
    return startInput(input, DeviceKind::touchscreen, option, length);
}

extern "C" int harmosail_keyboard_start(char* option, size_t length) {
    return startInput(keyboard, DeviceKind::keyboard, option, length);
}
extern "C" int harmosail_mouse_start(char* option, size_t length) {
    return startInput(mouse, DeviceKind::mouse, option, length);
}
extern "C" int harmosail_pointer_start(char* option, size_t length) {
    return startInput(pointer, DeviceKind::pointer, option, length);
}

extern "C" bool harmosail_context_click(unsigned x, unsigned y) {
    if (x > protocol::pointerAbsoluteMaximum || y > protocol::pointerAbsoluteMaximum) return false;
    std::lock_guard lock(inputMutex);
    if (!pointer) return false;
    for (unsigned buttons : {0u, 2u, 0u}) {
        const auto report = pointerState.update(x, y, buttons, true);
        if (!report.empty()) pointer->send(report.span());
    }
    const auto leave = pointerState.leave();
    if (!leave.empty()) pointer->send(leave.span());
    return true;
}

extern "C" bool harmosail_mouse_event(int dx, int dy, unsigned buttons, int wheel, int horizontal) {
    if (buttons & ~buttonMask) return false;
    std::lock_guard lock(inputMutex);
    if (!mouse) return false;
    auto report = mouseState.update(dx, dy, buttons, wheel, horizontal);
    const bool pressed = (buttons & 1) && !(previousButtons & 1);
    previousButtons = buttons;
    if (pressed) harmosail::graphics::trace::press();
    if (!report.empty()) {
        mouse->send(report.span());
        if (pressed) harmosail::graphics::trace::mark(1);
    }
    return true;
}

extern "C" bool harmosail_keyboard_event(unsigned usage, bool pressed) {
    const auto code = hid::linuxKey(usage);
    if (!protocol::keyboardAdvertisesKey(code)) return false;
    std::lock_guard lock(inputMutex);
    if (!keyboard) return false;
    const protocol::InputEvent events[] = {{protocol::eventKey, code, pressed ? 1 : 0},
                                           {protocol::eventSynchronize, protocol::synchronizeReport, 0}};
    keyboard->send(events);
    return true;
}

extern "C" void harmosail_touch_stop() {
    std::lock_guard lock(inputMutex);
    pointer.reset();
    pointerState.reset();
    mouse.reset();
    mouseState.reset();
    previousButtons = 0;
    keyboard.reset();
    input.reset();
    contacts = {};
}

extern "C" void harmosail_touch_event(unsigned slot, unsigned x, unsigned y, unsigned action) {
    if (slot >= protocol::touchscreenContactCount || x > protocol::touchscreenAbsoluteMaximum ||
        y > protocol::touchscreenAbsoluteMaximum || action > 2) return;
    std::lock_guard lock(inputMutex);
    if (!input) return;
    auto report = action == 2 ? contacts.cancel(slot) : contacts.touch(slot, x, y, action == 1);
    input->send(report.span());
}
