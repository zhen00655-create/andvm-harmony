// SPDX-License-Identifier: GPL-2.0-only
// GPU geometry and cached text textures. Cairo is used only for changed text,
// never to rasterize or upload a complete desktop frame.
#define _GNU_SOURCE
#include "renderer.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <wayland-egl.h>
#include <cairo.h>
#include <pango/pangocairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/stat.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct gpu_surface { struct wl_egl_window *window; EGLSurface egl; int width, height; };
static EGLDisplay egl_display;
static EGLConfig egl_config;
static EGLContext egl_context;
static GLuint shape_program, text_program, wallpaper_program, buffer;
static int width, height, render_scale;
static unsigned long stamp;
static void trace(const char *stage) {
    if(getenv("HARMOSAIL_DESKTOP_DIAGNOSTICS"))fprintf(stderr,"Desktop render: %s\n",stage);
}
struct text_cache { char *value; int size, max_width, bold, scale, width, height; GLuint texture; unsigned long used; };
static struct text_cache cache[128];
static const char *vertex_source=
    "attribute vec2 position; attribute vec2 texcoord; uniform vec2 viewport; varying vec2 uv;"
    "void main(){gl_Position=vec4(position.x/viewport.x*2.0-1.0,1.0-position.y/viewport.y*2.0,0.0,1.0);uv=texcoord;}";
