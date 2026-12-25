// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
#include <wayland-client.h>
struct gpu_surface;
int gpu_init(struct wl_display *display);
struct gpu_surface *gpu_create(struct wl_surface *surface, int width, int height);
void gpu_destroy(struct gpu_surface *surface);
void gpu_wallpaper(void);
void gpu_resize(struct gpu_surface *surface, int width, int height);
int gpu_begin(struct gpu_surface *surface, uint32_t background, int scale);
void gpu_rect(float x, float y, float width, float height, float radius, uint32_t color);
void gpu_line(float x1, float y1, float x2, float y2, float width, uint32_t color);
int gpu_image(const char *path, float x, float y, float size);
void gpu_text(const char *value, float x, float y, int size, int width, uint32_t color, int bold);
void gpu_clip(int x, int y, int width, int height);
void gpu_unclip(void);
void gpu_present(struct gpu_surface *surface);
