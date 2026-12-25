// SPDX-License-Identifier: GPL-2.0-only
#include "uml_terminal.hpp"
#include "console_screen.hpp"
#include "guest_frame_surface.hpp"
#include <charconv>
#include <napi/native_api.h>
#include <cstring>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <set>
#include <stdexcept>

namespace {
std::string textArg(napi_env env, napi_value value, size_t limit = 4096) {
    size_t len = 0;
    if (napi_get_value_string_utf8(env, value, nullptr, 0, &len) != napi_ok || len > limit)
        throw std::invalid_argument("Invalid console string or length");
    std::string s(len + 1, '\0');
    if (napi_get_value_string_utf8(env, value, s.data(), s.size(), &len) != napi_ok)
        throw std::invalid_argument("Invalid UTF-8");
    s.resize(len);
    return s;
}
napi_value boolean(napi_env env, bool b) {
    napi_value v;
    napi_get_boolean(env, b, &v);
    return v;
}
napi_value available(napi_env env, napi_callback_info) {
#ifdef HARMOSAIL_NATIVE_LINUX
    return boolean(env, true);
#else
    return boolean(env, false);
#endif
}
napi_value androidAvailable(napi_env env, napi_callback_info) {
#ifdef HARMOSAIL_NATIVE_ANDROID
    return boolean(env, true);
#else
    return boolean(env, false);
#endif
}
napi_value start(napi_env env, napi_callback_info info) {
    try {
        napi_value args[6];
        size_t count = 6;
        bool spaceTest = false;
        double memory = 0, root = 0, cpus = 0;
        if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || !count)
            throw std::invalid_argument("Missing application files directory");
        if (count > 1 && (napi_get_value_double(env, args[1], &memory) != napi_ok ||
            !harmosail::uml::supportsRamMiB(memory)))
            throw std::invalid_argument("Unsupported guest RAM size");
        if (count > 2 && (napi_get_value_double(env, args[2], &root) != napi_ok || (root != 0 && root != 1024)))
            throw std::invalid_argument("Unsupported root disk capacity");
        if (count > 4 && napi_get_value_bool(env, args[4], &spaceTest) != napi_ok)
            throw std::invalid_argument("Expected a storage test flag");
        if (count > 5 && (napi_get_value_double(env, args[5], &cpus) != napi_ok ||
            (cpus != 0 && cpus != 1 && cpus != 2)))
            throw std::invalid_argument("Unsupported vCPU count");
        harmosail::uml::start(textArg(env, args[0]), static_cast<unsigned>(memory), static_cast<unsigned>(root),
                           count > 3 ? textArg(env, args[3]) : "", spaceTest, static_cast<unsigned>(cpus));
    }
    catch (const std::exception& e) { napi_throw_error(env, nullptr, e.what()); return nullptr; }
    napi_value v;
    napi_get_undefined(env, &v);
    return v;
}
napi_value send(napi_env env, napi_callback_info info) {
    try {
        napi_value value;
        size_t count = 1;
        if (napi_get_cb_info(env, info, &count, &value, nullptr, nullptr) != napi_ok || !count)
            throw std::invalid_argument("Missing console input");
        return boolean(env, harmosail::uml::send(textArg(env, value)));
    }
    catch (const std::exception& e) { napi_throw_error(env, nullptr, e.what()); return nullptr; }
}
napi_value bytes(napi_env env, const std::string& text) {
    void *data;
    napi_value buf, value;
    if (napi_create_arraybuffer(env, text.size(), &data, &buf) != napi_ok) {
        napi_throw_error(env, nullptr, "Console buffer allocation failed"); return nullptr;
    }
    if (!text.empty()) std::memcpy(data, text.data(), text.size());
    napi_create_typedarray(env, napi_uint8_array, text.size(), buf, 0, &value);
    return value;
}
napi_value read(napi_env env, napi_callback_info) {
    return bytes(env, harmosail::uml::read());
}

napi_value integer(napi_env env, int number) {
    napi_value result;
    if (napi_create_int32(env, number, &result) != napi_ok) throw std::runtime_error("Invalid terminal number");
    return result;
}

