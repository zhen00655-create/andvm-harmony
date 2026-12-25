// SPDX-License-Identifier: GPL-2.0-only
// Linux desktop shell and a shared-context, GPU-drawn Wayland file window.
#define _GNU_SOURCE
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <time.h>
#include <poll.h>
#include <errno.h>
#include <execinfo.h>
#include <ucontext.h>
#include "shell-protocol.h"
#include "xdg-shell-protocol.h"
#include "renderer.h"
#include "apps.h"

struct view {
    struct wl_surface *surface;
    struct gpu_surface *gpu;
    struct wl_callback *frame;
    int width, height, configured, dirty;
};
struct task { uint32_t id, maximized; char title[256], app[128]; };
struct item { char name[256]; int directory; };
static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_output *output;
static struct wl_seat *seat;
static struct harmosail_desktop_shell *shell;
static struct xdg_wm_base *wm;
static struct xdg_surface *file_xdg;
static struct xdg_toplevel *file_top;
static struct wl_cursor_theme *cursors;
static struct wl_surface *cursor_surface, *grab_surface;
static struct view home, panel, browser, *pointer_view, *touch_view;
static double pointer_x, pointer_y, touch_x, touch_y, touch_last_y;
static int touch_id=-1, touch_moved, task_count, pending_count, ready, output_scale=1, shell_version;
static int overview, task_request, pending_launch=-1, file_maximized, file_restore_width, file_restore_height, pointer_grab;
static struct task tasks[64], pending_tasks[64];
static struct item files[8192];
static int file_count, show_hidden;
static float scroll, task_scroll, app_scroll;
static char pending_app[512], app_notice[160];
static char folder[PATH_MAX], notice[128];
static const uint32_t ink=0x26313d, muted=0x75818d, accent=0x456d9d;
static const char *programs[]={NULL, "mousepad", "foot"};
static const char *app_ids[]={"org.harmosail.Files", "mousepad", "foot"};
static void draw(struct view *v);
static void open_files(void);
static void close_files(void);
static void refresh_tasks(void) {
    if(task_request)return;
    task_request=1;pending_count=0;harmosail_desktop_shell_list_windows(shell);
}
static void icon(int id,float x,float y,float size,uint32_t c){
    float s=size/40.;
#define LINE(a,b,d,e) gpu_line(x+(a)*s,y+(b)*s,x+(d)*s,y+(e)*s,2*s,c)
    if(id==0){LINE(3,12,15,12);LINE(15,12,20,17);LINE(20,17,37,17);LINE(37,17,37,33);LINE(37,33,3,33);LINE(3,33,3,12);}
    else if(id==1){LINE(9,5,27,5);LINE(27,5,33,12);LINE(33,12,33,35);LINE(33,35,9,35);LINE(9,35,9,5);LINE(15,16,27,16);LINE(15,23,27,23);LINE(15,29,23,29);}
    else if(id==2){LINE(4,8,36,8);LINE(36,8,36,33);LINE(36,33,4,33);LINE(4,33,4,8);LINE(11,15,18,21);LINE(18,21,11,27);LINE(23,27,30,27);}
    else if(id==3){for(int i=0;i<4;i++)gpu_rect(x+(6+(i%2)*17)*s,y+(6+(i/2)*17)*s,11*s,11*s,3*s,c);}
    else if(id==4){LINE(6,10,29,10);LINE(29,10,29,34);LINE(29,34,6,34);LINE(6,34,6,10);LINE(14,5,35,5);LINE(35,5,35,28);}
    else if(id==5){LINE(25,10,15,20);LINE(15,20,25,30);}
    else if(id==6){LINE(12,12,28,28);LINE(28,12,12,28);}
#undef LINE
}
static int compare_items(const void *left,const void *right){
    const struct item *a=left,*b=right;
    if(a->directory!=b->directory)return b->directory-a->directory;
    return strcasecmp(a->name,b->name);
}
static void read_folder(const char *path){
    char resolved[PATH_MAX];
    if(!realpath(path,resolved)){snprintf(notice,sizeof(notice),"Cannot open this folder");return;}
    DIR *dir=opendir(resolved);if(!dir){snprintf(notice,sizeof(notice),"Permission denied or folder unavailable");return;}
    file_count=0;notice[0]=0;
    struct dirent *entry;
    while((entry=readdir(dir))){
        if(!strcmp(entry->d_name,".")||!strcmp(entry->d_name,"..")||(!show_hidden&&entry->d_name[0]=='.'))continue;
        if(file_count==8192){snprintf(notice,sizeof(notice),"Showing the first 8192 items");break;}
        struct item *item=&files[file_count++];snprintf(item->name,sizeof(item->name),"%s",entry->d_name);
        item->directory=entry->d_type==DT_DIR;
        if(entry->d_type==DT_LNK||entry->d_type==DT_UNKNOWN){struct stat st;if(!fstatat(dirfd(dir),entry->d_name,&st,0))item->directory=S_ISDIR(st.st_mode);}
    }
    closedir(dir);qsort(files,file_count,sizeof(files[0]),compare_items);snprintf(folder,sizeof(folder),"%s",resolved);scroll=0;
}
static void spawn(int index,const char *path) {
    if(!path)for(int i=0;i<task_count;i++)if(strcasestr(tasks[i].app,app_ids[index])) {
        harmosail_desktop_shell_activate_window(shell,tasks[i].id);return;
    }
    if(index==0){open_files();return;}
    char *args[]={(char *)programs[index],(char *)path,NULL};
    char **env=g_get_environ();
    env=g_environ_unsetenv(env,"WAYLAND_SOCKET");
    env=g_environ_setenv(env,"WAYLAND_DISPLAY","harmosail-wayland",TRUE);
    env=g_environ_setenv(env,"GDK_BACKEND","wayland",TRUE);
    env=g_environ_setenv(env,"QT_QPA_PLATFORM","wayland",TRUE);
    GError *error=NULL;
    if(!g_spawn_async(NULL,args,env,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,&error)) {
        snprintf(app_notice,sizeof(app_notice),"Unable to open application");g_clear_error(&error);draw(&home);
    }
    g_strfreev(env);
}
static void desktop(void) {
    overview=0;harmosail_desktop_shell_show_home(shell);draw(&home);draw(&panel);
}
static void launch(int index) {
    overview=0;draw(&home);pending_launch=index;refresh_tasks();
}
static int app_columns(void) { return (home.width-32)/112>0?(home.width-32)/112:1; }
static float app_max_scroll(void) {
    int rows=(apps_count()+1+app_columns()-1)/app_columns();
    return fmaxf(0,rows*112-(home.height-112));
}
static void launch_entry(const char *id) {
    snprintf(pending_app,sizeof(pending_app),"%s",id);app_notice[0]=0;
    overview=0;draw(&home);refresh_tasks();
}
static int sidebar(void) { return browser.width>=760?176:0; }
static int list_top(void) { return 104; }
static int list_height(void) { return browser.height-list_top()-24; }
static void scroll_list(struct view *v,float amount) {
    if(v==&browser) {
        float maximum=fmaxf(0,file_count*56-list_height());
        scroll=fmaxf(0,fminf(maximum,scroll+amount));draw(&browser);
    } else if(v==&home&&!overview) {
        app_scroll=fmaxf(0,fminf(app_max_scroll(),app_scroll+amount));draw(&home);
    } else if(v==&home&&overview) {
        float maximum=fmaxf(0,task_count*64-(home.height-180));
        task_scroll=fmaxf(0,fminf(maximum,task_scroll+amount));draw(&home);
    }
}
static void app_icon(int index,float x,float y,float size) {
    uint32_t colors[]={0xe0ac48,0x6685b0,0x344450};
    gpu_rect(x,y,size,size,size*.23f,colors[index]);
    icon(index,x+size*.16f,y+size*.16f,size*.68f,0xffffff);
}
static void render_panel(struct view *v) {
    gpu_rect(0,0,v->width,1,0,0x465560);
    int icons[]={3,0,2,1,4};
    for(int i=0;i<5;i++) {
        float x=10+i*48;
        if(i==4&&overview)gpu_rect(x,5,42,42,10,0x425362);
        icon(icons[i],x+7,11,28,0xe4ebef);
        if(i>0&&i<4) {
            int app=i==1?0:i==2?2:1;
            for(int j=0;j<task_count;j++)if(strcasestr(tasks[j].app,app_ids[app])) {
                gpu_rect(x+17,49,8,3,1.5f,0xadcce0);break;
            }
        }
    }
    time_t now=time(NULL);struct tm local;localtime_r(&now,&local);
    char clock[16];strftime(clock,sizeof(clock),"%H:%M",&local);
    gpu_text(clock,v->width-69,17,16,62,0xe4ebef,0);
}
static void render_browser(struct view *v) {
    gpu_rect(0,0,v->width,48,0,0xe4e8ed);
    icon(0,14,10,28,accent);gpu_text("Files",50,14,16,v->width-210,ink,1);
    gpu_line(v->width-132,25,v->width-116,25,1.5f,ink);
    gpu_rect(v->width-84,17,14,14,1,ink);gpu_rect(v->width-82.5f,18.5f,11,11,0,0xe4e8ed);
    icon(6,v->width-42,8,32,ink);
    gpu_rect(0,48,v->width,56,0,0xf2f4f6);
    icon(5,12,60,30,ink);gpu_text("Home",54,67,14,58,accent,0);
    gpu_rect(118,58,v->width-194,36,6,0xffffff);
    gpu_text(folder,128,67,14,v->width-216,ink,0);
    gpu_text(show_hidden?"Hide":"Hidden",v->width-66,67,13,62,accent,0);
    int left=sidebar();
    if(left) {
        gpu_rect(0,104,left,v->height-104,0,0xeef1f4);
        const char *places[]={"Home","Downloads","Documents","File system"};
        for(int i=0;i<4;i++){icon(0,14,119+i*52,24,muted);gpu_text(places[i],48,123+i*52,14,120,ink,0);}
    }
    int first=(int)(scroll/56),end=first+list_height()/56+2;
    gpu_clip(left,104,v->width-left,list_height());
    for(int i=first;i<file_count&&i<end;i++) {
        float y=104+i*56-scroll;
        if(i%2)gpu_rect(left,y,v->width-left,56,0,0xf8f9fa);
        icon(files[i].directory?0:1,left+18,y+13,30,files[i].directory?0xc19238:muted);
        gpu_text(files[i].name,left+62,y+19,16,v->width-left-78,ink,0);
        gpu_rect(left+62,y+55,v->width-left-78,1,0,0xeff1f3);
    }
    gpu_unclip();
    if(!file_count)gpu_text("Empty folder",left+24,140,16,v->width-left-48,muted,0);
    char status[160];snprintf(status,sizeof(status),"%d items",file_count);
    gpu_rect(0,v->height-24,v->width,24,0,0xf2f4f6);
    gpu_text(notice[0]?notice:status,12,v->height-20,12,v->width-24,muted,0);
}
static void render_desktop(struct view *v) {
    gpu_wallpaper();
    int columns=app_columns();
    gpu_clip(0,16,v->width,v->height>112?v->height-112:1);
    for(int i=0;i<=apps_count();i++) {
        float x=16+(i%columns)*112,y=24+(i/columns)*112-app_scroll;
        if(y+96<16||y>v->height-96)continue;
        const struct desktop_app *app=i?apps_get(i-1):NULL;
        const char *label=app?app->name:"Files";
        if(!app)app_icon(0,x+24,y,56);
        else if(!gpu_image(app->icon,x+24,y,56)) {
            gpu_rect(x+24,y,56,56,13,accent);icon(3,x+36,y+12,32,0xffffff);
        }
        gpu_text(label,x+1,y+67,14,104,0x203446,1);
        gpu_text(label,x,y+66,14,104,0xffffff,1);
    }
    gpu_unclip();
    if(app_notice[0]) {
        gpu_rect(12,v->height-106,v->width-24,30,8,0x253644);
        gpu_text(app_notice,20,v->height-99,13,v->width-40,0xffffff,0);
    }
    if(!overview)return;
    float width=fminf(v->width-32,560),left=(v->width-width)/2,top=24;
    float height=fminf(v->height-112,86+fmaxf(1,task_count)*64);
    gpu_rect(left+3,top+5,width,height,16,0x243b4a);
    gpu_rect(left,top,width,height,16,0xf5f7f9);
    gpu_text("Windows",left+20,top+18,20,width-72,ink,1);
    icon(6,left+width-48,top+12,32,muted);
    gpu_clip(left+8,top+58,width-16,height-66);
    for(int i=(int)(task_scroll/64);i<task_count;i++) {
        float y=top+58+i*64-task_scroll;if(y>top+height)break;
        gpu_rect(left+8,y,width-16,58,9,0xffffff);
        icon(4,left+20,y+14,28,accent);
        gpu_text(tasks[i].title[0]?tasks[i].title:tasks[i].app,left+60,y+20,14,width-210,ink,0);
        if(shell_version>=2){gpu_rect(left+width-144,y+8,80,42,9,0xe5ecf3);gpu_text(tasks[i].maximized?"Float":"Max",left+width-132,y+21,13,60,accent,0);}
        icon(6,left+width-54,y+12,32,muted);
    }
    gpu_unclip();
    if(!task_count)gpu_text("No open windows",left+20,top+66,15,width-40,muted,0);
}
static void render(struct view *v) {
    wl_surface_set_buffer_scale(v->surface,output_scale);
    if(!v->gpu)v->gpu=gpu_create(v->surface,v->width*output_scale,v->height*output_scale);
    else gpu_resize(v->gpu,v->width*output_scale,v->height*output_scale);
    if(!v->gpu||!gpu_begin(v->gpu,v==&panel?0x253644:0xffffff,output_scale))exit(2);
    if(v==&panel)render_panel(v);else if(v==&browser)render_browser(v);else render_desktop(v);
    gpu_present(v->gpu);
    if(home.configured&&panel.configured&&!ready){ready=1;harmosail_desktop_shell_desktop_ready(shell);}
}
static void frame_done(void *data,struct wl_callback *callback,uint32_t time) {
    struct view *v=data;wl_callback_destroy(callback);v->frame=NULL;if(v->dirty)draw(v);
}
static const struct wl_callback_listener frame_listener={frame_done};
static void draw(struct view *v) {
    if(!v->surface||!v->configured||v->width<1||v->height<1||v->width>8192||v->height>8192)return;
    v->dirty=1;if(v->frame)return;v->dirty=0;
    v->frame=wl_surface_frame(v->surface);wl_callback_add_listener(v->frame,&frame_listener,v);render(v);
}
static void open_item(int index) {
    if(index<0||index>=file_count)return;
    char path[PATH_MAX];if(snprintf(path,sizeof(path),"%s/%s",folder,files[index].name)>=(int)sizeof(path))return;
    if(files[index].directory){read_folder(path);draw(&browser);return;}
    struct stat st;if(stat(path,&st)||!S_ISREG(st.st_mode)){snprintf(notice,sizeof(notice),"This file cannot be opened");draw(&browser);return;}
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);char probe[4096];ssize_t n=fd<0?-1:read(fd,probe,sizeof(probe));if(fd>=0)close(fd);
    if(n<0||memchr(probe,0,n>0?(size_t)n:0)){snprintf(notice,sizeof(notice),"No viewer for this file type");draw(&browser);return;}
    spawn(1,path);
}
static void hit(struct view *v,double x,double y) {
    if(!v||x<0||y<0||x>=v->width||y>=v->height)return;
    if(v==&panel) {
        int i=(int)((x-10)/48);if(x<10||i>4||y>58)return;
        if(i==0)desktop();else if(i==4){overview=!overview;task_scroll=0;if(overview)harmosail_desktop_shell_show_home(shell);refresh_tasks();draw(&home);draw(&panel);}
        else launch(i==1?0:i==2?2:1);return;
    }
    if(v==&home) {
        if(!overview){
            if(x<16||y<16||y>=v->height-96||y+app_scroll<24)return;
            int col=(int)((x-16)/112),row=(int)((y-24+app_scroll)/112);
            if(col>=app_columns())return;
            int i=row*app_columns()+col;
            if(i==0)launch(0);
            else {const struct desktop_app *app=apps_get(i-1);if(app)launch_entry(app->id);}
            return;
        }
        float w=fminf(v->width-32,560),left=(v->width-w)/2;
        if(x<left||x>=left+w||y<24||(y<78&&x>left+w-58)){overview=0;draw(&home);draw(&panel);return;}
        if(y<82)return;int i=(int)((y-82+task_scroll)/64);if(i>=task_count)return;
        if(x>left+w-62){harmosail_desktop_shell_close_window(shell,tasks[i].id);refresh_tasks();return;}
        overview=0;draw(&home);draw(&panel);
        if(shell_version>=2&&x>left+w-152)harmosail_desktop_shell_set_window_mode(shell,tasks[i].id,!tasks[i].maximized);
        else harmosail_desktop_shell_activate_window(shell,tasks[i].id);
        return;
    }
    if(y<48) {
        if(x>v->width-48)close_files();
        else if(x>v->width-96){if(file_maximized)xdg_toplevel_unset_maximized(file_top);else xdg_toplevel_set_maximized(file_top);}
        else if(x>v->width-144)xdg_toplevel_set_minimized(file_top);
        return;
    }
    if(y<104) {
        if(x<48){char path[PATH_MAX];snprintf(path,sizeof(path),"%s",folder);char *slash=strrchr(path,'/');if(slash)slash[slash==path?1:0]=0;read_folder(path);}
        else if(x<116)read_folder(getenv("HOME"));
        else if(x>v->width-74){show_hidden=!show_hidden;read_folder(folder);}
        draw(&browser);return;
    }
    if(sidebar()&&x<176&&y<312) {
        int row=(y-104)/52;char path[PATH_MAX];
        if(row==0)read_folder(getenv("HOME"));else if(row==3)read_folder("/");
        else {snprintf(path,sizeof(path),"%s/%s",getenv("HOME"),row==1?"Downloads":"Documents");read_folder(path);}
        draw(&browser);return;
    }
    if(y<v->height-24)open_item((y-104+scroll)/56);
}
static struct view *find_view(struct wl_surface *s) { return s==home.surface?&home:s==panel.surface?&panel:s==browser.surface?&browser:NULL; }
static void configure(void *d,struct harmosail_desktop_shell *s,uint32_t edges,struct wl_surface *surface,int32_t w,int32_t h) {
    struct view *v=find_view(surface);if(!v)return;v->width=w;v->height=v==&panel?72:h;v->configured=1;draw(v);
}
static void prepare_lock(void *d,struct harmosail_desktop_shell *s){harmosail_desktop_shell_unlock(s);}
static void grab(void *d,struct harmosail_desktop_shell *s,uint32_t cursor){}
static void got_window(void *d,struct harmosail_desktop_shell *s,uint32_t id,const char *title,const char *app) {
    if(pending_count==64)return;
    struct task *t=&pending_tasks[pending_count++];memset(t,0,sizeof(*t));t->id=id;
    snprintf(t->title,sizeof(t->title),"%s",title);snprintf(t->app,sizeof(t->app),"%s",app);
}
static void windows_done(void *d,struct harmosail_desktop_shell *s) {
    int changed=task_count!=pending_count||memcmp(tasks,pending_tasks,pending_count*sizeof(*tasks));
    task_count=pending_count;memcpy(tasks,pending_tasks,task_count*sizeof(*tasks));pending_count=0;task_request=0;
    if(changed){if(overview)draw(&home);draw(&panel);}
    if(pending_launch>=0){int i=pending_launch;pending_launch=-1;spawn(i,NULL);}
    if(pending_app[0]) {
        const struct desktop_app *app=apps_find(pending_app);int activated=0;
        for(int i=0;i<task_count;i++)if(apps_matches(app,tasks[i].app)) {
            harmosail_desktop_shell_activate_window(shell,tasks[i].id);activated=1;break;
        }
        if(!activated) {
            GError *error=NULL;
            if(!apps_launch(pending_app,&error)) {
                fprintf(stderr,"Desktop application launch failed: %s\n",error?error->message:"unknown error");
                snprintf(app_notice,sizeof(app_notice),"Unable to open application; check its desktop entry");
                g_clear_error(&error);draw(&home);
            }
        }
        pending_app[0]=0;
    }
}
static void got_window_state(void *d,struct harmosail_desktop_shell *s,uint32_t id,uint32_t maximized) { for(int i=0;i<pending_count;i++)if(pending_tasks[i].id==id)pending_tasks[i].maximized=maximized; }
static const struct harmosail_desktop_shell_listener shell_listener={configure,prepare_lock,grab,got_window,windows_done,got_window_state};
static void xdg_ping(void *d,struct xdg_wm_base *w,uint32_t serial){xdg_wm_base_pong(w,serial);}
static const struct xdg_wm_base_listener wm_listener={xdg_ping};
static void file_configure(void *d,struct xdg_surface *s,uint32_t serial) {
    xdg_surface_ack_configure(s,serial);browser.configured=1;draw(&browser);
}
static const struct xdg_surface_listener xdg_listener={file_configure};
static void file_size(void *d,struct xdg_toplevel *t,int32_t w,int32_t h,struct wl_array *states) {
    int was_maximized=file_maximized;
    file_maximized=0;uint32_t *state;wl_array_for_each(state,states)if(*state==XDG_TOPLEVEL_STATE_MAXIMIZED)file_maximized=1;
    if(w>0)browser.width=w;else if(was_maximized&&!file_maximized)browser.width=file_restore_width;
    if(h>0)browser.height=h;else if(was_maximized&&!file_maximized)browser.height=file_restore_height;
    if(!file_maximized){file_restore_width=browser.width;file_restore_height=browser.height;}
}
static void file_close(void *d,struct xdg_toplevel *t){close_files();}
static const struct xdg_toplevel_listener top_listener={.configure=file_size,.close=file_close};
static void open_files(void) {
    if(browser.surface)return;
    read_folder(folder[0]?folder:getenv("HOME"));
    file_restore_width=browser.width=fmaxf(320,fminf(640,home.width*.8f));
    file_restore_height=browser.height=fmaxf(240,fminf(480,(home.height-72)*.8f));
    file_maximized=0;browser.surface=wl_compositor_create_surface(compositor);
    file_xdg=xdg_wm_base_get_xdg_surface(wm,browser.surface);xdg_surface_add_listener(file_xdg,&xdg_listener,NULL);
    file_top=xdg_surface_get_toplevel(file_xdg);xdg_toplevel_add_listener(file_top,&top_listener,NULL);
    xdg_toplevel_set_app_id(file_top,"org.harmosail.Files");xdg_toplevel_set_title(file_top,"Files");
    xdg_toplevel_set_min_size(file_top,320,240);wl_surface_commit(browser.surface);
}
static void close_files(void) {
    if(!browser.surface)return;
    if(pointer_view==&browser)pointer_view=NULL;if(touch_view==&browser){touch_view=NULL;touch_id=-1;}
    if(browser.frame)wl_callback_destroy(browser.frame);gpu_destroy(browser.gpu);
    xdg_toplevel_destroy(file_top);xdg_surface_destroy(file_xdg);wl_surface_destroy(browser.surface);
    memset(&browser,0,sizeof(browser));file_top=NULL;file_xdg=NULL;refresh_tasks();
}
static int file_grab(struct view *v,double x,double y,uint32_t serial,int touch) {
    if(v!=&browser)return 0;
    uint32_t edge=0;
    if(!file_maximized&&!touch) {
        if(x<6)edge|=XDG_TOPLEVEL_RESIZE_EDGE_LEFT;else if(x>v->width-6)edge|=XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
        if(y<6)edge|=XDG_TOPLEVEL_RESIZE_EDGE_TOP;else if(y>v->height-6)edge|=XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    }
    if(edge){xdg_toplevel_resize(file_top,seat,serial,edge);return 1;}
    if(y<48&&x<v->width-144){xdg_toplevel_move(file_top,seat,serial);return 1;}
    return 0;
}
static void enter(void *d,struct wl_pointer *p,uint32_t serial,struct wl_surface *s,wl_fixed_t x,wl_fixed_t y) {
    pointer_view=find_view(s);pointer_x=wl_fixed_to_double(x);pointer_y=wl_fixed_to_double(y);refresh_tasks();
    if(!cursors)return;struct wl_cursor *cursor=wl_cursor_theme_get_cursor(cursors,"left_ptr");if(!cursor)return;
    struct wl_cursor_image *im=cursor->images[0];wl_pointer_set_cursor(p,serial,cursor_surface,im->hotspot_x,im->hotspot_y);
    wl_surface_attach(cursor_surface,wl_cursor_image_get_buffer(im),0,0);wl_surface_damage(cursor_surface,0,0,im->width,im->height);wl_surface_commit(cursor_surface);
}
static void leave(void *d,struct wl_pointer *p,uint32_t serial,struct wl_surface *s){pointer_view=NULL;}
static void motion(void *d,struct wl_pointer *p,uint32_t time,wl_fixed_t x,wl_fixed_t y){pointer_x=wl_fixed_to_double(x);pointer_y=wl_fixed_to_double(y);}
static void button(void *d,struct wl_pointer *p,uint32_t serial,uint32_t time,uint32_t code,uint32_t state) {
    if(code!=0x110)return;
    if(state==WL_POINTER_BUTTON_STATE_PRESSED)pointer_grab=file_grab(pointer_view,pointer_x,pointer_y,serial,0);
    else {if(!pointer_grab)hit(pointer_view,pointer_x,pointer_y);pointer_grab=0;}
}
static void axis(void *d,struct wl_pointer *p,uint32_t time,uint32_t direction,wl_fixed_t value) { if(direction==WL_POINTER_AXIS_VERTICAL_SCROLL)scroll_list(pointer_view,wl_fixed_to_double(value)*3); }
static const struct wl_pointer_listener pointer_listener={.enter=enter,.leave=leave,.motion=motion,.button=button,.axis=axis};
static void touch_down(void *d,struct wl_touch *t,uint32_t serial,uint32_t time,struct wl_surface *s,int32_t id,wl_fixed_t x,wl_fixed_t y) {
    if(touch_id>=0)return;
    touch_id=id;touch_view=find_view(s);touch_x=wl_fixed_to_double(x);touch_y=wl_fixed_to_double(y);touch_moved=0;touch_last_y=touch_y;refresh_tasks();
    if(file_grab(touch_view,touch_x,touch_y,serial,1)){touch_id=-1;touch_view=NULL;}
}
static void touch_up(void *d,struct wl_touch *t,uint32_t serial,uint32_t time,int32_t id) { if(id==touch_id){if(!touch_moved)hit(touch_view,touch_x,touch_y);touch_id=-1;} }
static void touch_motion(void *d,struct wl_touch *t,uint32_t time,int32_t id,wl_fixed_t x,wl_fixed_t y) {
    if(id!=touch_id)return;double current=wl_fixed_to_double(y);
    if(fabs(current-touch_y)>10||fabs(wl_fixed_to_double(x)-touch_x)>10)touch_moved=1;
    if(touch_moved)scroll_list(touch_view,touch_last_y-current);touch_last_y=current;
}
static void touch_frame(void *d,struct wl_touch *t){}
static void touch_cancel(void *d,struct wl_touch *t){touch_id=-1;touch_view=NULL;}
static const struct wl_touch_listener touch_listener={.down=touch_down,.up=touch_up,.motion=touch_motion,.frame=touch_frame,.cancel=touch_cancel};
static struct wl_pointer *pointer;static struct wl_touch *touch;
static void capabilities(void *d,struct wl_seat *s,uint32_t caps) {
    if((caps&WL_SEAT_CAPABILITY_POINTER)&&!pointer){pointer=wl_seat_get_pointer(s);wl_pointer_add_listener(pointer,&pointer_listener,NULL);}
    if((caps&WL_SEAT_CAPABILITY_TOUCH)&&!touch){touch=wl_seat_get_touch(s);wl_touch_add_listener(touch,&touch_listener,NULL);}
}
static const struct wl_seat_listener seat_listener={.capabilities=capabilities};
static void output_geometry(void *d,struct wl_output *o,int32_t x,int32_t y,int32_t pw,int32_t ph,int32_t sub,const char *make,const char *model,int32_t transform){}
static void output_mode(void *d,struct wl_output *o,uint32_t flags,int32_t w,int32_t h,int32_t refresh){}
static void output_done(void *d,struct wl_output *o){draw(&home);draw(&panel);draw(&browser);}
static void output_scale_changed(void *d,struct wl_output *o,int32_t scale){if(scale>=1&&scale<=4)output_scale=scale;}
static const struct wl_output_listener output_listener={.geometry=output_geometry,.mode=output_mode,.done=output_done,.scale=output_scale_changed};
static void global(void *d,struct wl_registry *r,uint32_t name,const char *interface,uint32_t version) {
    if(!strcmp(interface,"wl_compositor"))compositor=wl_registry_bind(r,name,&wl_compositor_interface,version<3?version:3);
    else if(!strcmp(interface,"wl_shm"))shm=wl_registry_bind(r,name,&wl_shm_interface,1);
    else if(!strcmp(interface,"wl_output")&&!output){output=wl_registry_bind(r,name,&wl_output_interface,version<2?version:2);wl_output_add_listener(output,&output_listener,NULL);}
    else if(!strcmp(interface,"wl_seat")&&!seat){seat=wl_registry_bind(r,name,&wl_seat_interface,1);wl_seat_add_listener(seat,&seat_listener,NULL);}
    else if(!strcmp(interface,"xdg_wm_base")){wm=wl_registry_bind(r,name,&xdg_wm_base_interface,1);xdg_wm_base_add_listener(wm,&wm_listener,NULL);}
    else if(!strcmp(interface,"harmosail_desktop_shell")){shell_version=version<2?version:2;shell=wl_registry_bind(r,name,&harmosail_desktop_shell_interface,shell_version);harmosail_desktop_shell_add_listener(shell,&shell_listener,NULL);}
}
static void global_remove(void *d,struct wl_registry *r,uint32_t id){}
static const struct wl_registry_listener registry_listener={global,global_remove};
static int diagnostic_fd=-1;
static void diagnostic_fault(int sig,siginfo_t *info,void *context) {
    void *frames[48];int count=backtrace(frames,48);
#if defined(__aarch64__)
    ucontext_t *state=context;
    dprintf(diagnostic_fd,"signal=%d pc=%p fault=%p\n",sig,(void *)state->uc_mcontext.pc,info->si_addr);
#endif
    backtrace_symbols_fd(frames,count,diagnostic_fd);
    _exit(128+sig);
}
int main(void) {
    // Explicit diagnostic runs only; never record input or file contents.
    if(getenv("HARMOSAIL_DESKTOP_DIAGNOSTICS")) {
        const char *runtime=getenv("XDG_RUNTIME_DIR");char path[PATH_MAX];
        if(runtime&&snprintf(path,sizeof(path),"%s/harmosail-desktop-fault",runtime)<(int)sizeof(path))
            diagnostic_fd=open(path,O_WRONLY|O_CREAT|O_APPEND|O_CLOEXEC,0600);
        if(diagnostic_fd>=0){struct sigaction action={0};action.sa_sigaction=diagnostic_fault;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);sigaction(SIGSEGV,&action,NULL);}
    }
    signal(SIGCHLD,SIG_IGN);apps_init();display=wl_display_connect(NULL);if(!display)return 1;
    struct wl_registry *registry=wl_display_get_registry(display);wl_registry_add_listener(registry,&registry_listener,NULL);wl_display_roundtrip(display);
    if(!compositor||!shm||!shell||!output||!wm)return 2;
    if(!gpu_init(display)){fprintf(stderr,"Desktop EGL initialization failed\n");return 2;}
    cursors=wl_cursor_theme_load(NULL,28,shm);cursor_surface=wl_compositor_create_surface(compositor);
    // Weston redirects drag focus here. Without it touch motion loses its
    // focused view as soon as a title-bar move begins.
    grab_surface=wl_compositor_create_surface(compositor);
    harmosail_desktop_shell_set_grab_surface(shell,grab_surface);
    home.surface=wl_compositor_create_surface(compositor);panel.surface=wl_compositor_create_surface(compositor);
    harmosail_desktop_shell_set_panel_position(shell,HARMOSAIL_DESKTOP_SHELL_PANEL_POSITION_BOTTOM);
    harmosail_desktop_shell_set_background(shell,output,home.surface);harmosail_desktop_shell_set_panel(shell,output,panel.surface);
    time_t last_poll=0,last_minute=0;
    for(;;) {
        while(wl_display_prepare_read(display)!=0)if(wl_display_dispatch_pending(display)<0)return 1;
        wl_display_flush(display);struct pollfd fd={wl_display_get_fd(display),POLLIN,0};
        int result=poll(&fd,1,1000);
        if(result>0&&(fd.revents&POLLIN)){if(wl_display_read_events(display)<0)break;}
        else {wl_display_cancel_read(display);if(result<0&&errno!=EINTR)break;}
        if(result>0&&(fd.revents&(POLLERR|POLLHUP)))break;
        if(wl_display_dispatch_pending(display)<0)break;
        time_t now=time(NULL);
        if(now/60!=last_minute){last_minute=now/60;draw(&panel);}
        if(now-last_poll>=2){last_poll=now;refresh_tasks();
            if(apps_poll()){app_scroll=fminf(app_scroll,app_max_scroll());draw(&home);}
        }
    }
    return 0;
}
