#include <rex/de.h>
#include <rex/gfx.h>
#include <rex/hal.h>
#include <rex/sched.h>
#include <rex/serial.h>
#include <rex/vfs.h>
#include <rex/fat32.h>
#include <rex/net.h>

#define TASKBAR_H    48
#define TITLEBAR_H   34
#define WIN_RADIUS   8
#define TELEM_MAX    48

static const de_theme_t g_theme_dark = {
    .dark           = true,
    .win_bg         = 0x1C1F26,
    .win_surface    = 0x242832,
    .win_card       = 0x2E3442,
    .win_titlebar   = 0x20242E,
    .win_border     = 0x383F4E,
    .win_border_foc = 0x5A6B88,
    .text           = 0xF3F6FA,
    .text_dim       = 0x9BA7B8,
    .accent         = 0x0078D4,
    .accent_bright  = 0x60CDFF,
    .taskbar_tint   = 0x141821,
    .taskbar_alpha  = 198,
    .start_tint     = 0x181D28,
    .start_alpha    = 216,
    .hover_bg       = 0x333B4B,
    .divider        = 0x323947,
};

static const de_theme_t g_theme_light = {
    .dark           = false,
    .win_bg         = 0xF7F9FC,
    .win_surface    = 0xEEF2F7,
    .win_card       = 0xFFFFFF,
    .win_titlebar   = 0xE8EEF6,
    .win_border     = 0xCBD5E1,
    .win_border_foc = 0x7BA7D9,
    .text           = 0x151B24,
    .text_dim       = 0x5A6678,
    .accent         = 0x0067C0,
    .accent_bright  = 0x0078D4,
    .taskbar_tint   = 0xEEF3FA,
    .taskbar_alpha  = 215,
    .start_tint     = 0xF2F6FC,
    .start_alpha    = 228,
    .hover_bg       = 0xDCE5F2,
    .divider        = 0xD5DFEC,
};

static bool              g_dark_mode    = true;
static de_wallpaper_id_t g_wallpaper_id = WP_BLOOM_BLUE;
static bool              g_start_open   = false;
static bool              g_qs_open      = false; /* Quick Settings flyout */

/* Start Menu live search */
static char   g_start_search[48];
static size_t g_start_search_len = 0;

/* Quick Settings sliders */
static int32_t g_qs_brightness = 82;
static int32_t g_qs_volume     = 68;

/* Desktop Right-Click Context Menu */
static bool    g_desk_ctx_open = false;
static int32_t g_desk_ctx_x = 0, g_desk_ctx_y = 0;
static int     g_desk_new_seq = 1;

/* Window Edge Snap Preview: 0=none, 1=left, 2=right, 3=maximize */
static int g_snap_preview = 0;

/* Alt+Tab Switcher */
static bool g_alttab_open = false;
static int  g_alttab_sel  = 0;

/* Shared Clipboard */
static char g_clipboard[512];

static de_window_t g_wins[APP_COUNT];
static int         g_zorder[APP_COUNT]; /* bottom..top */
static int         g_zcount = 0;

static int32_t g_mouse_x = 640;
static int32_t g_mouse_y = 400;
static bool    g_mouse_left  = false;
static bool    g_mouse_right = false;
static int     g_drag_win = -1;
static int32_t g_drag_ox = 0, g_drag_oy = 0;
static int     g_resize_win = -1;
static int32_t g_resize_ox = 0, g_resize_oy = 0;
static int     g_active_paint_win = -1;

static uint32_t g_telem[TELEM_MAX];
static size_t   g_telem_count = 0;

static char to_lower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || needle[0] == '\0') return true;
    if (!hay) return false;
    size_t nlen = kstrlen(needle);
    for (size_t i = 0; hay[i] != '\0'; i++) {
        size_t j = 0;
        while (j < nlen && hay[i + j] != '\0' &&
               to_lower_ch(hay[i + j]) == to_lower_ch(needle[j])) {
            j++;
        }
        if (j == nlen) return true;
    }
    return false;
}

const de_theme_t *de_get_theme(void) {
    return g_dark_mode ? &g_theme_dark : &g_theme_light;
}

void de_set_dark_mode(bool dark) {
    g_dark_mode = dark;
}

bool de_is_dark_mode(void) {
    return g_dark_mode;
}

void de_set_wallpaper(de_wallpaper_id_t wp) {
    if (wp >= WP_COUNT) wp = WP_BLOOM_BLUE;
    g_wallpaper_id = wp;
    de_wallpaper_render(wp, gfx_width(), gfx_height());
}

de_wallpaper_id_t de_get_wallpaper(void) {
    return g_wallpaper_id;
}

void de_set_start_menu(bool open) {
    g_start_open = open;
    if (!open) {
        g_start_search[0] = '\0';
        g_start_search_len = 0;
    }
}

bool de_is_start_menu_open(void) {
    return g_start_open;
}

void de_set_quick_settings(bool open) {
    g_qs_open = open;
}

bool de_is_quick_settings_open(void) {
    return g_qs_open;
}

void de_clipboard_set(const char *text) {
    if (!text) return;
    kstrncpy(g_clipboard, text, sizeof(g_clipboard) - 1);
    g_clipboard[sizeof(g_clipboard) - 1] = '\0';
}

const char *de_clipboard_get(void) {
    return g_clipboard;
}

static void telem_push(uint32_t v) {
    if (g_telem_count < TELEM_MAX) {
        g_telem[g_telem_count++] = v;
    } else {
        for (size_t i = 1; i < TELEM_MAX; i++) g_telem[i - 1] = g_telem[i];
        g_telem[TELEM_MAX - 1] = v;
    }
}

uint32_t de_get_telemetry_sample(size_t idx) {
    return (idx < g_telem_count) ? g_telem[idx] : 0;
}

size_t de_get_telemetry_count(void) {
    return g_telem_count;
}

static void bring_to_front(int id) {
    int pos = -1;
    for (int i = 0; i < g_zcount; i++) {
        if (g_zorder[i] == id) { pos = i; break; }
    }
    if (pos >= 0) {
        for (int i = pos; i + 1 < g_zcount; i++) g_zorder[i] = g_zorder[i + 1];
        g_zorder[g_zcount - 1] = id;
    } else if (g_zcount < APP_COUNT) {
        g_zorder[g_zcount++] = id;
    }
}

static int top_visible_window(void) {
    for (int i = g_zcount - 1; i >= 0; i--) {
        int id = g_zorder[i];
        if (g_wins[id].open && !g_wins[id].minimized) return id;
    }
    return -1;
}

static void snap_window(int id, int mode) {
    if (id < 0 || id >= APP_COUNT) return;
    de_window_t *w = &g_wins[id];
    int32_t gw = (int32_t)gfx_width();
    int32_t gh = (int32_t)gfx_height() - TASKBAR_H;
    if (!w->maximized) {
        w->saved_x = w->x; w->saved_y = w->y;
        w->saved_w = w->w; w->saved_h = w->h;
    }
    if (mode == 1) {
        w->maximized = false;
        w->x = 0; w->y = 0; w->w = gw / 2; w->h = gh;
    } else if (mode == 2) {
        w->maximized = false;
        w->x = gw / 2; w->y = 0; w->w = gw - gw / 2; w->h = gh;
    } else if (mode == 3) {
        if (!w->maximized) {
            w->maximized = true;
            w->x = 0; w->y = 0; w->w = gw; w->h = gh;
        } else {
            w->maximized = false;
            w->x = w->saved_x; w->y = w->saved_y;
            w->w = w->saved_w; w->h = w->saved_h;
        }
    }
}

