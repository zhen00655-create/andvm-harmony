// SPDX-License-Identifier: GPL-2.0-or-later
#include "virgl_host.hpp"
#include <cerrno>
#include <new>
#include <chrono>
#include <thread>

#ifdef HARMOSAIL_VENUS
#include <vulkan/vulkan.h>
#endif

namespace harmosail::graphics {
#ifdef HARMOSAIL_VENUS
static bool hasVulkanDevice() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "HarmoSail";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    VkInstance instance{};
    if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) return false;
    uint32_t count{};
    bool available = vkEnumeratePhysicalDevices(instance, &count, nullptr) == VK_SUCCESS && count;
    vkDestroyInstance(instance, nullptr);
    return available;
}
#endif
bool VirglHost::start() {
    if (active_) return true;
    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display_ == EGL_NO_DISPLAY || !eglInitialize(display_, nullptr, nullptr) ||
        !eglBindAPI(EGL_OPENGL_ES_API)) return false;
    const EGLint attributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
        EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLint count{};
    if (!eglChooseConfig(display_, attributes, &config_, 1, &count) || !count) return false;
    static virgl_renderer_callbacks callbacks = [] {
        virgl_renderer_callbacks cb{};
        cb.version = 3;
        cb.write_fence = fence;
        cb.write_context_fence = contextFence;
        cb.create_gl_context = create;
        cb.destroy_gl_context = destroy;
        cb.make_current = current;
        return cb;
    }();
#ifdef HARMOSAIL_VENUS
    if (hasVulkanDevice()) {
        virgl_renderer_set_host_visible_aperture_size(128ULL << 20);
        int flags = VIRGL_RENDERER_USE_GLES | VIRGL_RENDERER_VENUS | VIRGL_RENDERER_RENDER_SERVER;
        venus_ = virgl_renderer_init(this, flags, &callbacks) == 0;
        if (venus_) { active_ = true; return true; }
    }
#endif
    active_ = virgl_renderer_init(this, VIRGL_RENDERER_USE_GLES, &callbacks) == 0;
    return active_;
}

VirglHost::~VirglHost() {
    if (active_) virgl_renderer_cleanup(this);
#if defined(HARMOSAIL_VENUS) && defined(VIRGL_HAS_DEVICE_MEMORY_OBSERVER)
    virgl_renderer_set_device_memory_observer(nullptr);
#endif
    // EGL_DEFAULT_DISPLAY is shared with ArkUI. Destroy only our contexts and
    // surfaces. Terminating the shared display would invalidate ArkUI's own.
}

void* VirglHost::create(void *cookie, int, virgl_renderer_gl_ctx_param *request) {
    auto &host = *static_cast<VirglHost*>(cookie);
    if (!request || request->major_ver != 3 || (request->shared && !host.shared_)) return nullptr;
    const EGLint attrs[] = {EGL_CONTEXT_MAJOR_VERSION, request->major_ver,
                            EGL_CONTEXT_MINOR_VERSION, request->minor_ver, EGL_NONE};
    const EGLint pixel[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    EGLContext ctx = eglCreateContext(host.display_, host.config_,
                                      request->shared ? host.shared_ : EGL_NO_CONTEXT, attrs);
    if (ctx == EGL_NO_CONTEXT) return nullptr;
    EGLSurface buffer = eglCreatePbufferSurface(host.display_, host.config_, pixel);
    auto *surface = buffer == EGL_NO_SURFACE ? nullptr : new (std::nothrow) Surface{ctx, buffer};
    if (!surface) {
        if (buffer != EGL_NO_SURFACE) eglDestroySurface(host.display_, buffer);
        eglDestroyContext(host.display_, ctx);
    } else if (!request->shared) {
        host.shared_ = ctx;
    }
    return surface;
}

void VirglHost::destroy(void *cookie, void *resource) {
    if (!resource) return;
    auto &host = *static_cast<VirglHost*>(cookie);
    auto *surface = static_cast<Surface*>(resource);
    if (eglGetCurrentContext() == surface->context) current(cookie, 0, nullptr);
    if (host.shared_ == surface->context) host.shared_ = EGL_NO_CONTEXT;
    eglDestroyContext(host.display_, surface->context);
    eglDestroySurface(host.display_, surface->surface);
    delete surface;
}

int VirglHost::current(void *cookie, int, void *resource) {
    auto &host = *static_cast<VirglHost*>(cookie);
    auto *surface = static_cast<Surface*>(resource);
    const auto buffer = surface ? surface->surface : EGL_NO_SURFACE;
    return eglMakeCurrent(host.display_, buffer, buffer,
                          surface ? surface->context : EGL_NO_CONTEXT) ? 0 : -EIO;
}

// The renderer and its poll callbacks run on the single GPU service thread.
void VirglHost::fence(void* cookie, uint32_t id) { static_cast<VirglHost*>(cookie)->retired_ = id; }
void VirglHost::contextFence(void* cookie, uint32_t, uint32_t, uint64_t id) {
    static_cast<VirglHost*>(cookie)->retired_ = id;
}
bool VirglHost::waitFence(uint32_t context, uint32_t ring) {
    using namespace std::chrono;
    if (++nextFence_ == 0) ++nextFence_;
    retired_ = 0;
    const int error = context ? virgl_renderer_context_create_fence(context, 0, ring, nextFence_)
                              : virgl_renderer_create_fence(static_cast<int>(nextFence_), 0);
    if (error) return false;
    const auto end = steady_clock::now() + seconds(2);
    do {
        if (context) virgl_renderer_context_poll(context);
        else virgl_renderer_poll();
        if (retired_ == nextFence_) return true;
        std::this_thread::sleep_for(microseconds(100));
    } while (steady_clock::now() < end);
    return false;
}
}