napi_value stringValue(napi_env env, const std::string& text) {
    napi_value result;
    if (napi_create_string_utf8(env, text.data(), text.size(), &result) != napi_ok)
        throw std::runtime_error("Invalid terminal text");
    return result;
}

void field(napi_env env, napi_value object, const char* name, napi_value value) {
    if (napi_set_named_property(env, object, name, value) != napi_ok)
        throw std::runtime_error("Cannot set terminal property");
}

napi_value styledRuns(napi_env env, const std::vector<harmosail::TerminalRun>& runs) {
    napi_value result;
    if (napi_create_array_with_length(env, runs.size(), &result) != napi_ok)
        throw std::runtime_error("Cannot allocate terminal runs");
    for (size_t index = 0; index < runs.size(); ++index) {
        const auto& run = runs[index];
        napi_value item;
        if (napi_create_object(env, &item) != napi_ok) throw std::runtime_error("Cannot create terminal run");
        field(env, item, "text", stringValue(env, run.text));
        field(env, item, "foreground", integer(env, run.style.foreground));
        field(env, item, "background", integer(env, run.style.background));
        field(env, item, "bold", boolean(env, run.style.bold));
        if (run.row >= 0) {
            field(env, item, "row", integer(env, run.row));
            field(env, item, "column", integer(env, run.column));
            field(env, item, "width", integer(env, run.width));
        }
        if (napi_set_element(env, result, index, item) != napi_ok)
            throw std::runtime_error("Cannot read terminal styles");
    }
    return result;
}

int numberArg(napi_env env, napi_value value) {
    int32_t result;
    if (napi_get_value_int32(env, value, &result) != napi_ok) throw std::invalid_argument("Invalid terminal argument");
    return result;
}

template<size_t arity>
harmosail::ConsoleScreen& viewport(napi_env env, napi_callback_info info, napi_value (&args)[arity]) {
    size_t count = arity;
    napi_value self;
    void* handle = nullptr;
    if (napi_get_cb_info(env, info, &count, args, &self, nullptr) != napi_ok || count != arity ||
        napi_unwrap(env, self, &handle) != napi_ok || !handle)
        throw std::invalid_argument("Invalid terminal viewport");
    return *static_cast<harmosail::ConsoleScreen*>(handle);
}

napi_value updateViewport(napi_env env, napi_callback_info info) {
    try {
        napi_value args[3], result;
        auto& screen = viewport(env, info, args);
        screen.resize(numberArg(env, args[1]), numberArg(env, args[2]));
        screen.write(textArg(env, args[0], 512 * 1024));
        const auto view = screen.frame();
        if (napi_create_object(env, &result) != napi_ok) throw std::runtime_error("Cannot create terminal frame");
        field(env, result, "history", styledRuns(env, view.history));
        field(env, result, "cells", styledRuns(env, view.cells));
        field(env, result, "rows", integer(env, view.rows));
        field(env, result, "cols", integer(env, view.cols));
        field(env, result, "cursorRow", integer(env, view.cursorRow));
        field(env, result, "cursorColumn", integer(env, view.cursorColumn));
        field(env, result, "cursorVisible", boolean(env, view.cursorVisible));
        field(env, result, "pendingWrap", boolean(env, view.pendingWrap));
        field(env, result, "alternate", boolean(env, view.alternate));
        field(env, result, "mouse", boolean(env, view.mouse));
        field(env, result, "reply", stringValue(env, screen.takeReplies()));
        return result;
    } catch (const std::exception& error) { napi_throw_error(env, nullptr, error.what()); return nullptr; }
}

napi_value viewportKey(napi_env env, napi_callback_info info) {
    try {
        napi_value args[2];
        auto& screen = viewport(env, info, args);
        return stringValue(env, screen.key(textArg(env, args[0], 32), numberArg(env, args[1])));
    } catch (const std::exception& error) { napi_throw_error(env, nullptr, error.what()); return nullptr; }
}