void de_open_app(de_app_id_t app) {
    if (app >= APP_COUNT) return;
    g_wins[app].open = true;
    g_wins[app].minimized = false;
    bring_to_front((int)app);
    de_set_start_menu(false);
    g_desk_ctx_open = false;
}

void de_open_file_in_notepad(const char *path) {
    de_notepad_load_file(path);
    de_open_app(APP_NOTEPAD);
}

void de_init(void) {
    g_dark_mode = true;
    g_wallpaper_id = WP_BLOOM_BLUE;
    g_start_open = false;
    g_qs_open = false;
    g_start_search[0] = '\0';
    g_start_search_len = 0;
    g_desk_ctx_open = false;
    g_snap_preview = 0;
    g_alttab_open = false;
    g_alttab_sel = 0;
    g_clipboard[0] = '\0';

    g_mouse_x = 678;
    g_mouse_y = 450;
    g_mouse_left = false;
    g_mouse_right = false;
    g_drag_win = -1;
    g_resize_win = -1;
    g_active_paint_win = -1;

    de_wallpaper_render(g_wallpaper_id, gfx_width(), gfx_height());
    de_apps_init();

    g_telem_count = 0;
    static const uint32_t seed[24] = {
        28, 34, 31, 45, 52, 48, 39, 44, 62, 58, 51, 47,
        55, 68, 63, 49, 42, 50, 61, 57, 46, 53, 59, 54
    };
    for (size_t i = 0; i < 24; i++) telem_push(seed[i]);

    /* Clean non-overlapping 1280x800 workstation layout:
     *   Left: Terminal (top) + File Explorer /disk (bottom)
     *   Right: Task Manager (SMP 4-core + E1000 + FAT32 + Ring 3 + 1 EB RAM) */
    kmemset(g_wins, 0, sizeof(g_wins));
    g_wins[APP_TERMINAL]   = (de_window_t){ APP_TERMINAL,   "Windows Terminal", 114,  18, 560, 424, 0,0,0,0, 360, 220, true,  false, false };
    g_wins[APP_EXPLORER]   = (de_window_t){ APP_EXPLORER,   "File Explorer",    114, 454, 560, 282, 0,0,0,0, 360, 220, true,  false, false };
    g_wins[APP_TASKMGR]    = (de_window_t){ APP_TASKMGR,    "Task Manager",     688,  18, 574, 718, 0,0,0,0, 420, 320, true,  false, false };
    g_wins[APP_NOTEPAD]    = (de_window_t){ APP_NOTEPAD,    "Notepad",          240, 110, 520, 380, 0,0,0,0, 320, 200, false, false, false };
    g_wins[APP_CALCULATOR] = (de_window_t){ APP_CALCULATOR, "Calculator",       936, 414, 310, 314, 0,0,0,0, 260, 280, false, false, false };
    g_wins[APP_PAINT]      = (de_window_t){ APP_PAINT,      "Paint",            300, 120, 480, 320, 0,0,0,0, 360, 240, false, false, false };
    g_wins[APP_SETTINGS]   = (de_window_t){ APP_SETTINGS,   "Settings",         260, 100, 620, 370, 0,0,0,0, 460, 300, false, false, false };

    g_zcount = 0;
    for (int i = 0; i < APP_COUNT; i++) g_zorder[g_zcount++] = i;
    bring_to_front(APP_EXPLORER);
    bring_to_front(APP_TASKMGR);
    bring_to_front(APP_TERMINAL);
}

/* ---------------- Desktop Shortcut Icons ---------------- */
typedef struct desktop_shortcut {
    const char *label;
    int         app_id;
} desktop_shortcut_t;

static const desktop_shortcut_t g_shortcuts[8] = {
    { "This PC",    -1 },
    { "Explorer",   APP_EXPLORER },
    { "Notepad",    APP_NOTEPAD },
    { "Terminal",   APP_TERMINAL },
    { "Task Mgr",   APP_TASKMGR },
    { "Calculator", APP_CALCULATOR },
    { "Paint",      APP_PAINT },
    { "Settings",   APP_SETTINGS },
};

static void draw_desktop_icons(void) {
    int32_t sx = 16;
    int32_t sy = 18;
    int32_t cell_w = 82;
    int32_t cell_h = 84;
    for (int i = 0; i < 8; i++) {
        int32_t ix = sx;
        int32_t iy = sy + i * cell_h;
        if (iy + cell_h > (int32_t)gfx_height() - TASKBAR_H) break;
        if (g_mouse_x >= ix && g_mouse_x < ix + cell_w &&
            g_mouse_y >= iy && g_mouse_y < iy + cell_h - 6) {
            gfx_fill_round_rect_aa(ix, iy, cell_w, cell_h - 6, 6, 0xFFFFFF, 34);
            gfx_draw_round_rect_aa(ix, iy, cell_w, cell_h - 6, 6, 0xFFFFFF, 70);
        }
        int32_t icon_x = ix + (cell_w - 36) / 2;
        int32_t icon_y = iy + 6;
        if (g_shortcuts[i].app_id < 0) {
            de_draw_thispc_icon(icon_x, icon_y, 36);
        } else {
            de_draw_app_icon((de_app_id_t)g_shortcuts[i].app_id, icon_x, icon_y, 36);
        }
        int32_t tw = gfx_measure_text_aa(g_shortcuts[i].label, &g_font_ui_12);
        int32_t tx = ix + (cell_w - tw) / 2;
        gfx_draw_text_aa(tx + 1, iy + 51, g_shortcuts[i].label, &g_font_ui_12, 0x05080F);
        gfx_draw_text_aa(tx,     iy + 50, g_shortcuts[i].label, &g_font_ui_12, 0xF5F8FC);
    }
}

