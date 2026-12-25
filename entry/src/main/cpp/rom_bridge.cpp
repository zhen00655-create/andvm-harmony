#include "rom/ota_import.h"

#include <napi/native_api.h>

#include <exception>
#include <string>

namespace {

napi_value undefinedValue(napi_env env) {
    napi_value value = nullptr;
    napi_get_undefined(env, &value);
    return value;
}

napi_value fail(napi_env env, const std::string& message) {
    napi_throw_error(env, nullptr, message.c_str());
    return nullptr;
}

napi_value importRomStart(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    int32_t source = -1, output = -1;
    if (napi_get_cb_info(env, info, &argc, args, nullptr, nullptr) != napi_ok || argc != 2 ||
        napi_get_value_int32(env, args[0], &source) != napi_ok ||
        napi_get_value_int32(env, args[1], &output) != napi_ok || source < 0 || output < 0) {
        return fail(env, "importRomStart 需要源文件描述符与输出文件描述符");
    }
    std::string error;
    if (!andvm::startImport(source, output, error)) {
        return fail(env, error);
    }
    return undefinedValue(env);
}

napi_value importRomStatus(napi_env env, napi_callback_info) {
    andvm::RomImportStatus status = andvm::status();
    napi_value result = nullptr;
    if (napi_create_object(env, &result) != napi_ok) return fail(env, "无法创建状态对象");
    auto setBool = [&](const char* name, bool value) {
        napi_value v = nullptr;
        napi_get_boolean(env, value, &v);
        napi_set_named_property(env, result, name, v);
    };
    auto setString = [&](const char* name, const std::string& value) {
        napi_value v = nullptr;
        napi_create_string_utf8(env, value.c_str(), NAPI_AUTO_LENGTH, &v);
        napi_set_named_property(env, result, name, v);
    };
    setBool("running", status.running);
    setBool("done", status.done);
    setBool("ok", status.ok);
    setBool("cancelled", status.cancelled);
    napi_value percent = nullptr;
    napi_create_int32(env, status.percent, &percent);
    napi_set_named_property(env, result, "percent", percent);
    setString("stage", status.stage);
    setString("message", status.message);
    return result;
}

napi_value importRomCancel(napi_env env, napi_callback_info) {
    andvm::cancelImport();
    return undefinedValue(env);
}

}  // namespace

void registerRomImport(napi_env env, napi_value exports) {
    napi_property_descriptor methods[] = {
        {"importRomStart", nullptr, importRomStart, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"importRomStatus", nullptr, importRomStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"importRomCancel", nullptr, importRomCancel, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(methods) / sizeof(methods[0]), methods);
}