napi_value viewportMouse(napi_env env, napi_callback_info info) {
    try {
        napi_value args[4];
        auto& screen = viewport(env, info, args);
        return bytes(env, screen.mouse(numberArg(env, args[0]), numberArg(env, args[1]),
            numberArg(env, args[2]), numberArg(env, args[3])));
    } catch (const std::exception& error) { napi_throw_error(env, nullptr, error.what()); return nullptr; }
}

napi_value createViewport(napi_env env, napi_callback_info) {
    try {
        auto screen = std::make_unique<harmosail::ConsoleScreen>(30, 44);
        napi_value result;
        napi_property_descriptor methods[] = {
            {"update", nullptr, updateViewport}, {"key", nullptr, viewportKey}, {"mouse", nullptr, viewportMouse}
        };
        if (napi_create_object(env, &result) != napi_ok ||
            napi_define_properties(env, result, sizeof(methods) / sizeof(methods[0]), methods) != napi_ok ||
            napi_wrap(env, result, screen.get(), [](napi_env, void* data, void*) {
                delete static_cast<harmosail::ConsoleScreen*>(data);
            }, nullptr, nullptr) != napi_ok)
            throw std::runtime_error("Cannot create terminal viewport");
        screen.release();
        return result;
    } catch (const std::exception& error) { napi_throw_error(env, nullptr, error.what()); return nullptr; }
}
// Each PTY owns a parser and routes terminal replies back to that PTY.
struct ScreenRenderer {
    harmosail::ConsoleScreen screen;
    napi_ref reply = nullptr;
};
// The returned JS function owns one screen for the lifetime of its ArkUI page.
template<bool styled>
napi_value render(napi_env env, napi_callback_info info) {
    try {
        napi_value arg, result;
        size_t count = 1;
        void* data = nullptr;
        if (napi_get_cb_info(env, info, &count, &arg, nullptr, &data) != napi_ok || !count || !data)
            throw std::invalid_argument("Missing terminal output");
        auto& renderer = *static_cast<ScreenRenderer*>(data);
        auto& screen = renderer.screen;
        screen.write(textArg(env, arg, 512 * 1024));
        const auto replies = screen.takeReplies();
        if (!replies.empty()) {
            if (renderer.reply) {
                napi_value callback, receiver, argument, ignored;
                napi_get_reference_value(env, renderer.reply, &callback);
                napi_get_undefined(env, &receiver);
                napi_create_string_utf8(env, replies.data(), replies.size(), &argument);
                if (napi_call_function(env, receiver, callback, 1, &argument, &ignored) != napi_ok)
                    return nullptr;
            } else harmosail::uml::send(replies);
        }
        if (!styled) {
            const auto text = screen.snapshot();
            if (napi_create_string_utf8(env, text.data(), text.size(), &result) != napi_ok)
                throw std::runtime_error("Cannot read terminal screen");
            return result;
        }
        return styledRuns(env, screen.styledSnapshot());
    }
    catch (const std::exception& e) { napi_throw_error(env, nullptr, e.what()); return nullptr; }
}
template<bool styled>
napi_value createScreen(napi_env env, napi_callback_info info) {
    try {
        auto screen = std::make_unique<ScreenRenderer>();
        napi_value arg;
        size_t count = 1;
        napi_valuetype type;
        if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok)
            throw std::invalid_argument("Invalid terminal reply callback");
        if (count) {
            if (napi_typeof(env, arg, &type) != napi_ok || type != napi_function ||
                napi_create_reference(env, arg, 1, &screen->reply) != napi_ok)
                throw std::invalid_argument("Expected a terminal reply callback");
        }
        napi_value fn;
        if (napi_create_function(env, "render", NAPI_AUTO_LENGTH, render<styled>, screen.get(), &fn) != napi_ok ||
            napi_add_finalizer(env, fn, screen.get(), [](napi_env env, void* data, void*) {
                auto* renderer = static_cast<ScreenRenderer*>(data);
                if (renderer->reply) napi_delete_reference(env, renderer->reply);
                delete renderer;
            }, nullptr, nullptr) != napi_ok) {
            if (screen->reply) napi_delete_reference(env, screen->reply);
            throw std::runtime_error("Cannot create terminal screen");
        }
        screen.release();
        return fn;
    }
    catch (const std::exception& e) { napi_throw_error(env, nullptr, e.what()); return nullptr; }
}
napi_value stop(napi_env env, napi_callback_info) {
    harmosail::uml::stop();
    napi_value v;
    napi_get_undefined(env, &v);
    return v;
}
napi_value running(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::running()); }
napi_value endReason(napi_env env, napi_callback_info) {
    napi_value result;
    napi_create_string_utf8(env, harmosail::uml::endReason(), NAPI_AUTO_LENGTH, &result);
    return result;
}
napi_value requestDesktop(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::requestDesktop()); }
napi_value canDisplay(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::canDisplay()); }
napi_value canMouse(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::canMouse()); }
napi_value gnssPower(napi_env env, napi_callback_info) {
    napi_value value;
    napi_create_int32(env, harmosail::uml::gnssPower(), &value);
    return value;
}
napi_value clearLocation(napi_env env, napi_callback_info) {
    harmosail::uml::clearLocation();
    napi_value value;
    napi_get_undefined(env, &value);
    return value;
}
napi_value reportLocation(napi_env env, napi_callback_info info) {
    napi_value args[5];
    size_t count = 5;
    double latitude, longitude, accuracy;
    int64_t utcMillis;
    bool approximate;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 5 ||
        napi_get_value_double(env, args[0], &latitude) != napi_ok ||
        napi_get_value_double(env, args[1], &longitude) != napi_ok ||
        napi_get_value_double(env, args[2], &accuracy) != napi_ok ||
        napi_get_value_int64(env, args[3], &utcMillis) != napi_ok ||
        napi_get_value_bool(env, args[4], &approximate) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a location fix");
        return nullptr;
    }
    harmosail::uml::reportLocation(latitude, longitude, accuracy, utcMillis, approximate);
    napi_value value;
    napi_get_undefined(env, &value);
    return value;
}
napi_value canMicrophone(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::canMicrophone()); }
napi_value setMicrophone(napi_env env, napi_callback_info info) {
    napi_value arg;
    size_t count = 1;
    bool enabled;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, arg, &enabled) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a microphone switch state");
        return nullptr;
    }
    return boolean(env, harmosail::uml::setMicrophone(enabled));
}
napi_value setCaptureAllowed(napi_env env, napi_callback_info info) {
    napi_value arg;
    size_t count = 1;
    bool enabled;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, arg, &enabled) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a capture switch state");
        return nullptr;
    }
    return boolean(env, harmosail::uml::setCaptureAllowed(enabled));
}
napi_value setSshForward(napi_env env, napi_callback_info info) {
    napi_value arg;
    size_t count = 1;
    bool enabled;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, arg, &enabled) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a SSH switch state");
        return nullptr;
    }
    return boolean(env, harmosail::uml::setSshForward(enabled));
}
napi_value sshAddresses(napi_env env, napi_callback_info) {
    struct ifaddrs *list = nullptr;
    std::set<std::string> addresses;
    if (!getifaddrs(&list)) {
        for (auto *item = list; item; item = item->ifa_next) {
            if (!item->ifa_addr || item->ifa_addr->sa_family != AF_INET ||
                !(item->ifa_flags & IFF_UP) || (item->ifa_flags & IFF_LOOPBACK)) continue;
            char value[INET_ADDRSTRLEN];
            auto *address = reinterpret_cast<struct sockaddr_in *>(item->ifa_addr);
            if (inet_ntop(AF_INET, &address->sin_addr, value, sizeof(value))) addresses.insert(value);
        }
        freeifaddrs(list);
    }
    std::string commands;
    for (const auto& address : addresses) commands += "ssh -p 2222 debian@" + address + "\n";
    napi_value value;
    napi_create_string_utf8(env, commands.c_str(), commands.size(), &value);
    return value;
}
napi_value contextClick(napi_env env, napi_callback_info info) {
    napi_value args[2];
    size_t count = 2;
    uint32_t x, y;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_uint32(env, args[0], &x) != napi_ok || napi_get_value_uint32(env, args[1], &y) != napi_ok)
        return boolean(env, false);
    return boolean(env, harmosail::uml::sendContextClick(x, y));
}
napi_value sendMouse(napi_env env, napi_callback_info info) {
    napi_value args[5];
    int32_t values[5];
    size_t count = 5;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 5)
        return nullptr;
    for (size_t i = 0; i < count; ++i) {
        if (napi_get_value_int32(env, args[i], &values[i]) != napi_ok) {
            napi_throw_type_error(env, nullptr, "Expected relative mouse movement, buttons and wheels");
            return nullptr;
        }
    }
    return boolean(env, harmosail::uml::sendMouse(values[0], values[1], values[2], values[3], values[4]));
}
napi_value sendKey(napi_env env, napi_callback_info info) {
    napi_value args[2];
    size_t count = 2;
    uint32_t usage;
    bool pressed;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_uint32(env, args[0], &usage) != napi_ok ||
        napi_get_value_bool(env, args[1], &pressed) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a HID keyboard usage and a key state");
        return nullptr;
    }
    return boolean(env, harmosail::uml::sendKey(usage, pressed));
}
napi_value sendTouch(napi_env env, napi_callback_info info) {
    napi_value args[4], result;
    uint32_t values[4];
    size_t count = 4;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 4)
        return nullptr;
    for (size_t i = 0; i < count; ++i) {
        if (napi_get_value_uint32(env, args[i], &values[i]) != napi_ok) {
            napi_throw_type_error(env, nullptr, "Expected numeric contact coordinates");
            return nullptr;
        }
    }
    harmosail::uml::sendTouch(values[0], values[1], values[2], values[3]);
    napi_get_undefined(env, &result);
    return result;
}
napi_value frameSurface(napi_env env, napi_callback_info info) {
    napi_value args[2];
    size_t count = 2;
    try {
        bool enable = false;
        if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
            napi_get_value_bool(env, args[1], &enable) != napi_ok)
            throw std::invalid_argument("Expected surface ID and enable flag");
        const auto value = textArg(env, args[0]);
        uint64_t id = 0;
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, id);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !id)
            throw std::invalid_argument("Invalid surface ID");
        if (enable) return boolean(env, harmosail::graphics::startFrameSurface(id));
        harmosail::graphics::stopFrameSurface(id);
        return boolean(env, true);
    } catch (const std::exception& e) { napi_throw_error(env, nullptr, e.what()); return nullptr; }
}

