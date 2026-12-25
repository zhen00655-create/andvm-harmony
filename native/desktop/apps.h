// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <gio/gdesktopappinfo.h>
struct desktop_app { GDesktopAppInfo *info; char *id, *name, *icon, *wm_class; };
void apps_init(void);
int apps_poll(void);
int apps_count(void);
const struct desktop_app *apps_get(int index);
const struct desktop_app *apps_find(const char *id);
int apps_matches(const struct desktop_app *app, const char *window_app);
int apps_launch(const char *id, GError **error);