/* ---------------- Window Chrome ---------------- */
static void draw_window(const de_window_t *w, bool focused) {
    const de_theme_t *th = de_get_theme();
    int32_t r = w->maximized ? 0 : WIN_RADIUS;

    if (!w->maximized) {
        gfx_draw_shadow_round_rect(w->x, w->y, w->w, w->h, r, focused ? 14 : 9, focused ? 115 : 70);
    }

    gfx_fill_round_rect_aa(w->x, w->y, w->w, w->h, r, th->win_bg, 255);
    gfx_fill_round_rect_aa(w->x, w->y, w->w, TITLEBAR_H + r, r, th->win_titlebar, 255);
    gfx_fill_rect(w->x, w->y + TITLEBAR_H, w->w, r, th->win_bg);
    gfx_draw_hline(w->x + 1, w->y + TITLEBAR_H - 1, w->w - 2, th->divider);

    de_draw_app_icon(w->id, w->x + 10, w->y + 8, 18);
    gfx_draw_text_aa(w->x + 34, w->y + 8, w->title, &g_font_ui_14b, focused ? th->text : th->text_dim);

    int32_t btn_w = 40;
    int32_t close_x = w->x + w->w - btn_w;
    int32_t max_x   = close_x - btn_w;
    int32_t min_x   = max_x - btn_w;

    bool hov_close = (g_mouse_x >= close_x && g_mouse_x < close_x + btn_w && g_mouse_y >= w->y && g_mouse_y < w->y + TITLEBAR_H);
    bool hov_max   = (g_mouse_x >= max_x   && g_mouse_x < max_x + btn_w   && g_mouse_y >= w->y && g_mouse_y < w->y + TITLEBAR_H);
    bool hov_min   = (g_mouse_x >= min_x   && g_mouse_x < min_x + btn_w   && g_mouse_y >= w->y && g_mouse_y < w->y + TITLEBAR_H);

    if (hov_min)   gfx_fill_rect_alpha(min_x, w->y + 1, btn_w, TITLEBAR_H - 2, th->hover_bg, 220);
    if (hov_max)   gfx_fill_rect_alpha(max_x, w->y + 1, btn_w, TITLEBAR_H - 2, th->hover_bg, 220);
    if (hov_close) gfx_fill_round_rect_aa(close_x, w->y + 1, btn_w - 1, TITLEBAR_H - 2, r > 0 ? r - 1 : 0, 0xC42B1C, 255);

    uint32_t ic = th->text;
    gfx_draw_hline(min_x + 15, w->y + 17, 10, ic);
    gfx_draw_rect(max_x + 15, w->y + 12, 10, 10, ic);
    uint32_t xc = hov_close ? 0xFFFFFF : ic;
    gfx_draw_line_aa(close_x + 15, w->y + 12, close_x + 24, w->y + 21, xc);
    gfx_draw_line_aa(close_x + 24, w->y + 12, close_x + 15, w->y + 21, xc);

    int32_t cx = w->x + 1;
    int32_t cy = w->y + TITLEBAR_H;
    int32_t cw = w->w - 2;
    int32_t ch = w->h - TITLEBAR_H - 1;
    gfx_set_clip(cx, cy, cw, ch);
    de_app_draw(w->id, cx, cy, cw, ch);
    gfx_reset_clip();

    gfx_draw_round_rect_aa(w->x, w->y, w->w, w->h, r, focused ? th->win_border_foc : th->win_border, 255);
}

/* ---------------- Snap Preview Overlay ---------------- */
static void draw_snap_preview(void) {
    if (g_snap_preview == 0) return;
    const de_theme_t *th = de_get_theme();
    int32_t gw = (int32_t)gfx_width();
    int32_t gh = (int32_t)gfx_height() - TASKBAR_H;
    int32_t sx = 8, sy = 8, sw = gw - 16, sh = gh - 16;
    if (g_snap_preview == 1) { sw = gw / 2 - 12; }
    else if (g_snap_preview == 2) { sx = gw / 2 + 4; sw = gw / 2 - 12; }
    gfx_fill_round_rect_aa(sx, sy, sw, sh, 10, th->accent_bright, 48);
    gfx_draw_round_rect_aa(sx, sy, sw, sh, 10, th->accent_bright, 210);
}

/* ---------------- Windows 11 Acrylic Taskbar ---------------- */
static void get_taskbar_layout(int32_t *out_start_x, int32_t *out_search_x, int32_t *out_apps_x) {
    int32_t gw = (int32_t)gfx_width();
    int32_t search_w = 136;
    int32_t item_step = 44;
    int32_t total_w = 40 + 8 + search_w + 10 + APP_COUNT * item_step;
    int32_t x0 = (gw - total_w) / 2;
    if (out_start_x)  *out_start_x  = x0;
    if (out_search_x) *out_search_x = x0 + 48;
    if (out_apps_x)   *out_apps_x   = x0 + 48 + search_w + 10;
}

static void draw_taskbar(void) {
    const de_theme_t *th = de_get_theme();
    int32_t gw = (int32_t)gfx_width();
    int32_t gh = (int32_t)gfx_height();
    int32_t ty = gh - TASKBAR_H;

    gfx_blur_rect(0, ty, gw, TASKBAR_H, 8);
    gfx_fill_rect_alpha(0, ty, gw, TASKBAR_H, th->taskbar_tint, th->taskbar_alpha);
    gfx_fill_rect_alpha(0, ty, gw, 1, 0xFFFFFF, th->dark ? 45 : 160);

    int32_t start_x = 0, search_x = 0, apps_x = 0;
    get_taskbar_layout(&start_x, &search_x, &apps_x);

    bool start_hov = g_start_open || (g_mouse_x >= start_x && g_mouse_x < start_x + 40 && g_mouse_y >= ty + 4 && g_mouse_y < gh - 4);
    if (start_hov) {
        gfx_fill_round_rect_aa(start_x, ty + 4, 40, 40, 6, 0xFFFFFF, th->dark ? 28 : 110);
    }
    de_draw_start_icon(start_x + 9, ty + 13, 22);

    gfx_fill_round_rect_aa(search_x, ty + 9, 136, 30, 15, th->dark ? 0x2B3240 : 0xFFFFFF, th->dark ? 210 : 225);
    gfx_draw_round_rect_aa(search_x, ty + 9, 136, 30, 15, 0xFFFFFF, th->dark ? 35 : 120);
    gfx_fill_circle_aa(search_x + 17, ty + 23, 5, th->text_dim, 200);
    gfx_fill_circle_aa(search_x + 17, ty + 23, 3, th->dark ? 0x2B3240 : 0xFFFFFF, 255);
    gfx_draw_line_aa(search_x + 20, ty + 26, search_x + 24, ty + 30, th->text_dim);
    gfx_draw_text_aa(search_x + 32, ty + 16, "Search", &g_font_ui_12, th->text_dim);

    int top_id = top_visible_window();
    for (int i = 0; i < APP_COUNT; i++) {
        int32_t bx = apps_x + i * 44;
        bool open = g_wins[i].open;
        bool focused = (i == top_id && !g_start_open && !g_qs_open);
        bool hov = (g_mouse_x >= bx && g_mouse_x < bx + 40 && g_mouse_y >= ty + 4 && g_mouse_y < gh - 4);
        if (focused || hov) {
            gfx_fill_round_rect_aa(bx, ty + 4, 40, 40, 6, 0xFFFFFF, focused ? (th->dark ? 30 : 125) : (th->dark ? 18 : 80));
        }
        de_draw_app_icon((de_app_id_t)i, bx + 8, ty + 11, 24);
        if (open) {
            int32_t pw = focused ? 16 : 6;
            gfx_fill_round_rect_aa(bx + (40 - pw) / 2, gh - 5, pw, 3, 1, focused ? th->accent_bright : th->text_dim, 255);
        }
    }

    /* Right System Tray (clickable -> opens Quick Settings flyout) */
    int32_t tray_x = gw - 168;
    bool tray_hov = g_qs_open || (g_mouse_x >= tray_x && g_mouse_x < gw - 8 && g_mouse_y >= ty + 4 && g_mouse_y < gh - 4);
    if (tray_hov) {
        gfx_fill_round_rect_aa(tray_x, ty + 4, 160, 40, 6, 0xFFFFFF, th->dark ? 26 : 100);
    }

    hal_rtc_time_t rt;
    if (!hal_rtc_read(&rt)) {
        rt = (hal_rtc_time_t){ 2026, 12, 28, 12, 0, 0 };
    }
    char tstr[16], dstr[16];
    ksnprintf(tstr, sizeof(tstr), "%02u:%02u", (unsigned)rt.hour, (unsigned)rt.minute);
    ksnprintf(dstr, sizeof(dstr), "%02u/%02u/%04u", (unsigned)rt.month, (unsigned)rt.day, (unsigned)rt.year);

    int32_t tw = gfx_measure_text_aa(tstr, &g_font_ui_12);
    int32_t dw = gfx_measure_text_aa(dstr, &g_font_ui_12);
    int32_t clock_right = gw - 16;
    gfx_draw_text_aa(clock_right - tw, ty + 8,  tstr, &g_font_ui_12, th->text);
    gfx_draw_text_aa(clock_right - dw, ty + 24, dstr, &g_font_ui_12, th->text_dim);

    de_draw_tray_icons(clock_right - dw - 66, ty + 17, th->text);
}