napi_value desktopSurface(napi_env env, napi_callback_info info) {
    napi_value args[2], result;
    size_t count = 2;
    bool attach = false;
    try {
        if (napi_get_cb_info(env,info,&count,args,nullptr,nullptr) != napi_ok || count != 2 ||
            napi_get_value_bool(env,args[1],&attach) != napi_ok) throw std::invalid_argument("Expected surface ID and attach flag");
        const auto text = textArg(env,args[0]);
        uint64_t id = 0;
        const auto parsed = std::from_chars(text.data(),text.data()+text.size(),id);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data()+text.size() || !id)
            throw std::invalid_argument("Invalid surface ID");
        napi_create_double(env,static_cast<double>(harmosail::uml::desktopSurface(id,attach)),&result);
        return result;
    } catch (const std::exception& e) { napi_throw_error(env,nullptr,e.what()); return nullptr; }
}

napi_value displayDimensions(napi_env env, napi_callback_info) {
    napi_value result;
    napi_create_uint32(env, harmosail::uml::displayDimensions(), &result);
    return result;
}
napi_value setDisplayMode(napi_env env, napi_callback_info info) {
    napi_value args[2];
    size_t count = 2;
    uint32_t width, height;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_uint32(env, args[0], &width) != napi_ok || napi_get_value_uint32(env, args[1], &height) != napi_ok)
        return boolean(env, false);
    return boolean(env, harmosail::uml::setDisplayMode(width, height));
}
napi_value readFrame(napi_env env, napi_callback_info info) {
    napi_value args[2], result;
    size_t count = 2, size = 0;
    int64_t revision;
    void* data = nullptr;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_int64(env, args[0], &revision) != napi_ok ||
        napi_get_arraybuffer_info(env, args[1], &data, &size) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a frame revision and a pixel buffer");
        return nullptr;
    }
    napi_create_int64(env, harmosail::uml::readFrame(revision, data, size), &result);
    return result;
}
napi_value sleeping(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::sleepState() != 0); }
napi_value sleepState(napi_env env, napi_callback_info) {
    napi_value value;
    napi_create_int32(env, harmosail::uml::sleepState(), &value);
    return value;
}
napi_value spacePaused(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::sleepState() == 2); }
napi_value sessionVisible(napi_env env, napi_callback_info info) {
    napi_value arg;
    size_t count = 1;
    bool visible;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, arg, &visible) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected session visibility"); return nullptr;
    }
    harmosail::uml::setSessionVisible(visible);
    napi_value result;
    napi_get_undefined(env, &result);
    return result;
}
napi_value memoryPressure(napi_env env, napi_callback_info info) {
    size_t count = 1;
    napi_value arg;
    bool critical;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, arg, &critical) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected critical memory pressure flag");
        return nullptr;
    }
    harmosail::uml::setMemoryPressure(critical);
    napi_value result;
    napi_get_undefined(env, &result);
    return result;
}
napi_value takeRestartNotice(napi_env env, napi_callback_info) {
    return boolean(env, harmosail::uml::takeRestartNotice());
}
napi_value setBackground(napi_env env, napi_callback_info info) {
    napi_value arg;
    size_t count = 1;
    bool hidden = false;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, arg, &hidden) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a background flag"); return nullptr;
    }
    return boolean(env, harmosail::uml::setBackground(hidden));
}
napi_value resumeSpace(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::resumeForSpace()); }
napi_value wake(napi_env env, napi_callback_info) {
    harmosail::uml::wake();
    napi_value result;
    napi_get_undefined(env, &result);
    return result;
}
napi_value maxCpus(napi_env env, napi_callback_info) {
    napi_value value;
    napi_create_uint32(env, harmosail::uml::maxCpus(), &value);
    return value;
}
napi_value maxRam(napi_env env, napi_callback_info) {
    napi_value value;
    napi_create_uint32(env, harmosail::uml::maxRamMiB(), &value);
    return value;
}
napi_value holderArray(napi_env env, const harmosail::graphics::GraphicsHolders& sample) {
    napi_value holders;
    napi_create_array_with_length(env, sample.count, &holders);
    for (uint32_t i = 0; i < sample.count; ++i) {
        const auto& row = sample.rows[i];
        napi_value obj, pid, context, bytes, name;
        napi_create_object(env, &obj);
        napi_create_uint32(env, row.pid, &pid);
        napi_create_uint32(env, row.contextId, &context);
        napi_create_int64(env, row.bytes, &bytes);
        napi_create_string_utf8(env, row.name, NAPI_AUTO_LENGTH, &name);
        napi_set_named_property(env, obj, "pid", pid);
        napi_set_named_property(env, obj, "contextId", context);
        napi_set_named_property(env, obj, "bytes", bytes);
        napi_set_named_property(env, obj, "name", name);
        napi_set_element(env, holders, i, obj);
    }
    return holders;
}
napi_value statistics(napi_env env, napi_callback_info) {
    const auto sample = harmosail::uml::statistics();
    napi_value result;
    napi_create_object(env, &result);
    auto field = [&](const char* key, int64_t number) {
        napi_value value;
        napi_create_int64(env, number, &value);
        napi_set_named_property(env, result, key, value);
    };
    field("monotonicUs", sample.monotonicUs);
    field("cpuUs", sample.cpuUs);
    field("scanoutUpdates", sample.scanoutUpdates);
    const auto& memory = sample.graphicsMemory;
    field("legacyBytes", memory.legacyBytes);
    field("legacyBudget", memory.legacyBudget);
    field("virglBytes", memory.virglBytes);
    field("virglBudget", memory.virglBudget);
    field("blobBytes", memory.blobBytes);
    field("blobBudget", memory.blobBudget);
    field("resourceRefusals", memory.refusals);
    field("virglHeldBytes", sample.virglHolders.totalBytes);
    field("venusHeldBytes", sample.venusHolders.totalBytes);
    napi_set_named_property(env, result, "virglHolders", holderArray(env, sample.virglHolders));
    napi_set_named_property(env, result, "venusHolders", holderArray(env, sample.venusHolders));
    return result;
}
napi_value ramBacking(napi_env env, napi_callback_info) {
    const auto usage = harmosail::uml::ramBacking();
    napi_value result, capacity, allocated;
    napi_create_object(env, &result);
    napi_create_int64(env, usage.capacityBytes, &capacity);
    napi_create_int64(env, usage.allocatedBytes, &allocated);
    napi_set_named_property(env, result, "capacityBytes", capacity);
    napi_set_named_property(env, result, "allocatedBytes", allocated);
    return result;
}
napi_value canGrowRoot(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::canGrowRoot()); }
napi_value canBootStarter(napi_env env, napi_callback_info) { return boolean(env, harmosail::uml::canBootStarter()); }
}
void registerTerminal(napi_env env, napi_value exports) {
    napi_property_descriptor methods[] = {
        {"hasNativeLinux", nullptr, available}, {"hasAndroidLinux", nullptr, androidAvailable}, {"terminalStart", nullptr, start},
        {"terminalSend", nullptr, send}, {"terminalRead", nullptr, read}, {"terminalCreateScreen", nullptr, createScreen<false>},
        {"terminalCreateStyledScreen", nullptr, createScreen<true>},
        {"terminalCreateViewport", nullptr, createViewport},
        {"terminalRunning", nullptr, running}, {"terminalStop", nullptr, stop},
        {"terminalEndReason", nullptr, endReason},
        {"terminalMemoryPressure", nullptr, memoryPressure}, {"terminalSessionVisible", nullptr, sessionVisible}, {"terminalTakeRestartNotice", nullptr, takeRestartNotice},
        {"terminalSleepState", nullptr, sleepState}, {"terminalSetBackground", nullptr, setBackground}, {"terminalSpacePaused", nullptr, spacePaused}, {"terminalResumeForSpace", nullptr, resumeSpace},
        {"terminalSleeping", nullptr, sleeping}, {"terminalWake", nullptr, wake},
        {"terminalSendKey", nullptr, sendKey},
        {"terminalCanMouse", nullptr, canMouse}, {"terminalContextClick", nullptr, contextClick}, {"terminalSendMouse", nullptr, sendMouse},
        {"terminalGnssPower", nullptr, gnssPower}, {"terminalClearLocation", nullptr, clearLocation},
        {"terminalReportLocation", nullptr, reportLocation},
        {"terminalSshAddresses", nullptr, sshAddresses},
        {"terminalSetCaptureAllowed", nullptr, setCaptureAllowed}, {"terminalSetSshForward", nullptr, setSshForward},
        {"terminalCanMicrophone", nullptr, canMicrophone}, {"terminalSetMicrophone", nullptr, setMicrophone},
        {"terminalSendTouch", nullptr, sendTouch},
        {"terminalFrameSurface", nullptr, frameSurface}, {"terminalCanDisplay", nullptr, canDisplay}, {"terminalRequestDesktop", nullptr, requestDesktop}, {"terminalDisplayDimensions", nullptr, displayDimensions}, {"terminalSetDisplayMode", nullptr, setDisplayMode},
        {"terminalDesktopSurface", nullptr, desktopSurface},
        {"terminalReadFrame", nullptr, readFrame},
        {"terminalStatistics", nullptr, statistics}, {"terminalMaxRam", nullptr, maxRam}, {"terminalMaxCpus", nullptr, maxCpus}, {"terminalRamBacking", nullptr, ramBacking},
        {"terminalCanGrowRoot", nullptr, canGrowRoot}, {"terminalCanBootStarter", nullptr, canBootStarter}
    };
    napi_define_properties(env, exports, sizeof(methods)/sizeof(methods[0]), methods);
}