static GLuint program(const char *fragment) {
    GLuint shaders[2]={glCreateShader(GL_VERTEX_SHADER),glCreateShader(GL_FRAGMENT_SHADER)};
    const char *sources[2]={vertex_source,fragment};
    for(int i=0;i<2;i++) {
        glShaderSource(shaders[i],1,&sources[i],NULL); glCompileShader(shaders[i]);
        GLint ok; glGetShaderiv(shaders[i],GL_COMPILE_STATUS,&ok);
        if(!ok){char message[1024];glGetShaderInfoLog(shaders[i],sizeof(message),NULL,message);fprintf(stderr,"Desktop shader: %s\n",message);exit(2);}
    }
    GLuint result=glCreateProgram(); glAttachShader(result,shaders[0]);glAttachShader(result,shaders[1]);
    glBindAttribLocation(result,0,"position");glBindAttribLocation(result,1,"texcoord");glLinkProgram(result);
    GLint ok;glGetProgramiv(result,GL_LINK_STATUS,&ok);if(!ok)exit(2);
    for(int i=0;i<2;i++)glDeleteShader(shaders[i]);
    return result;
}
int gpu_init(struct wl_display *display) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC platform=(void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    egl_display=platform?platform(EGL_PLATFORM_WAYLAND_EXT,display,NULL):eglGetDisplay((EGLNativeDisplayType)display);
    if(egl_display==EGL_NO_DISPLAY||!eglInitialize(egl_display,NULL,NULL))return 0;
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint attributes[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,0,EGL_NONE};
    EGLint count=0;if(!eglChooseConfig(egl_display,attributes,&egl_config,1,&count)||!count)return 0;
    const EGLint context[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    egl_context=eglCreateContext(egl_display,egl_config,EGL_NO_CONTEXT,context);
    return egl_context!=EGL_NO_CONTEXT;
}
struct gpu_surface *gpu_create(struct wl_surface *surface,int w,int h) {
    struct gpu_surface *result=calloc(1,sizeof(*result));if(!result)return NULL;
    result->window=wl_egl_window_create(surface,w,h);if(!result->window){free(result);return NULL;}
    result->egl=eglCreateWindowSurface(egl_display,egl_config,(EGLNativeWindowType)result->window,NULL);
    if(result->egl==EGL_NO_SURFACE){wl_egl_window_destroy(result->window);free(result);return NULL;}
    result->width=w;result->height=h;return result;
}
void gpu_destroy(struct gpu_surface *surface) {
    if(!surface)return;
    eglMakeCurrent(egl_display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroySurface(egl_display,surface->egl);
    wl_egl_window_destroy(surface->window);free(surface);
}
void gpu_resize(struct gpu_surface *surface,int w,int h) {
    if(surface->width==w&&surface->height==h)return;
    wl_egl_window_resize(surface->window,w,h,0,0);surface->width=w;surface->height=h;
}
int gpu_begin(struct gpu_surface *surface,uint32_t background,int scale) {
    if(!eglMakeCurrent(egl_display,surface->egl,surface->egl,egl_context))return 0;
    render_scale=scale;width=surface->width/scale;height=surface->height/scale;
    if(!shape_program) {
        fprintf(stderr,"HarmoSail desktop GL_RENDERER=%s; GL_VERSION=%s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
        const char *runtime=getenv("XDG_RUNTIME_DIR");
        if(runtime){char path[4096];snprintf(path,sizeof(path),"%s/harmosail-desktop-renderer",runtime);FILE *f=fopen(path,"w");
            if(f){fprintf(f,"%s\n%s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));fclose(f);}}
        shape_program=program("precision highp float; varying vec2 uv; uniform vec2 extent; uniform float radius; uniform vec4 color;"
            "void main(){vec2 q=abs((uv-0.5)*extent)-extent*0.5+radius;float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-radius;"
            "float a=1.0-smoothstep(-0.75,0.75,d);gl_FragColor=color*a;}");
        text_program=program("precision highp float; varying vec2 uv; uniform sampler2D glyph; uniform vec4 color;"
            "void main(){gl_FragColor=color*texture2D(glyph,uv).a;}");
        glGenBuffers(1,&buffer);eglSwapInterval(egl_display,1);
        trace("base shaders ready");
    }
    glViewport(0,0,surface->width,surface->height);glEnable(GL_BLEND);glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(((background>>16)&255)/255.,((background>>8)&255)/255.,(background&255)/255.,1);glClear(GL_COLOR_BUFFER_BIT);
    return 1;
}
static void uniforms(GLuint p,uint32_t color) {
    glUseProgram(p);glUniform2f(glGetUniformLocation(p,"viewport"),width,height);
    glUniform4f(glGetUniformLocation(p,"color"),((color>>16)&255)/255.,((color>>8)&255)/255.,(color&255)/255.,1);
}
static void quad(const GLfloat *vertices) {
    glBindBuffer(GL_ARRAY_BUFFER,buffer);glBufferData(GL_ARRAY_BUFFER,16*sizeof(GLfloat),vertices,GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,4*sizeof(GLfloat),0);
    glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,4*sizeof(GLfloat),(void *)(2*sizeof(GLfloat)));
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
}
void gpu_wallpaper(void) {
    if(!wallpaper_program)wallpaper_program=program(
        "precision highp float;varying vec2 uv;uniform vec2 viewport;"
        "void main(){vec2 p=uv;vec2 q=(p-vec2(.73,.22))*vec2(viewport.x/viewport.y,1.0);"
        "vec3 c=mix(vec3(.13,.29,.45),vec3(.68,.81,.83),p.y);"
        "c=mix(c,vec3(.92,.84,.67),.32*exp(-dot(q,q)*6.0));"
        "float sun=1.0-smoothstep(.058,.060,length(q));c=mix(c,vec3(.97,.91,.76),sun*.82);"
        "float far=.56+.075*sin(p.x*5.2)+.033*sin(p.x*12.0+1.0);"
        "c=mix(c,vec3(.31,.48,.56),smoothstep(far-.002,far+.002,p.y));"
        "float near=.72+.12*sin(p.x*4.3+2.8);"
        "c=mix(c,mix(vec3(.16,.34,.43),vec3(.22,.41,.48),p.x),smoothstep(near-.002,near+.002,p.y));"
        "float front=.92+.09*sin(p.x*4.0-1.0);"
        "c=mix(c,vec3(.10,.25,.33),smoothstep(front-.002,front+.002,p.y));gl_FragColor=vec4(c,1.0);}");
    const GLfloat vertices[]={0,0,0,0,width,0,1,0,0,height,0,1,width,height,1,1};
    glUseProgram(wallpaper_program);glUniform2f(glGetUniformLocation(wallpaper_program,"viewport"),width,height);quad(vertices);
}
void gpu_rect(float x,float y,float w,float h,float radius,uint32_t color) {
    if(w<=0||h<=0)return;
    float pad=1.f/render_scale, u=pad/w, v=pad/h;
    const GLfloat vertices[]={x-pad,y-pad,-u,-v,x+w+pad,y-pad,1+u,-v,x-pad,y+h+pad,-u,1+v,x+w+pad,y+h+pad,1+u,1+v};
    uniforms(shape_program,color);glUniform2f(glGetUniformLocation(shape_program,"extent"),w,h);
    glUniform1f(glGetUniformLocation(shape_program,"radius"),radius);quad(vertices);
}
void gpu_line(float x1,float y1,float x2,float y2,float thickness,uint32_t color) {
    float dx=x2-x1,dy=y2-y1,length=hypotf(dx,dy);if(length<.01f)return;
    float pad=1.f/render_scale, u=pad/length, v=pad/thickness;
    float nx=-dy/length*(thickness/2+pad),ny=dx/length*(thickness/2+pad);
    x1-=dx/length*pad;y1-=dy/length*pad;x2+=dx/length*pad;y2+=dy/length*pad;
    const GLfloat vertices[]={x1+nx,y1+ny,-u,-v,x2+nx,y2+ny,1+u,-v,x1-nx,y1-ny,-u,1+v,x2-nx,y2-ny,1+u,1+v};
    uniforms(shape_program,color);glUniform2f(glGetUniformLocation(shape_program,"extent"),length,thickness);
    glUniform1f(glGetUniformLocation(shape_program,"radius"),0);quad(vertices);
}
void gpu_text(const char *value,float x,float y,int size,int max_width,uint32_t color,int bold) {
    if(!*value||max_width<1)return;
    struct text_cache *entry=NULL,*oldest=&cache[0];
    for(unsigned i=0;i<128;i++) {
        struct text_cache *c=&cache[i];if(c->used<oldest->used)oldest=c;
        if(c->value&&c->size==size&&c->max_width==max_width&&c->bold==bold&&c->scale==render_scale&&!strcmp(c->value,value)){entry=c;break;}
    }
    if(!entry) {
        entry=oldest;if(entry->texture)glDeleteTextures(1,&entry->texture);free(entry->value);memset(entry,0,sizeof(*entry));
        cairo_surface_t *measure=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,1,1);cairo_t *cr=cairo_create(measure);
        PangoLayout *layout=pango_cairo_create_layout(cr);PangoFontDescription *font=pango_font_description_new();
        pango_font_description_set_family(font,"sans");pango_font_description_set_absolute_size(font,size*render_scale*PANGO_SCALE);
        pango_font_description_set_weight(font,bold?PANGO_WEIGHT_BOLD:PANGO_WEIGHT_NORMAL);
        pango_layout_set_font_description(layout,font);pango_layout_set_text(layout,value,-1);
        pango_layout_set_width(layout,max_width*render_scale*PANGO_SCALE);pango_layout_set_ellipsize(layout,PANGO_ELLIPSIZE_END);
        pango_layout_get_pixel_size(layout,&entry->width,&entry->height);
        entry->width=entry->width>0?entry->width:1;entry->height=entry->height>0?entry->height:1;
        cairo_destroy(cr);cairo_surface_destroy(measure);
        cairo_surface_t *raster=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,entry->width,entry->height);cr=cairo_create(raster);
        cairo_set_source_rgba(cr,1,1,1,1);pango_cairo_show_layout(cr,layout);cairo_surface_flush(raster);
        unsigned char *pixels=cairo_image_surface_get_data(raster),*alpha=malloc((size_t)entry->width*entry->height);
        if(!alpha)exit(2);
        int stride=cairo_image_surface_get_stride(raster);
        for(int row=0;row<entry->height;row++)for(int col=0;col<entry->width;col++)alpha[row*entry->width+col]=pixels[row*stride+col*4+3];
        glGenTextures(1,&entry->texture);glBindTexture(GL_TEXTURE_2D,entry->texture);glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D,0,GL_ALPHA,entry->width,entry->height,0,GL_ALPHA,GL_UNSIGNED_BYTE,alpha);
        free(alpha);cairo_destroy(cr);cairo_surface_destroy(raster);g_object_unref(layout);pango_font_description_free(font);
        entry->value=strdup(value);entry->size=size;entry->max_width=max_width;entry->bold=bold;entry->scale=render_scale;
    }
    entry->used=++stamp;float w=(float)entry->width/render_scale,h=(float)entry->height/render_scale;
    const GLfloat vertices[]={x,y,0,0,x+w,y,1,0,x,y+h,0,1,x+w,y+h,1,1};
    uniforms(text_program,color);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,entry->texture);
    glUniform1i(glGetUniformLocation(text_program,"glyph"),0);quad(vertices);
}
/* Decode each small application icon once per size/file revision; keep desktop
 * composition on the GPU. Missing or unsupported icons use the shell fallback. */
int gpu_image(const char *path,float x,float y,float size) {
    struct image_entry { char *path; int pixels; time_t modified; long ns; GLuint texture; unsigned long used; };
    static struct image_entry images[128];
    static GLuint image_program;
    struct stat st;
    if(!path||stat(path,&st)||!S_ISREG(st.st_mode)||st.st_size>8*1024*1024)return 0;
    int pixels=(int)(size*render_scale);if(pixels<1||pixels>512)return 0;
    struct image_entry *entry=NULL,*oldest=&images[0];
    for(int i=0;i<128;i++) {
        if(images[i].path&&images[i].pixels==pixels&&images[i].modified==st.st_mtime&&images[i].ns==st.st_mtim.tv_nsec&&!strcmp(images[i].path,path)){entry=&images[i];break;}
        if(images[i].used<oldest->used)oldest=&images[i];
    }
    if(!entry) {
        if(getenv("HARMOSAIL_DESKTOP_DIAGNOSTICS"))fprintf(stderr,"Desktop icon decode: %s\n",path);
        GdkPixbuf *source=gdk_pixbuf_new_from_file_at_scale(path,pixels,pixels,TRUE,NULL);if(!source)return 0;
        trace("icon decoded");
        int w=gdk_pixbuf_get_width(source),h=gdk_pixbuf_get_height(source),channels=gdk_pixbuf_get_n_channels(source),stride=gdk_pixbuf_get_rowstride(source);
        if(w<1||h<1||w>pixels||h>pixels||(channels!=3&&channels!=4)){g_object_unref(source);return 0;}
        const unsigned char *input=gdk_pixbuf_read_pixels(source);
        unsigned char *rgba=calloc((size_t)pixels*pixels,4);if(!rgba){g_object_unref(source);return 0;}
        for(int row=0;row<h;row++)for(int col=0;col<w;col++) {
            const unsigned char *a=input+row*stride+col*channels;
            unsigned char *b=rgba+(((row+(pixels-h)/2)*pixels)+col+(pixels-w)/2)*4;
            unsigned alpha=channels==4?a[3]:255;
            b[0]=a[0]*alpha/255;b[1]=a[1]*alpha/255;b[2]=a[2]*alpha/255;b[3]=alpha;
        }
        entry=oldest;free(entry->path);if(entry->texture)glDeleteTextures(1,&entry->texture);
        entry->path=strdup(path);entry->pixels=pixels;entry->modified=st.st_mtime;entry->ns=st.st_mtim.tv_nsec;
        glGenTextures(1,&entry->texture);glBindTexture(GL_TEXTURE_2D,entry->texture);glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,pixels,pixels,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
        free(rgba);g_object_unref(source);
    }
    entry->used=++stamp;
    if(!image_program)image_program=program("precision highp float; varying vec2 uv; uniform sampler2D icon; void main(){gl_FragColor=texture2D(icon,uv);}");
    const GLfloat vertices[]={x,y,0,0,x+size,y,1,0,x,y+size,0,1,x+size,y+size,1,1};
    uniforms(image_program,0xffffff);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,entry->texture);
    glUniform1i(glGetUniformLocation(image_program,"icon"),0);quad(vertices);return 1;
}
void gpu_clip(int x,int y,int w,int h) {
    glEnable(GL_SCISSOR_TEST);glScissor(x*render_scale,(height-y-h)*render_scale,w*render_scale,h*render_scale);
}
void gpu_unclip(void) { glDisable(GL_SCISSOR_TEST); }
void gpu_present(struct gpu_surface *surface) {
    trace("present begin");
    if(!eglSwapBuffers(egl_display,surface->egl)){fprintf(stderr,"Desktop EGL swap failed: 0x%x\n",eglGetError());exit(2);}
    trace("present done");
}