/* ---------------- Frosted-Glass Start Menu with Live Search ---------------- */
static void get_start_rect(int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh) {
    int32_t sw = 540;
    int32_t sh = 496;
    *ox = ((int32_t)gfx_width() - sw) / 2;
    *oy = (int32_t)gfx_height() - TASKBAR_H - sh - 12;
    *ow = sw;
    *oh = sh;
}

static const char *g_rec_files[4] = {
    "/disk/README.TXT",
    "/home/alex/welcome.txt",
    "/etc/os-release",
    "/proc/cpuinfo",
};
static const char *g_rec_names[4] = {
    "README.TXT (/disk)",
    "welcome.txt",
    "os-release (0.4.0)",
    "cpuinfo (SMP)",
};

static void draw_start_menu(void) {
    if (!g_start_open) return;
    const de_theme_t *th = de_get_theme();
    int32_t sx, sy, sw, sh;
    get_start_rect(&sx, &sy, &sw, &sh);

    gfx_draw_shadow_round_rect(sx, sy, sw, sh, 12, 16, 130);
    gfx_blur_rect(sx, sy, sw, sh, 10);
    gfx_fill_round_rect_aa(sx, sy, sw, sh, 12, th->start_tint, th->start_alpha);
    gfx_draw_round_rect_aa(sx, sy, sw, sh, 12, 0xFFFFFF, th->dark ? 45 : 140);

    /* Live Search Box */
    gfx_fill_round_rect_aa(sx + 24, sy + 20, sw - 48, 34, 17, th->dark ? 0x10141C : 0xFFFFFF, 232);
    gfx_draw_round_rect_aa(sx + 24, sy + 20, sw - 48, 34, 17, th->accent_bright, 180);
    if (g_start_search_len > 0) {
        char qline[64];
        ksnprintf(qline, sizeof(qline), "%s_", g_start_search);
        gfx_draw_text_aa(sx + 44, sy + 29, qline, &g_font_ui_12, th->text);
    } else {
        gfx_draw_text_aa(sx + 44, sy + 29, "Type here to search apps, files, and settings", &g_font_ui_12, th->text_dim);
    }

    if (g_start_search_len > 0) {
        gfx_draw_text_aa(sx + 28, sy + 72, "Live Search Results (Enter to open)", &g_font_ui_14b, th->accent_bright);
        int32_t ry = sy + 104;
        int shown = 0;

        /* Matching apps */
        for (int i = 0; i < APP_COUNT && shown < 6; i++) {
            if (contains_ci(g_wins[i].title, g_start_search)) {
                if (shown == 0) {
                    gfx_fill_round_rect_aa(sx + 24, ry - 4, sw - 48, 40, 6, th->hover_bg, 220);
                    gfx_draw_round_rect_aa(sx + 24, ry - 4, sw - 48, 40, 6, th->accent_bright, 180);
                }
                de_draw_app_icon((de_app_id_t)i, sx + 34, ry + 2, 26);
                gfx_draw_text_aa(sx + 72, ry + 2, g_wins[i].title, &g_font_ui_14, th->text);
                gfx_draw_text_aa(sx + 72, ry + 19, "App  |  RexOS 0.4.0", &g_font_ui_12, th->text_dim);
                ry += 46;
                shown++;
            }
        }
        /* Matching /disk files */
        vfs_dirent_t ents[12];
        int dn = vfs_readdir("/disk", ents, 12);
        for (int i = 0; i < dn && shown < 6; i++) {
            if (contains_ci(ents[i].name, g_start_search)) {
                if (shown == 0) {
                    gfx_fill_round_rect_aa(sx + 24, ry - 4, sw - 48, 40, 6, th->hover_bg, 220);
                }
                de_draw_file_icon(sx + 36, ry + 4, 22);
                gfx_draw_text_aa(sx + 72, ry + 2, ents[i].name, &g_font_ui_14, th->text);
                gfx_draw_text_aa(sx + 72, ry + 19, "FAT32 File  |  /disk", &g_font_ui_12, th->text_dim);
                ry += 46;
                shown++;
            }
        }
        if (shown == 0) {
            gfx_draw_text_aa(sx + 34, ry + 10, "No matching apps or files.", &g_font_ui_14, th->text_dim);
        }
    } else {
        gfx_draw_text_aa(sx + 28, sy + 72, "Pinned", &g_font_ui_14b, th->text);
        gfx_fill_round_rect_aa(sx + sw - 104, sy + 69, 76, 22, 4, th->hover_bg, 190);
        gfx_draw_text_aa(sx + sw - 92, sy + 73, "All apps >", &g_font_ui_12, th->text_dim);

        int32_t cell_w = (sw - 56) / 4;
        int32_t cell_h = 84;
        for (int i = 0; i < 8; i++) {
            int col = i % 4;
            int row = i / 4;
            int32_t cx = sx + 28 + col * cell_w;
            int32_t cy = sy + 102 + row * cell_h;
            if (g_mouse_x >= cx && g_mouse_x < cx + cell_w && g_mouse_y >= cy && g_mouse_y < cy + cell_h) {
                gfx_fill_round_rect_aa(cx + 4, cy, cell_w - 8, cell_h - 6, 6, 0xFFFFFF, th->dark ? 22 : 110);
            }
            if (i < APP_COUNT) {
                de_draw_app_icon((de_app_id_t)i, cx + (cell_w - 32) / 2, cy + 10, 32);
                int32_t tw = gfx_measure_text_aa(g_wins[i].title, &g_font_ui_12);
                gfx_draw_text_aa_clipped(cx + (cell_w - tw) / 2, cy + 50, cell_w - 8, g_wins[i].title, &g_font_ui_12, th->text);
            } else {
                de_draw_thispc_icon(cx + (cell_w - 32) / 2, cy + 10, 32);
                int32_t tw = gfx_measure_text_aa("This PC", &g_font_ui_12);
                gfx_draw_text_aa_clipped(cx + (cell_w - tw) / 2, cy + 50, cell_w - 8, "This PC", &g_font_ui_12, th->text);
            }
        }

        gfx_draw_text_aa(sx + 28, sy + 286, "Recommended", &g_font_ui_14b, th->text);
        int32_t rec_w = (sw - 68) / 2;
        for (int i = 0; i < 4; i++) {
            int col = i % 2;
            int row = i / 2;
            int32_t rx = sx + 28 + col * (rec_w + 12);
            int32_t ry = sy + 314 + row * 48;
            if (g_mouse_x >= rx && g_mouse_x < rx + rec_w && g_mouse_y >= ry && g_mouse_y < ry + 42) {
                gfx_fill_round_rect_aa(rx, ry, rec_w, 42, 6, 0xFFFFFF, th->dark ? 22 : 110);
            }
            de_draw_file_icon(rx + 8, ry + 10, 22);
            gfx_draw_text_aa_clipped(rx + 38, ry + 6,  rec_w - 44, g_rec_names[i], &g_font_ui_12, th->text);
            gfx_draw_text_aa_clipped(rx + 38, ry + 22, rec_w - 44, g_rec_files[i], &g_font_ui_12, th->text_dim);
        }
    }

    int32_t fy = sy + sh - 54;
    gfx_fill_rect_alpha(sx + 1, fy, sw - 2, 53, th->dark ? 0x0E121A : 0xE2E9F4, 175);
    gfx_draw_hline(sx + 1, fy, sw - 2, th->divider);
    gfx_fill_circle_aa(sx + 44, fy + 27, 15, th->accent, 255);
    gfx_draw_text_aa(sx + 36, fy + 20, "AS", &g_font_ui_12, 0xFFFFFF);
    gfx_draw_text_aa(sx + 68, fy + 19, "Alex Stefan  |  RexOS 0.4.0", &g_font_ui_14, th->text);

    int32_t px = sx + sw - 42;
    int32_t py = fy + 27;
    gfx_fill_circle_aa(px, py, 9, th->text, 40);
    gfx_draw_vline(px, py - 6, 6, th->text);
    gfx_draw_round_rect_aa(px - 6, py - 5, 13, 12, 6, th->text, 220);
}

