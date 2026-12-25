#include "session.hpp"
#include <napi/native_api.h>
#include "starter_disk.hpp"
#include <cstring>
#include <system_error>
#include <stdexcept>

void registerTerminal(napi_env, napi_value);
void registerRomImport(napi_env, napi_value);
napi_value hasUml(napi_env, napi_callback_info);
napi_value bootUml(napi_env, napi_callback_info);

namespace {
harmosail::Session session;
napi_value fail(napi_env env, const char* message) {
    napi_throw_error(env, nullptr, message);
    return nullptr;
}
napi_value oneArg(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value value = nullptr;
    napi_get_cb_info(env, info, &argc, &value, nullptr, nullptr);
    return value;
}
napi_value undefined(napi_env env) {
    napi_value value;
    napi_get_undefined(env, &value);
    return value;
}
napi_value start(napi_env env, napi_callback_info info) {
    auto arg = oneArg(env, info);
    napi_typedarray_type type;
    size_t count, offset;
    void* data;
    napi_value buffer;
    if (!arg || napi_get_typedarray_info(env, arg, &type, &count, &data, &buffer, &offset) != napi_ok ||
        type != napi_uint8_array) return fail(env, "Expected guest image bytes");
    try {
        session.start(static_cast<const uint8_t*>(data), count);
    } catch (const std::exception& error) {
        return fail(env, error.what());
    }
    return undefined(env);
}
napi_value send(napi_env env, napi_callback_info info) {
    auto arg = oneArg(env, info);
    size_t size;
    if (!arg || napi_get_value_string_utf8(env, arg, nullptr, 0, &size) != napi_ok || size > 8192)
        return fail(env, "Expected at most 8192 bytes of terminal input");
    std::string bytes(size + 1, '\0');
    if (napi_get_value_string_utf8(env, arg, bytes.data(), bytes.size(), &size) != napi_ok)
        return fail(env, "Invalid terminal input");
    bytes.resize(size);
    napi_value result;
    napi_get_boolean(env, session.send(bytes), &result);
    return result;
}
napi_value read(napi_env env, napi_callback_info) {
    auto bytes = session.read();
    napi_value result, buffer;
    void* dest;
    if (napi_create_arraybuffer(env, bytes.size(), &dest, &buffer) != napi_ok) return fail(env, "Buffer allocation failed");
    if (!bytes.empty()) std::memcpy(dest, bytes.data(), bytes.size());
    napi_create_typedarray(env, napi_uint8_array, bytes.size(), buffer, 0, &result);
    return result;
}
napi_value running(napi_env env, napi_callback_info) {
    napi_value result;
    napi_get_boolean(env, session.running(), &result);
    return result;
}
napi_value stop(napi_env env, napi_callback_info) {
    session.stop();
    return undefined(env);
}
napi_value decompressStarter(napi_env env, napi_callback_info info) {
    size_t count = 4;
    napi_value args[4];
    int32_t source, destination;
    int64_t offset = 0, length = -1;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok ||
        (count != 2 && count != 4) ||
        napi_get_value_int32(env, args[0], &source) != napi_ok ||
        napi_get_value_int32(env, args[1], &destination) != napi_ok ||
        (count == 4 && (napi_get_value_int64(env, args[2], &offset) != napi_ok ||
                        napi_get_value_int64(env, args[3], &length) != napi_ok || length <= 0)))
        return fail(env, "Expected two descriptors and an optional bounded resource extent");
    try {
        const auto allocated = harmosail::decompressStarter(source, destination, offset, length);
        napi_value result;
        napi_create_int64(env, allocated, &result);
        return result;
    } catch (const std::system_error& error) {
        if (error.code() == std::errc::no_space_on_device) {
            napi_throw_error(env, "ENOSPC", "手机存储空间不足，请释放空间后重新导入");
            return nullptr;
        }
        return fail(env, error.what());
    } catch (const std::exception& error) {
        return fail(env, error.what());
    }
}
napi_value init(napi_env env, napi_value exports) {
    registerTerminal(env, exports);
    registerRomImport(env, exports);
    napi_property_descriptor methods[] = {
        {"decompressStarter", nullptr, decompressStarter},
        {"hasUml", nullptr, hasUml}, {"bootUml", nullptr, bootUml},
        {"start", nullptr, start}, {"send", nullptr, send}, {"read", nullptr, read},
        {"running", nullptr, running}, {"stop", nullptr, stop}
    };
    napi_define_properties(env, exports, sizeof(methods) / sizeof(methods[0]), methods);
    return exports;
}
napi_module module = {1, 0, nullptr, init, "harmosail", nullptr, {nullptr}};
}
extern "C" __attribute__((constructor)) void registerHarmoSail() { napi_module_register(&module); }
