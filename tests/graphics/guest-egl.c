// SPDX-License-Identifier: GPL-2.0-or-later
// Run inside an ARM64 distribution with Mesa's virtio_gpu DRI driver.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <gbm.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static GLuint shader(GLenum kind, const char *source) {
    GLuint id = glCreateShader(kind);
    glShaderSource(id, 1, &source, NULL);
    glCompileShader(id);
    GLint ok;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetShaderInfoLog(id, sizeof(log), NULL, log);
        fprintf(stderr, "GLSL: %s\n", log);
        exit(1);
    }
    return id;
}

int main(int argc, char **argv) {
    char *end;
    if (argc != 2 || strlen(argv[1]) != 6) return 2;
    unsigned long rgb = strtoul(argv[1], &end, 16);
    if (*end || rgb > 0xffffff) return 2;
    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("renderD128"); return 1; }
    struct gbm_device *device = gbm_create_device(fd);
    if (!device) return 3;
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, device, NULL);
    if (!eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API)) return 4;
    EGLConfig config;
    EGLint count;
    const EGLint match[] = {EGL_SURFACE_TYPE, 0, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    if (!eglChooseConfig(display, match, &config, 1, &count) || count != 1) return 5;
    EGLContext ctx = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    if (!ctx || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) return 6;
    const char *renderer = (const char*)glGetString(GL_RENDERER);
    printf("Guest GL_RENDERER=%s\n", renderer ? renderer : "(null)");
    if (!renderer || !strstr(renderer, "virgl")) return 7;
    GLuint program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, "attribute vec2 p; void main(){gl_Position=vec4(p,0.,1.);}"));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER,
        "precision highp float; uniform vec4 color; void main(){gl_FragColor=color;}"));
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) return 8;
    glUseProgram(program);
    unsigned char expected[4] = {rgb >> 16, rgb >> 8, rgb, 255};
    glUniform4f(glGetUniformLocation(program, "color"), expected[0]/255.f, expected[1]/255.f, expected[2]/255.f, 1.f);
    GLuint texture, target, vertices;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return 9;
    const GLfloat triangle[] = {-1.f, -1.f, 3.f, -1.f, -1.f, 3.f};
    glGenBuffers(1, &vertices);
    glBindBuffer(GL_ARRAY_BUFFER, vertices);
    glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glViewport(0, 0, 8, 8);
    glDisable(GL_DITHER);
    glClearColor(0,0,0,0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    unsigned char pixels[64][4];
    glReadPixels(0, 0, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (glGetError() != GL_NO_ERROR) return 10;
    for (unsigned i = 0; i < 64; ++i)
        if (memcmp(pixels[i], expected, 4)) {
            fprintf(stderr, "pixel %u = %u %u %u %u\n", i, pixels[i][0], pixels[i][1], pixels[i][2], pixels[i][3]);
            return 11;
        }
    printf("Guest GLES shaded 64 pixels RGB #%06lx\n", rgb);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, ctx);
    eglTerminate(display);
    gbm_device_destroy(device);
    close(fd);
    return 0;
}
