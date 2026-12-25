// SPDX-License-Identifier: GPL-2.0-only
#include <napi/native_api.h>
#include <cstdint>
#include <memory>
#include <string>
#ifdef HARMOSAIL_HAS_UML
#include "uml_boot.hpp"
#endif

namespace {
struct Request {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    uint32_t nonce = 0;
    std::string text;
    bool failed = false;
};

void execute(napi_env, void *data) {
    auto &req = *static_cast<Request *>(data);
#ifdef HARMOSAIL_HAS_UML
    auto result = harmosail::bootUml(req.nonce);
    req.failed = result.error != 0;
    if (req.failed) {
        req.text = "ARM64 UML 启动失败，错误码 " + std::to_string(result.error) + "\n" + result.log;
        return;
    }
    req.text = result.log + "\n" + result.commandLine + "\nRAM " +
        std::to_string(result.ramBytes) + " B · stack " + std::to_string(result.stackBytes) +
        " B\nCPU 0 online · stack magic OK\n" HARMOSAIL_UML_SHA256;
#else
    req.failed = true;
    req.text = "本次构建未包含 ARM64 UML 内核产物";
#endif
}

void complete(napi_env env, napi_status status, void *data) {
    std::unique_ptr<Request> req(static_cast<Request *>(data));
    napi_value message;
    if (status != napi_ok) req->text = "ARM64 UML 启动任务已取消";
    napi_create_string_utf8(env, req->text.data(), req->text.size(), &message);
    if (req->failed || status != napi_ok) napi_reject_deferred(env, req->deferred, message);
    else napi_resolve_deferred(env, req->deferred, message);
    napi_delete_async_work(env, req->work);
}
}

napi_value hasUml(napi_env env, napi_callback_info) {
    napi_value result;
#ifdef HARMOSAIL_HAS_UML
    napi_get_boolean(env, true, &result);
#else
    napi_get_boolean(env, false, &result);
#endif
    return result;
}

napi_value bootUml(napi_env env, napi_callback_info info) {
    auto req = std::make_unique<Request>();
    size_t argc = 1;
    napi_value arg, name, promise;
    if (napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr) != napi_ok ||
        argc != 1 || napi_get_value_uint32(env, arg, &req->nonce) != napi_ok) {
        napi_throw_type_error(env, nullptr, "Expected uint32 boot challenge");
        return nullptr;
    }
    if (napi_create_string_utf8(env, "ARM64 UML", NAPI_AUTO_LENGTH, &name) != napi_ok ||
        napi_create_promise(env, &req->deferred, &promise) != napi_ok ||
        napi_create_async_work(env, nullptr, name, execute, complete, req.get(), &req->work) != napi_ok ||
        napi_queue_async_work(env, req->work) != napi_ok) {
        if (req->work) napi_delete_async_work(env, req->work);
        napi_throw_error(env, nullptr, "Cannot queue UML boot");
        return nullptr;
    }
    req.release();
    return promise;
}