/* ---------------- Windows 11 Acrylic Quick Settings Flyout ---------------- */
static void get_qs_rect(int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh) {
    int32_t qw = 324;
    int32_t qh = 336;
    *ox = (int32_t)gfx_width() - qw - 12;
    *oy = (int32_t)gfx_height() - TASKBAR_H - qh - 12;
    *ow = qw;
    *oh = qh;
}

static void draw_quick_settings(void) {
    if (!g_qs_open) return;
    const de_theme_t *th = de_get_theme();
    int32_t qx, qy, qw, qh;
    get_qs_rect(&qx, &qy, &qw, &qh);

    gfx_draw_shadow_round_rect(qx, qy, qw, qh, 12, 16, 130);
    gfx_blur_rect(qx, qy, qw, qh, 10);
    gfx_fill_round_rect_aa(qx, qy, qw, qh, 12, th->start_tint, th->start_alpha);
    gfx_draw_round_rect_aa(qx, qy, qw, qh, 12, 0xFFFFFF, th->dark ? 45 : 140);

    gfx_draw_text_aa(qx + 18, qy + 14, "Quick Settings", &g_font_ui_14b, th->text);

    net_info_t ni;
    net_get_info(&ni);
    char ip_s[24];
    if (ni.present && ni.ip != 0U) {
        net_format_ip(ni.ip, ip_s, sizeof(ip_s));
    } else {
        kstrcpy(ip_s, "Offline");
    }

    fat32_info_t fi;
    fat32_get_info(&fi);

    /* 2x2 Action Tiles */
    int32_t tw = (qw - 44) / 2;
    int32_t thh = 62;
    const char *t_titles[4] = {
        "E1000 Network",
        g_dark_mode ? "Dark Theme" : "Light Theme",
        "Wallpaper",
        "FAT32 /disk",
    };
    const char *wp_names[3] = { "Bloom Blue", "Midnight", "Sunset" };
    char t_subs[4][32];
    kstrncpy(t_subs[0], ip_s, 31);
    kstrcpy(t_subs[1], "Click to toggle");
    kstrcpy(t_subs[2], wp_names[g_wallpaper_id % 3]);
    kstrncpy(t_subs[3], fi.mounted ? fi.label : "Unmounted", 31);
    bool t_active[4] = { ni.present && ni.dhcp_ok, g_dark_mode, true, fi.mounted };

    for (int i = 0; i < 4; i++) {
        int col = i % 2;
        int row = i / 2;
        int32_t tx = qx + 16 + col * (tw + 12);
        int32_t ty = qy + 44 + row * (thh + 10);
        uint32_t bg = t_active[i] ? th->accent : th->win_card;
        uint32_t fg = t_active[i] ? 0xFFFFFF : th->text;
        uint32_t sub = t_active[i] ? 0xDCEEFF : th->text_dim;
        gfx_fill_round_rect_aa(tx, ty, tw, thh, 8, bg, t_active[i] ? 230 : 220);
        gfx_draw_round_rect_aa(tx, ty, tw, thh, 8, 0xFFFFFF, 40);
        gfx_draw_text_aa_clipped(tx + 12, ty + 12, tw - 20, t_titles[i], &g_font_ui_12, fg);
        gfx_draw_text_aa_clipped(tx + 12, ty + 32, tw - 20, t_subs[i], &g_font_ui_12, sub);
    }

    /* Brightness Slider */
    int32_t sy1 = qy + 196;
    char blbl[32], vlbl[32];
    ksnprintf(blbl, sizeof(blbl), "Brightness   %d%%", (int)g_qs_brightness);
    ksnprintf(vlbl, sizeof(vlbl), "Volume       %d%%", (int)g_qs_volume);
    gfx_draw_text_aa(qx + 18, sy1, blbl, &g_font_ui_12, th->text);
    int32_t track_x = qx + 18, track_w = qw - 36;
    gfx_fill_round_rect_aa(track_x, sy1 + 22, track_w, 6, 3, th->win_bg, 255);
    int32_t bfill = (track_w * g_qs_brightness) / 100;
    gfx_fill_round_rect_aa(track_x, sy1 + 22, bfill, 6, 3, th->accent_bright, 255);
    gfx_fill_circle_aa(track_x + bfill, sy1 + 25, 8, 0xFFFFFF, 255);
    gfx_fill_circle_aa(track_x + bfill, sy1 + 25, 5, th->accent, 255);

    /* Volume Slider */
    int32_t sy2 = sy1 + 48;
    gfx_draw_text_aa(qx + 18, sy2, vlbl, &g_font_ui_12, th->text);
    gfx_fill_round_rect_aa(track_x, sy2 + 22, track_w, 6, 3, th->win_bg, 255);
    int32_t vfill = (track_w * g_qs_volume) / 100;
    gfx_fill_round_rect_aa(track_x, sy2 + 22, vfill, 6, 3, th->accent_bright, 255);
    gfx_fill_circle_aa(track_x + vfill, sy2 + 25, 8, 0xFFFFFF, 255);
    gfx_fill_circle_aa(track_x + vfill, sy2 + 25, 5, th->accent, 255);

    /* Footer */
    gfx_draw_hline(qx + 1, qy + qh - 36, qw - 2, th->divider);
    gfx_draw_text_aa(qx + 18, qy + qh - 25, "Battery 100%  |  AC Power", &g_font_ui_12, th->text_dim);
}

