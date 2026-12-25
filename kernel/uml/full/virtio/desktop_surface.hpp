// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "cursor_plane.hpp"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <native_window/external_window.h>
#include <cstdint>

namespace harmosail::graphics {
// Owned exclusively by the Virtio GPU thread. Guest textures stay on the GPU;
// EGL owns the output buffer queue and its consumer release fences.
class DesktopSurface {
  public:
    ~DesktopSurface();
    void close();
    bool present(uint64_t surfaceId, GLuint texture, int textureHeight, bool topOrigin, int x, int y, int width,
                 int height, const CursorPlane& cursor);

  private:
    bool open(uint64_t surfaceId, EGLDisplay display, EGLContext share);
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    OHNativeWindow* window_ = nullptr;
    uint64_t id_ = 0;
    GLuint program_ = 0;
    GLuint cursorTexture_ = 0;
    GLuint sampler_ = 0;
    GLint viewportLocation_ = -1, sizeLocation_ = -1, orientationLocation_ = -1, pointerLocation_ = -1;
    uint64_t uploadedCursor_ = 0;
};
} // namespace harmosail::graphics
