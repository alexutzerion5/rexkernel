#pragma once

#include <rex/types.h>
#include <rex/hal.h>

typedef enum de_app_id {
    APP_EXPLORER   = 0,
    APP_NOTEPAD    = 1,
    APP_CALCULATOR = 2,
    APP_TASKMGR    = 3,
    APP_TERMINAL   = 4,
    APP_PAINT      = 5,
    APP_SETTINGS   = 6,
    APP_COUNT      = 7,
} de_app_id_t;

typedef enum de_wallpaper_id {
    WP_BLOOM_BLUE     = 0,
    WP_MIDNIGHT_SLATE = 1,
    WP_WARM_SUNSET    = 2,
    WP_COUNT          = 3,
} de_wallpaper_id_t;

typedef struct de_theme {
    bool     dark;
    uint32_t win_bg;
    uint32_t win_surface;
    uint32_t win_card;
    uint32_t win_titlebar;
    uint32_t win_border;
    uint32_t win_border_foc;
    uint32_t text;
    uint32_t text_dim;
    uint32_t accent;
    uint32_t accent_bright;
    uint32_t taskbar_tint;
    uint8_t  taskbar_alpha;
    uint32_t start_tint;
    uint8_t  start_alpha;
    uint32_t hover_bg;
    uint32_t divider;
} de_theme_t;

typedef struct de_window {
    de_app_id_t id;
    const char *title;
    int32_t     x, y, w, h;
    int32_t     saved_x, saved_y, saved_w, saved_h;
    int32_t     min_w, min_h;
    bool        open;
    bool        minimized;
    bool        maximized;
} de_window_t;

/* Core DE lifecycle */
void              de_init(void);
void              de_render(void);
void              de_run_loop(void);
void              de_handle_event(const hal_input_event_t *ev);

/* Theme, wallpaper & window control */
const de_theme_t *de_get_theme(void);
void              de_set_dark_mode(bool dark);
bool              de_is_dark_mode(void);
void              de_set_wallpaper(de_wallpaper_id_t wp);
de_wallpaper_id_t de_get_wallpaper(void);
void              de_open_app(de_app_id_t app);
void              de_open_file_in_notepad(const char *path);
void              de_set_start_menu(bool open);
bool              de_is_start_menu_open(void);
void              de_set_quick_settings(bool open);
bool              de_is_quick_settings_open(void);
void              de_clipboard_set(const char *text);
const char       *de_clipboard_get(void);
uint32_t          de_get_telemetry_sample(size_t idx);
size_t            de_get_telemetry_count(void);

/* Icons & procedural Bloom wallpapers (kernel/de_icons.c) */
void              de_wallpaper_render(de_wallpaper_id_t wp, uint32_t w, uint32_t h);
const uint32_t   *de_wallpaper_buffer(void);
void              de_draw_start_icon(int32_t x, int32_t y, int32_t size);
void              de_draw_app_icon(de_app_id_t app, int32_t x, int32_t y, int32_t size);
void              de_draw_thispc_icon(int32_t x, int32_t y, int32_t size);
void              de_draw_folder_icon(int32_t x, int32_t y, int32_t size);
void              de_draw_file_icon(int32_t x, int32_t y, int32_t size);
void              de_draw_tray_icons(int32_t x, int32_t y, uint32_t color);

/* 7 Interactive Apps (kernel/de_apps.c) */
void de_apps_init(void);
void de_app_draw(de_app_id_t app, int32_t x, int32_t y, int32_t w, int32_t h);
void de_app_click(de_app_id_t app, int32_t rx, int32_t ry, int32_t w, int32_t h, bool pressed);
void de_app_right_click(de_app_id_t app, int32_t rx, int32_t ry, int32_t w, int32_t h);
void de_explorer_refresh(void);
void de_app_drag(de_app_id_t app, int32_t rx, int32_t ry, int32_t w, int32_t h);
void de_app_key(de_app_id_t app, const hal_input_event_t *ev);
void de_notepad_load_file(const char *path);