/* ---------------- Desktop Right-Click Context Menu ---------------- */
static const char *g_desk_ctx_items[6] = {
    "New File (/disk)",
    "New Folder (/disk)",
    "Next Wallpaper",
    "Toggle Dark/Light",
    "Open Terminal",
    "Settings",
};

static void draw_desktop_ctx_menu(void) {
    if (!g_desk_ctx_open) return;
    const de_theme_t *th = de_get_theme();
    int32_t mx = g_desk_ctx_x;
    int32_t my = g_desk_ctx_y;
    int32_t mw = 176, mh = 164;
    if (mx + mw > (int32_t)gfx_width() - 8) mx = (int32_t)gfx_width() - mw - 8;
    if (my + mh > (int32_t)gfx_height() - TASKBAR_H - 8) my = (int32_t)gfx_height() - TASKBAR_H - mh - 8;

    gfx_draw_shadow_round_rect(mx, my, mw, mh, 8, 12, 120);
    gfx_blur_rect(mx, my, mw, mh, 6);
    gfx_fill_round_rect_aa(mx, my, mw, mh, 8, th->start_tint, 236);
    gfx_draw_round_rect_aa(mx, my, mw, mh, 8, 0xFFFFFF, 55);

    for (int i = 0; i < 6; i++) {
        int32_t iy = my + 6 + i * 25;
        if (g_mouse_x >= mx + 4 && g_mouse_x < mx + mw - 4 && g_mouse_y >= iy && g_mouse_y < iy + 23) {
            gfx_fill_round_rect_aa(mx + 4, iy, mw - 8, 23, 5, th->hover_bg, 220);
        }
        gfx_draw_text_aa(mx + 14, iy + 5, g_desk_ctx_items[i], &g_font_ui_12, th->text);
    }
}

/* ---------------- Alt+Tab Frosted Acrylic Switcher ---------------- */
static void draw_alttab_overlay(void) {
    if (!g_alttab_open) return;
    const de_theme_t *th = de_get_theme();
    int open_ids[APP_COUNT];
    int n = 0;
    for (int i = g_zcount - 1; i >= 0; i--) {
        int id = g_zorder[i];
        if (g_wins[id].open) open_ids[n++] = id;
    }
    if (n == 0) return;
    if (g_alttab_sel >= n) g_alttab_sel = 0;

    int32_t card_w = 136, card_h = 100, gap = 12;
    int32_t ow = n * card_w + (n - 1) * gap + 36;
    int32_t oh = card_h + 56;
    int32_t ox = ((int32_t)gfx_width() - ow) / 2;
    int32_t oy = ((int32_t)gfx_height() - TASKBAR_H - oh) / 2;

    gfx_draw_shadow_round_rect(ox, oy, ow, oh, 12, 16, 130);
    gfx_blur_rect(ox, oy, ow, oh, 10);
    gfx_fill_round_rect_aa(ox, oy, ow, oh, 12, th->start_tint, 224);
    gfx_draw_round_rect_aa(ox, oy, ow, oh, 12, 0xFFFFFF, 55);
    gfx_draw_text_aa(ox + 18, oy + 12, "Switch Window (Alt+Tab)", &g_font_ui_12, th->text_dim);

    for (int i = 0; i < n; i++) {
        int id = open_ids[i];
        int32_t cx = ox + 18 + i * (card_w + gap);
        int32_t cy = oy + 36;
        bool sel = (i == g_alttab_sel);
        gfx_fill_round_rect_aa(cx, cy, card_w, card_h, 8, sel ? th->hover_bg : th->win_surface, 235);
        gfx_draw_round_rect_aa(cx, cy, card_w, card_h, 8, sel ? th->accent_bright : th->divider, 255);
        de_draw_app_icon((de_app_id_t)id, cx + (card_w - 36) / 2, cy + 16, 36);
        int32_t tw = gfx_measure_text_aa(g_wins[id].title, &g_font_ui_12);
        gfx_draw_text_aa_clipped(cx + (card_w - tw) / 2, cy + 64, card_w - 12, g_wins[id].title, &g_font_ui_12, th->text);
    }
}

/* ---------------- Crisp Arrow Cursor ---------------- */
static void draw_cursor(int32_t x, int32_t y) {
    static const uint8_t shape[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 6, 6, 3, 3, 2, 1
    };
    for (int row = 0; row < 16; row++) {
        int len = shape[row];
        gfx_put_pixel(x, y + row, 0x0B0E14);
        for (int col = 1; col < len; col++) {
            gfx_put_pixel(x + col, y + row, (col == len - 1 || row == 15) ? 0x0B0E14 : 0xFFFFFF);
        }
    }
}

void de_render(void) {
    gfx_reset_clip();
    gfx_blit_buffer(de_wallpaper_buffer(), gfx_width(), gfx_height());

    draw_desktop_icons();

    int top_id = top_visible_window();
    for (int i = 0; i < g_zcount; i++) {
        int id = g_zorder[i];
        if (g_wins[id].open && !g_wins[id].minimized) {
            draw_window(&g_wins[id], id == top_id && !g_start_open && !g_qs_open);
        }
    }

    draw_snap_preview();
    draw_taskbar();
    draw_start_menu();
    draw_quick_settings();
    draw_desktop_ctx_menu();
    draw_alttab_overlay();
    draw_cursor(g_mouse_x, g_mouse_y);
    gfx_present();
}

/* ---------------- Input Event Handling ---------------- */
static void launch_start_top_match(void) {
    for (int i = 0; i < APP_COUNT; i++) {
        if (contains_ci(g_wins[i].title, g_start_search)) {
            de_open_app((de_app_id_t)i);
            return;
        }
    }
    vfs_dirent_t ents[12];
    int dn = vfs_readdir("/disk", ents, 12);
    for (int i = 0; i < dn; i++) {
        if (contains_ci(ents[i].name, g_start_search)) {
            char p[VFS_MAX_PATH];
            ksnprintf(p, sizeof(p), "/disk/%s", ents[i].name);
            de_open_file_in_notepad(p);
            return;
        }
    }
}

static void handle_right_click(int32_t mx, int32_t my) {
    int32_t gh = (int32_t)gfx_height();
    if (my >= gh - TASKBAR_H) return;
    de_set_start_menu(false);
    g_qs_open = false;

    for (int i = g_zcount - 1; i >= 0; i--) {
        int id = g_zorder[i];
        de_window_t *w = &g_wins[id];
        if (!w->open || w->minimized) continue;
        if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) {
            bring_to_front(id);
            if (my >= w->y + TITLEBAR_H) {
                de_app_right_click(w->id, mx - (w->x + 1), my - (w->y + TITLEBAR_H),
                                   w->w - 2, w->h - TITLEBAR_H - 1);
            }
            return;
        }
    }

    g_desk_ctx_x = mx;
    g_desk_ctx_y = my;
    g_desk_ctx_open = true;
}

