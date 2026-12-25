// SPDX-License-Identifier: GPL-2.0-only
// Use GIO's Desktop Entry implementation: no shell evaluation of Exec strings.
#include "apps.h"
#include <gtk/gtk.h>
#include <locale.h>
#include <string.h>
static GPtrArray *entries;
static GtkIconTheme *theme;
static GAppInfoMonitor *monitor;
static int dirty = 1;
static void changed(GAppInfoMonitor *source, void *unused) { dirty = 1; }
static void release(void *value) {
    struct desktop_app *app=value;
    g_object_unref(app->info);g_free(app->id);g_free(app->name);g_free(app->icon);g_free(app->wm_class);g_free(app);
}
static int compare(const void *a,const void *b) {
    const struct desktop_app *x=*(struct desktop_app * const *)a,*y=*(struct desktop_app * const *)b;
    int order=g_utf8_collate(x->name,y->name);return order?order:strcmp(x->id,y->id);
}
void apps_init(void) {
    setlocale(LC_ALL,"");
    entries=g_ptr_array_new_with_free_func(release);
    theme=gtk_icon_theme_new();gtk_icon_theme_set_custom_theme(theme,"Adwaita");
    monitor=g_app_info_monitor_get();g_signal_connect(monitor,"changed",G_CALLBACK(changed),NULL);
    apps_poll();
}
int apps_poll(void) {
    while(g_main_context_iteration(NULL,FALSE)) {}
    if(!dirty)return 0;dirty=0;
    GList *all=g_app_info_get_all();g_ptr_array_set_size(entries,0);
    for(GList *item=all;item;item=item->next) {
        GAppInfo *info=item->data;
        if(!G_IS_DESKTOP_APP_INFO(info)||!g_app_info_should_show(info)||!g_app_info_get_id(info))continue;
        struct desktop_app *app=g_new0(struct desktop_app,1);
        app->info=G_DESKTOP_APP_INFO(g_object_ref(info));app->id=g_strdup(g_app_info_get_id(info));
        app->name=g_strdup(g_app_info_get_display_name(info));
        app->wm_class=g_strdup(g_desktop_app_info_get_startup_wm_class(app->info));
        GIcon *icon=g_app_info_get_icon(info);
        GtkIconInfo *found=icon?gtk_icon_theme_lookup_by_gicon(theme,icon,64,GTK_ICON_LOOKUP_FORCE_SIZE):NULL;
        if(found){app->icon=g_strdup(gtk_icon_info_get_filename(found));g_object_unref(found);}
        g_ptr_array_add(entries,app);
    }
    g_list_free_full(all,g_object_unref);g_ptr_array_sort(entries,compare);
    return 1;
}
int apps_count(void) { return entries?(int)entries->len:0; }
const struct desktop_app *apps_get(int index) {
    return entries&&index>=0&&index<(int)entries->len?g_ptr_array_index(entries,index):NULL;
}
const struct desktop_app *apps_find(const char *id) {
    for(int i=0;i<apps_count();i++){const struct desktop_app *app=apps_get(i);if(!strcmp(app->id,id))return app;}
    return NULL;
}
int apps_matches(const struct desktop_app *app,const char *window_app) {
    if(!app||!window_app||!*window_app)return 0;
    if(app->wm_class&&!g_ascii_strcasecmp(app->wm_class,window_app))return 1;
    size_t length=strlen(app->id);
    if(g_str_has_suffix(app->id,".desktop"))length-=8;
    return strlen(window_app)==length&&!g_ascii_strncasecmp(app->id,window_app,length);
}
int apps_launch(const char *id,GError **error) {
    const struct desktop_app *app=apps_find(id);
    if(!app){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_NOT_FOUND,"Application entry was removed");return 0;}
    GAppLaunchContext *context=g_app_launch_context_new();
    g_app_launch_context_setenv(context,"WAYLAND_DISPLAY","harmosail-wayland");
    g_app_launch_context_unsetenv(context,"WAYLAND_SOCKET");
    // Keep DISPLAY inherited so ordinary XWayland applications also work.
    int ok=g_app_info_launch(G_APP_INFO(app->info),NULL,context,error);
    g_object_unref(context);return ok;
}
