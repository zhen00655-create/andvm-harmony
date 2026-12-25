// SPDX-License-Identifier: GPL-2.0-or-later
#include "desktop_surface.hpp"
extern "C" {
#include <virgl/virglrenderer.h>
}

namespace harmosail::graphics {
namespace {
constexpr char vertex[] = R"(#version 300 es
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
constexpr char fragment[] = R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D desktop;
uniform highp sampler2D pointerImage;
uniform ivec4 viewport;
uniform vec2 outputSize;
uniform int invertedHeight;
uniform ivec3 pointer;
out vec4 color;
void main() {
    vec2 uv = vec2(gl_FragCoord.x / outputSize.x, 1.0 - gl_FragCoord.y / outputSize.y);
    ivec2 p = clamp(ivec2(uv * vec2(viewport.zw)), ivec2(0), viewport.zw - 1);
    ivec2 src = p + viewport.xy;
    if (invertedHeight > 0) src.y = invertedHeight - 1 - src.y;
    vec3 rgb = texelFetch(desktop, src, 0).rgb;
    ivec2 c = p - pointer.xy;
    if (pointer.z != 0 && all(greaterThanEqual(c,ivec2(0))) && all(lessThan(c,ivec2(64)))) {
        vec4 sprite = texelFetch(pointerImage,c,0).bgra;
        rgb = sprite.rgb + rgb * (1.0 - sprite.a);
    }
    color = vec4(rgb, 1.0);
})";

GLuint shader(GLenum type, const char* source) {
    GLuint id = glCreateShader(type);
    glShaderSource(id, 1, &source, nullptr);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (ok)
        return id;
    glDeleteShader(id);
    return 0;
}
} // namespace

DesktopSurface::~DesktopSurface() { close(); }

void DesktopSurface::close() {
    // All presenter objects are share-group objects. The GPU service owns
    // Virgl's context zero even after ArkUI has destroyed the window.
    if (program_ || cursorTexture_ || sampler_) {
        virgl_renderer_force_ctx_0();
        glDeleteProgram(program_);
        glDeleteTextures(1, &cursorTexture_);
        glDeleteSamplers(1, &sampler_);
        program_ = cursorTexture_ = sampler_ = 0;
    }
    if (context_ != EGL_NO_CONTEXT)
        eglDestroyContext(display_, context_);
    if (surface_ != EGL_NO_SURFACE)
        eglDestroySurface(display_, surface_);
    if (window_)
        OH_NativeWindow_DestroyNativeWindow(window_);
    window_ = nullptr;
    context_ = EGL_NO_CONTEXT;
    surface_ = EGL_NO_SURFACE;
    display_ = EGL_NO_DISPLAY;
    id_ = 0;
}

bool DesktopSurface::open(uint64_t id, EGLDisplay display, EGLContext share) {
    close();
    display_ = display;
    if (OH_NativeWindow_CreateNativeWindowFromSurfaceId(id, &window_) != 0)
        return false;
    // A hidden or destroyed consumer must not stall the Virtio GPU worker.
    if (OH_NativeWindow_NativeWindowHandleOpt(window_, SET_TIMEOUT, 50) != 0)
        return false;
    const EGLint attrs[] = {EGL_SURFACE_TYPE,
                            EGL_WINDOW_BIT,
                            EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES3_BIT,
                            EGL_RED_SIZE,
                            8,
                            EGL_GREEN_SIZE,
                            8,
                            EGL_BLUE_SIZE,
                            8,
                            EGL_ALPHA_SIZE,
                            8,
                            EGL_NONE};
    EGLConfig config{};
    EGLint count = 0;
    const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    if (!eglChooseConfig(display, attrs, &config, 1, &count) || !count)
        return false;
    surface_ = eglCreateWindowSurface(display, config, reinterpret_cast<EGLNativeWindowType>(window_), nullptr);
    context_ = eglCreateContext(display, config, share, ctx);
    if (surface_ == EGL_NO_SURFACE || context_ == EGL_NO_CONTEXT ||
        !eglMakeCurrent(display, surface_, surface_, context_))
        return false;
    GLuint vs = shader(GL_VERTEX_SHADER, vertex), fs = shader(GL_FRAGMENT_SHADER, fragment);
    program_ = glCreateProgram();
    if (vs)
        glAttachShader(program_, vs);
    if (fs)
        glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok)
        return false;
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "desktop"), 0);
    glUniform1i(glGetUniformLocation(program_, "pointerImage"), 1);
    glGenSamplers(1, &sampler_);
    glSamplerParameteri(sampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindSampler(0, sampler_);
    glBindSampler(1, sampler_);
    glGenTextures(1, &cursorTexture_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, cursorTexture_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64);
    viewportLocation_ = glGetUniformLocation(program_, "viewport");
    sizeLocation_ = glGetUniformLocation(program_, "outputSize");
    orientationLocation_ = glGetUniformLocation(program_, "invertedHeight");
    pointerLocation_ = glGetUniformLocation(program_, "pointer");
    uploadedCursor_ = 0;
    id_ = id;
    return glGetError() == GL_NO_ERROR;
}

bool DesktopSurface::present(uint64_t id, GLuint texture, int textureHeight, bool topOrigin, int x, int y,
                             int w, int h, const CursorPlane& cursor) {
    if (!id || !texture)
        return false;
    // A guest submit may have left a different producer context current.
    if (eglGetCurrentContext() != EGL_NO_CONTEXT)
        glFinish();
    virgl_renderer_force_ctx_0();
    EGLDisplay display = eglGetCurrentDisplay();
    EGLContext previous = eglGetCurrentContext();
    if (previous == EGL_NO_CONTEXT || display == EGL_NO_DISPLAY)
        return false;
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW), read = eglGetCurrentSurface(EGL_READ);
    bool ok = id == id_ ? eglMakeCurrent(display, surface_, surface_, context_) : open(id, display, previous);
    EGLint width = 0, height = 0;
    if (ok)
        ok = eglQuerySurface(display, surface_, EGL_WIDTH, &width) &&
             eglQuerySurface(display, surface_, EGL_HEIGHT, &height) && width > 0 && height > 0;
    if (ok) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        glActiveTexture(GL_TEXTURE1);
        if (cursor.visible && uploadedCursor_ != cursor.shapeRevision) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, cursor.pixels.data());
            uploadedCursor_ = cursor.shapeRevision;
        }
        glUniform4i(viewportLocation_, x, y, w, h);
        glUniform2f(sizeLocation_, width, height);
        glUniform1i(orientationLocation_, topOrigin ? textureHeight : 0);
        glUniform3i(pointerLocation_, cursor.x, cursor.y, cursor.visible);
        glViewport(0, 0, width, height);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        // The guest may reuse its source texture as soon as this command completes.
        glFinish();
        ok = glGetError() == GL_NO_ERROR && eglSwapBuffers(display, surface_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (!eglMakeCurrent(display, draw, read, previous))
        ok = false;
    if (!ok)
        close();
    return ok;
}
} // namespace harmosail::graphics