static void handle_mouse_down(int32_t mx, int32_t my) {
    int32_t gw = (int32_t)gfx_width();
    int32_t gh = (int32_t)gfx_height();
    int32_t ty = gh - TASKBAR_H;

    /* 0. Desktop context menu hit-test */
    if (g_desk_ctx_open) {
        int32_t cx = g_desk_ctx_x, cy = g_desk_ctx_y, mw = 176, mh = 164;
        if (cx + mw > gw - 8) cx = gw - mw - 8;
        if (cy + mh > ty - 8) cy = ty - mh - 8;
        if (mx >= cx && mx < cx + mw && my >= cy && my < cy + mh) {
            int item = (my - cy - 6) / 25;
            g_desk_ctx_open = false;
            if (item == 0) {
                char p[VFS_MAX_PATH];
                ksnprintf(p, sizeof(p), "/disk/DESK%d.TXT", g_desk_new_seq++);
                vfs_write(p, "Created from RexDE v3 Desktop context menu.\n", 43);
                de_explorer_refresh();
            } else if (item == 1) {
                char p[VFS_MAX_PATH];
                ksnprintf(p, sizeof(p), "/disk/FOLD%d", g_desk_new_seq++);
                vfs_mkdir(p);
                de_explorer_refresh();
            } else if (item == 2) {
                de_set_wallpaper((de_wallpaper_id_t)((g_wallpaper_id + 1) % WP_COUNT));
            } else if (item == 3) {
                de_set_dark_mode(!g_dark_mode);
            } else if (item == 4) {
                de_open_app(APP_TERMINAL);
            } else if (item == 5) {
                de_open_app(APP_SETTINGS);
            }
            return;
        }
        g_desk_ctx_open = false;
    }

    /* 1. Quick Settings flyout hit-test */
    if (g_qs_open) {
        int32_t qx, qy, qw, qh;
        get_qs_rect(&qx, &qy, &qw, &qh);
        if (mx >= qx && mx < qx + qw && my >= qy && my < qy + qh) {
            int32_t tw = (qw - 44) / 2;
            int32_t thh = 62;
            for (int i = 0; i < 4; i++) {
                int col = i % 2, row = i / 2;
                int32_t bx = qx + 16 + col * (tw + 12);
                int32_t by = qy + 44 + row * (thh + 10);
                if (mx >= bx && mx < bx + tw && my >= by && my < by + thh) {
                    if (i == 1) de_set_dark_mode(!g_dark_mode);
                    else if (i == 2) de_set_wallpaper((de_wallpaper_id_t)((g_wallpaper_id + 1) % WP_COUNT));
                    else if (i == 3) de_open_app(APP_EXPLORER);
                    return;
                }
            }
            int32_t track_x = qx + 18, track_w = qw - 36;
            if (mx >= track_x && mx <= track_x + track_w) {
                int32_t pct = ((mx - track_x) * 100) / track_w;
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                if (my >= qy + 206 && my <= qy + 236) g_qs_brightness = pct;
                else if (my >= qy + 254 && my <= qy + 284) g_qs_volume = pct;
            }
            return;
        }
        if (my < ty) g_qs_open = false;
    }

    /* 2. Start menu hit-test */
    if (g_start_open) {
        int32_t sx, sy, sw, sh;
        get_start_rect(&sx, &sy, &sw, &sh);
        if (mx >= sx && mx < sx + sw && my >= sy && my < sy + sh) {
            if (g_start_search_len == 0) {
                int32_t cell_w = (sw - 56) / 4;
                int32_t cell_h = 84;
                if (my >= sy + 102 && my < sy + 102 + 2 * cell_h && mx >= sx + 28 && mx < sx + sw - 28) {
                    int col = (mx - (sx + 28)) / cell_w;
                    int row = (my - (sy + 102)) / cell_h;
                    int idx = row * 4 + col;
                    if (idx >= 0 && idx < APP_COUNT) de_open_app((de_app_id_t)idx);
                    else if (idx == APP_COUNT) de_open_app(APP_EXPLORER);
                    return;
                }
                int32_t rec_w = (sw - 68) / 2;
                if (my >= sy + 314 && my < sy + 314 + 96) {
                    int row = (my - (sy + 314)) / 48;
                    int col = (mx >= sx + 28 + rec_w + 12) ? 1 : 0;
                    int idx = row * 2 + col;
                    if (idx >= 0 && idx < 4) de_open_file_in_notepad(g_rec_files[idx]);
                    return;
                }
            } else {
                launch_start_top_match();
                return;
            }
            return;
        }
        if (my < ty) de_set_start_menu(false);
    }

    /* 3. Taskbar hit-test */
    if (my >= ty) {
        int32_t start_x = 0, search_x = 0, apps_x = 0;
        get_taskbar_layout(&start_x, &search_x, &apps_x);
        if (mx >= start_x && mx < start_x + 40) {
            de_set_start_menu(!g_start_open);
            return;
        }
        if (mx >= search_x && mx < search_x + 136) {
            de_set_start_menu(true);
            return;
        }
        if (mx >= gw - 168 && mx < gw - 8) {
            g_qs_open = !g_qs_open;
            return;
        }
        for (int i = 0; i < APP_COUNT; i++) {
            int32_t bx = apps_x + i * 44;
            if (mx >= bx && mx < bx + 40) {
                de_set_start_menu(false);
                if (!g_wins[i].open) {
                    de_open_app((de_app_id_t)i);
                } else if (g_wins[i].minimized) {
                    g_wins[i].minimized = false;
                    bring_to_front(i);
                } else if (top_visible_window() == i) {
                    g_wins[i].minimized = true;
                } else {
                    bring_to_front(i);
                }
                return;
            }
        }
        return;
    }

    /* 4. Windows top-to-bottom */
    for (int i = g_zcount - 1; i >= 0; i--) {
        int id = g_zorder[i];
        de_window_t *w = &g_wins[id];
        if (!w->open || w->minimized) continue;
        if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) {
            bring_to_front(id);
            if (my < w->y + TITLEBAR_H) {
                int32_t btn_w = 40;
                int32_t close_x = w->x + w->w - btn_w;
                int32_t max_x   = close_x - btn_w;
                int32_t min_x   = max_x - btn_w;
                if (mx >= close_x) { w->open = false; return; }
                if (mx >= max_x)   { snap_window(id, 3); return; }
                if (mx >= min_x)   { w->minimized = true; return; }
                if (!w->maximized) {
                    g_drag_win = id;
                    g_drag_ox = mx - w->x;
                    g_drag_oy = my - w->y;
                }
                return;
            }
            if (!w->maximized && mx >= w->x + w->w - 14 && my >= w->y + w->h - 14) {
                g_resize_win = id;
                g_resize_ox = mx - w->w;
                g_resize_oy = my - w->h;
                return;
            }
            if (w->id == APP_PAINT) g_active_paint_win = id;
            de_app_click(w->id, mx - (w->x + 1), my - (w->y + TITLEBAR_H),
                         w->w - 2, w->h - TITLEBAR_H - 1, true);
            return;
        }
    }

    /* 5. Desktop shortcut icons */
    if (mx >= 16 && mx < 98) {
        int idx = (my - 18) / 84;
        if (idx >= 0 && idx < 8) {
            if (g_shortcuts[idx].app_id < 0) de_open_app(APP_EXPLORER);
            else de_open_app((de_app_id_t)g_shortcuts[idx].app_id);
        }
    }
}

