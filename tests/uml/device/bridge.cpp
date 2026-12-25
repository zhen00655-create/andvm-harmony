// SPDX-License-Identifier: GPL-2.0-only
#include <napi/native_api.h>
#include <cstring>

extern "C" int harmosail_uml_check_console(unsigned int, void (*)(const char *, unsigned int));

namespace {
// The probe has a single synchronous caller on this test ability's UI thread.
char bytes[512];
size_t used;

void writeConsole(const char *source, unsigned int length) {
    if (length <= sizeof(bytes) - used) {
        std::memcpy(bytes + used, source, length);
        used += length;
    }
}

napi_value check(napi_env env, napi_callback_info info) {
    size_t count = 1;
    napi_value arg, result;
    uint32_t nonce;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok ||
        count != 1 || napi_get_value_uint32(env, arg, &nonce) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected a console challenge");
        return nullptr;
    }
    used = 0;
    if (harmosail_uml_check_console(nonce, writeConsole) || !used) {
        napi_throw_error(env, nullptr, "No bytes received from UML early console");
        return nullptr;
    }
    napi_create_string_utf8(env, bytes, used, &result);
    return result;
}

napi_value init(napi_env env, napi_value exports) {
    napi_property_descriptor descriptor = {"check", nullptr, check};
    napi_define_properties(env, exports, 1, &descriptor);
    return exports;
}
napi_module module = {1, 0, nullptr, init, "harmosail", nullptr, {nullptr}};
}
extern "C" __attribute__((constructor)) void registerConsoleTest() { napi_module_register(&module); }
