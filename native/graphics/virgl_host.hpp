// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <EGL/egl.h>
#include <cstdint>
extern "C" {
#include <virgl/virglrenderer.h>
}

namespace harmosail::graphics {
// Each instance runs on the vhost GPU service thread. Virgl has one renderer
// per process. Capability negotiation follows successful EGL initialization.
class VirglHost {
public:
    VirglHost() = default;
    VirglHost(const VirglHost&) = delete;
    VirglHost& operator=(const VirglHost&) = delete;
    ~VirglHost();
    bool start();
    bool waitFence(uint32_t context, uint32_t ring);
    bool venus() const { return venus_; }
    bool active() const { return active_; }

private:
    struct Surface {
        EGLContext context;
        EGLSurface surface;
    };
    static void* create(void*, int, virgl_renderer_gl_ctx_param*);
    static void destroy(void*, void*);
    static int current(void*, int, void*);
    static void fence(void*, uint32_t);
    static void contextFence(void*, uint32_t, uint32_t, uint64_t);
    uint32_t nextFence_{};
    uint64_t retired_{};
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_{};
    EGLContext shared_ = EGL_NO_CONTEXT;
    bool active_{};
    bool venus_{};
};
}