void de_handle_event(const hal_input_event_t *ev) {
    if (!ev) return;

    if (ev->type == HAL_INPUT_MOUSE) {
        int32_t gw = (int32_t)gfx_width();
        int32_t gh = (int32_t)gfx_height();
        g_mouse_x += ev->dx;
        g_mouse_y += ev->dy;
        if (g_mouse_x < 0) g_mouse_x = 0;
        if (g_mouse_y < 0) g_mouse_y = 0;
        if (g_mouse_x >= gw) g_mouse_x = gw - 1;
        if (g_mouse_y >= gh) g_mouse_y = gh - 1;

        bool now_left  = (ev->buttons & 1U) != 0;
        bool now_right = (ev->buttons & 2U) != 0;

        if (now_right && !g_mouse_right) {
            handle_right_click(g_mouse_x, g_mouse_y);
        }
        g_mouse_right = now_right;

        if (now_left && !g_mouse_left) {
            handle_mouse_down(g_mouse_x, g_mouse_y);
        } else if (!now_left && g_mouse_left) {
            if (g_drag_win >= 0 && g_snap_preview != 0) {
                snap_window(g_drag_win, g_snap_preview);
                g_snap_preview = 0;
            }
            if (g_active_paint_win >= 0) {
                de_window_t *w = &g_wins[g_active_paint_win];
                de_app_click(w->id, g_mouse_x - (w->x + 1), g_mouse_y - (w->y + TITLEBAR_H),
                             w->w - 2, w->h - TITLEBAR_H - 1, false);
            }
            g_drag_win = -1;
            g_resize_win = -1;
            g_active_paint_win = -1;
        } else if (now_left && g_mouse_left) {
            if (g_drag_win >= 0) {
                de_window_t *w = &g_wins[g_drag_win];
                w->x = g_mouse_x - g_drag_ox;
                w->y = g_mouse_y - g_drag_oy;
                if (w->y < 0) w->y = 0;
                if (w->y > gh - TASKBAR_H - TITLEBAR_H) w->y = gh - TASKBAR_H - TITLEBAR_H;
                if (g_mouse_x < 20) g_snap_preview = 1;
                else if (g_mouse_x > gw - 20) g_snap_preview = 2;
                else if (g_mouse_y < 16) g_snap_preview = 3;
                else g_snap_preview = 0;
            } else if (g_resize_win >= 0) {
                de_window_t *w = &g_wins[g_resize_win];
                int32_t nw = g_mouse_x - g_resize_ox;
                int32_t nh = g_mouse_y - g_resize_oy;
                if (nw < w->min_w) nw = w->min_w;
                if (nh < w->min_h) nh = w->min_h;
                w->w = nw;
                w->h = nh;
            } else if (g_active_paint_win >= 0) {
                de_window_t *w = &g_wins[g_active_paint_win];
                de_app_drag(w->id, g_mouse_x - (w->x + 1), g_mouse_y - (w->y + TITLEBAR_H),
                            w->w - 2, w->h - TITLEBAR_H - 1);
            }
        }
        g_mouse_left = now_left;
    } else if (ev->type == HAL_INPUT_KEY) {
        /* Release Alt commits Alt+Tab selection */
        if (!ev->pressed && ev->scancode == HAL_KEY_LALT && g_alttab_open) {
            int open_ids[APP_COUNT];
            int n = 0;
            for (int i = g_zcount - 1; i >= 0; i--) {
                if (g_wins[g_zorder[i]].open) open_ids[n++] = g_zorder[i];
            }
            if (n > 0) {
                int chosen = open_ids[g_alttab_sel % n];
                g_wins[chosen].minimized = false;
                bring_to_front(chosen);
            }
            g_alttab_open = false;
            return;
        }

        if (!ev->pressed) return;

        /* Alt+Tab window switcher */
        if (ev->alt && ev->scancode == HAL_KEY_TAB) {
            if (!g_alttab_open) {
                g_alttab_open = true;
                g_alttab_sel  = 1;
            } else {
                g_alttab_sel++;
            }
            return;
        }

        /* Alt+Left / Alt+Right / Alt+Up window snapping */
        if (ev->alt && ev->extended) {
            int top_id = top_visible_window();
            if (ev->scancode == HAL_KEY_LEFT)  { snap_window(top_id, 1); return; }
            if (ev->scancode == HAL_KEY_RIGHT) { snap_window(top_id, 2); return; }
            if (ev->scancode == HAL_KEY_UP)    { snap_window(top_id, 3); return; }
        }

        /* Start Menu toggle: Tab (without Alt), F2, or Super */
        if ((!ev->alt && ev->scancode == HAL_KEY_TAB) ||
            ev->scancode == HAL_KEY_F2 ||
            (ev->extended && ev->scancode == HAL_KEY_SUPER)) {
            de_set_start_menu(!g_start_open);
            return;
        }

        /* Quick Settings flyout toggle: F3 */
        if (ev->scancode == HAL_KEY_F3) {
            g_qs_open = !g_qs_open;
            return;
        }

        if (ev->scancode == HAL_KEY_ESC) {
            de_set_start_menu(false);
            g_qs_open = false;
            g_desk_ctx_open = false;
            g_alttab_open = false;
            return;
        }

        /* Live Start Menu search typing */
        if (g_start_open && ev->ascii != 0) {
            char c = ev->ascii;
            if (c == '\n') {
                launch_start_top_match();
            } else if (c == '\b') {
                if (g_start_search_len > 0) g_start_search[--g_start_search_len] = '\0';
            } else if (c >= 32 && c <= 126 && g_start_search_len + 1 < sizeof(g_start_search)) {
                g_start_search[g_start_search_len++] = c;
                g_start_search[g_start_search_len] = '\0';
            }
            return;
        }

        int top_id = top_visible_window();
        if (top_id >= 0 && !g_start_open) {
            de_app_key((de_app_id_t)top_id, ev);
        }
    }
}

void de_run_loop(void) {
    uint64_t last_telem = hal_read_cycles();
    uint64_t freq = hal_counter_freq_hz();
    uint64_t telem_step = (freq > 0) ? (freq / 2ULL) : 500000000ULL;

    for (;;) {
        bool dirty = false;
        hal_input_event_t ev;
        for (int i = 0; i < 16 && hal_input_poll(&ev); i++) {
            de_handle_event(&ev);
            dirty = true;
        }
        net_poll();
        uint64_t now = hal_read_cycles();
        if (now - last_telem >= telem_step) {
            last_telem = now;
            uint32_t sample = 35U + (uint32_t)((now >> 12) % 40U);
            telem_push(sample);
            dirty = true;
        }
        if (dirty) {
            de_render();
        }
        sched_yield();
        hal_cpu_relax();
    }
}
