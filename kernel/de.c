#include <rex/de.h>
#include <rex/gfx.h>
#include <rex/hal.h>
#include <rex/sched.h>
#include <rex/serial.h>
#include <rex/vfs.h>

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

static bool              g_dark_mode = true;
static de_wallpaper_id_t g_wallpaper_id = WP_BLOOM_BLUE;
static bool              g_start_open = false;

static de_window_t g_wins[APP_COUNT];
static int         g_zorder[APP_COUNT]; /* bottom..top */
static int         g_zcount = 0;

static int32_t g_mouse_x = 640;
static int32_t g_mouse_y = 400;
static bool    g_mouse_left = false;
static int     g_drag_win = -1;
static int32_t g_drag_ox = 0, g_drag_oy = 0;
static int     g_resize_win = -1;
static int32_t g_resize_ox = 0, g_resize_oy = 0;
static int     g_active_paint_win = -1;

static uint32_t g_telem[TELEM_MAX];
static size_t   g_telem_count = 0;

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
}

bool de_is_start_menu_open(void) {
    return g_start_open;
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

void de_open_app(de_app_id_t app) {
    if (app >= APP_COUNT) return;
    g_wins[app].open = true;
    g_wins[app].minimized = false;
    bring_to_front((int)app);
    g_start_open = false;
}

void de_open_file_in_notepad(const char *path) {
    de_notepad_load_file(path);
    de_open_app(APP_NOTEPAD);
}

void de_init(void) {
    g_dark_mode = true;
    g_wallpaper_id = WP_BLOOM_BLUE;
    g_start_open = false;
    g_mouse_x = (int32_t)(gfx_width() / 2U);
    g_mouse_y = (int32_t)(gfx_height() / 2U);
    g_mouse_left = false;
    g_drag_win = -1;
    g_resize_win = -1;
    g_active_paint_win = -1;

    de_wallpaper_render(g_wallpaper_id, gfx_width(), gfx_height());
    de_apps_init();

    /* Seed smooth realistic telemetry curve */
    g_telem_count = 0;
    static const uint32_t seed[24] = {
        28, 34, 31, 45, 52, 48, 39, 44, 62, 58, 51, 47,
        55, 68, 63, 49, 42, 50, 61, 57, 46, 53, 59, 54
    };
    for (size_t i = 0; i < 24; i++) telem_push(seed[i]);

    kmemset(g_wins, 0, sizeof(g_wins));
    g_wins[APP_EXPLORER]   = (de_window_t){ APP_EXPLORER,   "File Explorer",    122, 392, 540, 336, 0,0,0,0, 360, 220, true,  false, false };
    g_wins[APP_NOTEPAD]    = (de_window_t){ APP_NOTEPAD,    "Notepad",          240, 110, 520, 380, 0,0,0,0, 320, 200, false, false, false };
    g_wins[APP_CALCULATOR] = (de_window_t){ APP_CALCULATOR, "Calculator",       936, 414, 310, 314, 0,0,0,0, 260, 280, true,  false, false };
    g_wins[APP_TASKMGR]    = (de_window_t){ APP_TASKMGR,    "Task Manager",     686,  38, 560, 358, 0,0,0,0, 420, 280, true,  false, false };
    g_wins[APP_TERMINAL]   = (de_window_t){ APP_TERMINAL,   "Windows Terminal", 122,  38, 540, 336, 0,0,0,0, 360, 220, true,  false, false };
    g_wins[APP_PAINT]      = (de_window_t){ APP_PAINT,      "Paint",            300, 120, 480, 320, 0,0,0,0, 360, 240, false, false, false };
    g_wins[APP_SETTINGS]   = (de_window_t){ APP_SETTINGS,   "Settings",         260, 100, 620, 370, 0,0,0,0, 460, 300, false, false, false };

    g_zcount = 0;
    for (int i = 0; i < APP_COUNT; i++) g_zorder[g_zcount++] = i;
    bring_to_front(APP_EXPLORER);
    bring_to_front(APP_TASKMGR);
    bring_to_front(APP_CALCULATOR);
    bring_to_front(APP_TERMINAL);
}

/* ---------------- Desktop Shortcut Icons ---------------- */
typedef struct desktop_shortcut {
    const char *label;
    int         app_id; /* -1 for This PC -> opens Explorer at / */
} desktop_shortcut_t;

static const desktop_shortcut_t g_shortcuts[8] = {
    { "This PC",       -1 },
    { "Explorer",      APP_EXPLORER },
    { "Notepad",       APP_NOTEPAD },
    { "Terminal",      APP_TERMINAL },
    { "Task Mgr",      APP_TASKMGR },
    { "Calculator",    APP_CALCULATOR },
    { "Paint",         APP_PAINT },
    { "Settings",      APP_SETTINGS },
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
            gfx_draw_round_rect_aa(ix, iy, cell_w, cell_h - 6, 6, 0xFFFFFF, 64);
        }
        int32_t icon_x = ix + (cell_w - 32) / 2;
        int32_t icon_y = iy + 8;
        if (g_shortcuts[i].app_id < 0) {
            de_draw_thispc_icon(icon_x, icon_y, 32);
        } else {
            de_draw_app_icon((de_app_id_t)g_shortcuts[i].app_id, icon_x, icon_y, 32);
        }
        int32_t tw = gfx_measure_text_aa(g_shortcuts[i].label, &g_font_ui_12);
        gfx_draw_text_aa_shadow(ix + (cell_w - tw) / 2, iy + 46, g_shortcuts[i].label, &g_font_ui_12, 0xFFFFFF, 210);
    }
}

/* ---------------- Windows 11 Window Chrome ---------------- */
static void draw_window(const de_window_t *w, bool focused) {
    const de_theme_t *th = de_get_theme();
    int32_t r = w->maximized ? 0 : WIN_RADIUS;

    if (!w->maximized) {
        gfx_draw_shadow_round_rect(w->x, w->y, w->w, w->h, r, focused ? 12 : 8, focused ? 110 : 70);
    }

    /* Window body */
    gfx_fill_round_rect_aa(w->x, w->y, w->w, w->h, r, th->win_bg, 255);
    /* Titlebar */
    gfx_fill_round_rect_aa(w->x, w->y, w->w, TITLEBAR_H, r, th->win_titlebar, 255);
    gfx_fill_rect(w->x, w->y + TITLEBAR_H - r, w->w, r, th->win_titlebar);
    gfx_draw_hline(w->x + 1, w->y + TITLEBAR_H - 1, w->w - 2, th->divider);

    /* App icon & title */
    de_draw_app_icon(w->id, w->x + 10, w->y + 8, 18);
    gfx_draw_text_aa(w->x + 34, w->y + 8, w->title, &g_font_ui_14b, focused ? th->text : th->text_dim);

    /* Windows 11 caption buttons: Minimize, Maximize, Close */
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
    /* Minimize dash */
    gfx_draw_hline(min_x + 15, w->y + 17, 10, ic);
    /* Maximize square */
    gfx_draw_rect(max_x + 15, w->y + 12, 10, 10, ic);
    /* Close X */
    uint32_t xc = hov_close ? 0xFFFFFF : ic;
    gfx_draw_line_aa(close_x + 15, w->y + 12, close_x + 24, w->y + 21, xc);
    gfx_draw_line_aa(close_x + 24, w->y + 12, close_x + 15, w->y + 21, xc);

    /* Client area */
    gfx_set_clip(w->x + 1, w->y + TITLEBAR_H, w->w - 2, w->h - TITLEBAR_H - 1);
    de_app_draw(w->id, w->x + 1, w->y + TITLEBAR_H, w->w - 2, w->h - TITLEBAR_H - 1);
    gfx_reset_clip();

    /* Outer border & subtle luminous top rim */
    gfx_draw_round_rect_aa(w->x, w->y, w->w, w->h, r, focused ? th->win_border_foc : th->win_border, 220);
    if (th->dark) {
        gfx_fill_rect_alpha(w->x + r, w->y + 1, w->w - 2 * r, 1, 0xFFFFFF, focused ? 42 : 20);
    }

    /* Subtle bottom-right resize grip */
    if (!w->maximized) {
        gfx_draw_line_aa(w->x + w->w - 10, w->y + w->h - 3, w->x + w->w - 3, w->y + w->h - 10, th->text_dim);
        gfx_draw_line_aa(w->x + w->w - 6,  w->y + w->h - 3, w->x + w->w - 3, w->y + w->h - 6,  th->text_dim);
    }
}

/* ---------------- Centered Windows 11 Frosted-Glass Taskbar ---------------- */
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

    /* Real frosted-glass Acrylic blur */
    gfx_blur_rect(0, ty, gw, TASKBAR_H, 8);
    gfx_fill_rect_alpha(0, ty, gw, TASKBAR_H, th->taskbar_tint, th->taskbar_alpha);
    gfx_fill_rect_alpha(0, ty, gw, 1, 0xFFFFFF, th->dark ? 45 : 160);

    int32_t start_x = 0, search_x = 0, apps_x = 0;
    get_taskbar_layout(&start_x, &search_x, &apps_x);

    /* Start button */
    bool start_hov = g_start_open || (g_mouse_x >= start_x && g_mouse_x < start_x + 40 && g_mouse_y >= ty + 4 && g_mouse_y < gh - 4);
    if (start_hov) {
        gfx_fill_round_rect_aa(start_x, ty + 4, 40, 40, 6, 0xFFFFFF, th->dark ? 28 : 110);
    }
    de_draw_start_icon(start_x + 9, ty + 13, 22);

    /* Search pill */
    gfx_fill_round_rect_aa(search_x, ty + 9, 136, 30, 15, th->dark ? 0x2B3240 : 0xFFFFFF, th->dark ? 210 : 225);
    gfx_draw_round_rect_aa(search_x, ty + 9, 136, 30, 15, 0xFFFFFF, th->dark ? 35 : 120);
    gfx_fill_circle_aa(search_x + 17, ty + 23, 5, th->text_dim, 200);
    gfx_fill_circle_aa(search_x + 17, ty + 23, 3, th->dark ? 0x2B3240 : 0xFFFFFF, 255);
    gfx_draw_line_aa(search_x + 20, ty + 26, search_x + 24, ty + 30, th->text_dim);
    gfx_draw_text_aa(search_x + 32, ty + 16, "Search", &g_font_ui_12, th->text_dim);

    /* Pinned & running app icons */
    int top_id = top_visible_window();
    for (int i = 0; i < APP_COUNT; i++) {
        int32_t bx = apps_x + i * 44;
        bool open = g_wins[i].open;
        bool focused = (i == top_id && !g_start_open);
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

    /* Right System Tray: status icons + live CMOS/PL031 RTC clock */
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

/* ---------------- Frosted-Glass Start Menu ---------------- */
static void get_start_rect(int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh) {
    int32_t sw = 540;
    int32_t sh = 496;
    *ox = ((int32_t)gfx_width() - sw) / 2;
    *oy = (int32_t)gfx_height() - TASKBAR_H - sh - 12;
    *ow = sw;
    *oh = sh;
}

static const char *g_rec_files[4] = {
    "/home/alex/welcome.txt",
    "/home/alex/notes.txt",
    "/etc/os-release",
    "/proc/meminfo",
};
static const char *g_rec_names[4] = {
    "welcome.txt",
    "notes.txt",
    "os-release",
    "meminfo (1 EB RAM)",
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

    /* Search box */
    gfx_fill_round_rect_aa(sx + 24, sy + 20, sw - 48, 34, 17, th->dark ? 0x10141C : 0xFFFFFF, 225);
    gfx_draw_round_rect_aa(sx + 24, sy + 20, sw - 48, 34, 17, th->accent_bright, 140);
    gfx_draw_text_aa(sx + 44, sy + 29, "Type here to search apps, files, and settings", &g_font_ui_12, th->text_dim);

    /* Pinned header */
    gfx_draw_text_aa(sx + 28, sy + 72, "Pinned", &g_font_ui_14b, th->text);
    gfx_fill_round_rect_aa(sx + sw - 104, sy + 69, 76, 22, 4, th->hover_bg, 190);
    gfx_draw_text_aa(sx + sw - 92, sy + 73, "All apps >", &g_font_ui_12, th->text_dim);

    /* 4x2 Pinned app grid */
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
            gfx_draw_text_aa(cx + (cell_w - tw) / 2, cy + 50, "This PC", &g_font_ui_12, th->text);
        }
    }

    /* Recommended header */
    gfx_draw_text_aa(sx + 28, sy + 286, "Recommended", &g_font_ui_14b, th->text);
    int32_t rec_w = (sw - 68) / 2;
    for (int i = 0; i < 4; i++) {
        int col = i % 2;
        int row = i / 2;
        int32_t rx = sx + 28 + col * (rec_w + 12);
        int32_t ry = sy + 314 + row * 54;
        if (g_mouse_x >= rx && g_mouse_x < rx + rec_w && g_mouse_y >= ry && g_mouse_y < ry + 48) {
            gfx_fill_round_rect_aa(rx, ry, rec_w, 48, 6, 0xFFFFFF, th->dark ? 22 : 110);
        }
        de_draw_file_icon(rx + 8, ry + 11, 26);
        gfx_draw_text_aa(rx + 42, ry + 8,  g_rec_names[i], &g_font_ui_12, th->text);
        gfx_draw_text_aa(rx + 42, ry + 25, g_rec_files[i], &g_font_ui_12, th->text_dim);
    }

    /* Bottom user & power footer */
    int32_t fy = sy + sh - 54;
    gfx_fill_rect_alpha(sx + 1, fy, sw - 2, 1, 0xFFFFFF, th->dark ? 24 : 80);
    gfx_fill_round_rect_aa(sx + 1, fy + 1, sw - 2, 52, 12, th->dark ? 0x10141C : 0xE4ECF7, 165);
    /* Avatar circle */
    gfx_fill_circle_aa(sx + 44, fy + 27, 15, th->accent, 255);
    gfx_draw_text_aa(sx + 36, fy + 20, "AS", &g_font_ui_12, 0xFFFFFF);
    gfx_draw_text_aa(sx + 68, fy + 19, "Alex Stefan", &g_font_ui_14, th->text);

    /* Power button */
    int32_t px = sx + sw - 42;
    int32_t py = fy + 27;
    gfx_fill_circle_aa(px, py, 9, th->text, 40);
    gfx_draw_vline(px, py - 6, 6, th->text);
    gfx_draw_round_rect_aa(px - 6, py - 5, 13, 12, 6, th->text, 220);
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
            draw_window(&g_wins[id], id == top_id && !g_start_open);
        }
    }

    draw_taskbar();
    draw_start_menu();
    draw_cursor(g_mouse_x, g_mouse_y);
    gfx_present();
}

/* ---------------- Input Event Handling ---------------- */
static void handle_mouse_down(int32_t mx, int32_t my) {
    int32_t gh = (int32_t)gfx_height();
    int32_t ty = gh - TASKBAR_H;

    /* 1. Start menu hit-test */
    if (g_start_open) {
        int32_t sx, sy, sw, sh;
        get_start_rect(&sx, &sy, &sw, &sh);
        if (mx >= sx && mx < sx + sw && my >= sy && my < sy + sh) {
            /* Pinned apps */
            int32_t cell_w = (sw - 56) / 4;
            int32_t cell_h = 84;
            if (my >= sy + 102 && my < sy + 102 + 2 * cell_h && mx >= sx + 28 && mx < sx + sw - 28) {
                int col = (mx - (sx + 28)) / cell_w;
                int row = (my - (sy + 102)) / cell_h;
                int idx = row * 4 + col;
                if (idx >= 0 && idx < APP_COUNT) {
                    de_open_app((de_app_id_t)idx);
                } else if (idx == APP_COUNT) {
                    de_open_app(APP_EXPLORER);
                }
                return;
            }
            /* Recommended files */
            int32_t rec_w = (sw - 68) / 2;
            if (my >= sy + 314 && my < sy + 314 + 2 * 54) {
                for (int i = 0; i < 4; i++) {
                    int col = i % 2, row = i / 2;
                    int32_t rx = sx + 28 + col * (rec_w + 12);
                    int32_t ry = sy + 314 + row * 54;
                    if (mx >= rx && mx < rx + rec_w && my >= ry && my < ry + 48) {
                        de_open_file_in_notepad(g_rec_files[i]);
                        return;
                    }
                }
            }
            return;
        } else if (my < ty) {
            g_start_open = false;
        }
    }

    /* 2. Taskbar hit-test */
    if (my >= ty) {
        int32_t start_x = 0, search_x = 0, apps_x = 0;
        get_taskbar_layout(&start_x, &search_x, &apps_x);
        if (mx >= start_x && mx < start_x + 40) {
            g_start_open = !g_start_open;
            return;
        }
        if (mx >= search_x && mx < search_x + 136) {
            g_start_open = true;
            return;
        }
        for (int i = 0; i < APP_COUNT; i++) {
            int32_t bx = apps_x + i * 44;
            if (mx >= bx && mx < bx + 40) {
                if (g_wins[i].open && !g_wins[i].minimized && top_visible_window() == i && !g_start_open) {
                    g_wins[i].minimized = true;
                } else {
                    de_open_app((de_app_id_t)i);
                }
                return;
            }
        }
        return;
    }

    /* 3. Windows hit-test (top to bottom) */
    for (int zi = g_zcount - 1; zi >= 0; zi--) {
        int id = g_zorder[zi];
        de_window_t *w = &g_wins[id];
        if (!w->open || w->minimized) continue;
        if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) {
            bring_to_front(id);
            /* Titlebar */
            if (my < w->y + TITLEBAR_H) {
                int32_t close_x = w->x + w->w - 40;
                int32_t max_x   = close_x - 40;
                int32_t min_x   = max_x - 40;
                if (mx >= close_x) {
                    w->open = false;
                } else if (mx >= max_x) {
                    if (!w->maximized) {
                        w->saved_x = w->x; w->saved_y = w->y;
                        w->saved_w = w->w; w->saved_h = w->h;
                        w->x = 0; w->y = 0;
                        w->w = (int32_t)gfx_width();
                        w->h = (int32_t)gfx_height() - TASKBAR_H;
                        w->maximized = true;
                    } else {
                        w->x = w->saved_x; w->y = w->saved_y;
                        w->w = w->saved_w; w->h = w->saved_h;
                        w->maximized = false;
                    }
                } else if (mx >= min_x) {
                    w->minimized = true;
                } else if (!w->maximized) {
                    g_drag_win = id;
                    g_drag_ox = mx - w->x;
                    g_drag_oy = my - w->y;
                }
                return;
            }
            /* Bottom-right resize grip */
            if (!w->maximized && mx >= w->x + w->w - 16 && my >= w->y + w->h - 16) {
                g_resize_win = id;
                g_resize_ox = mx - w->w;
                g_resize_oy = my - w->h;
                return;
            }
            /* Client area */
            g_active_paint_win = id;
            de_app_click(w->id, mx - (w->x + 1), my - (w->y + TITLEBAR_H),
                         w->w - 2, w->h - TITLEBAR_H - 1, true);
            return;
        }
    }

    /* 4. Desktop icons hit-test */
    if (mx >= 16 && mx < 98 && my >= 18) {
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
        g_mouse_x += ev->dx;
        g_mouse_y += ev->dy;
        if (g_mouse_x < 0) g_mouse_x = 0;
        if (g_mouse_y < 0) g_mouse_y = 0;
        if (g_mouse_x >= (int32_t)gfx_width())  g_mouse_x = (int32_t)gfx_width() - 1;
        if (g_mouse_y >= (int32_t)gfx_height()) g_mouse_y = (int32_t)gfx_height() - 1;

        bool now_left = (ev->buttons & 0x01U) != 0;
        if (now_left && !g_mouse_left) {
            handle_mouse_down(g_mouse_x, g_mouse_y);
        } else if (!now_left && g_mouse_left) {
            if (g_active_paint_win >= 0) {
                de_window_t *w = &g_wins[g_active_paint_win];
                de_app_click(w->id, g_mouse_x - (w->x + 1), g_mouse_y - (w->y + TITLEBAR_H),
                             w->w - 2, w->h - TITLEBAR_H - 1, false);
            }
            g_drag_win = -1;
            g_resize_win = -1;
            g_active_paint_win = -1;
        } else if (now_left) {
            if (g_drag_win >= 0) {
                de_window_t *w = &g_wins[g_drag_win];
                w->x = g_mouse_x - g_drag_ox;
                w->y = g_mouse_y - g_drag_oy;
                if (w->y < 0) w->y = 0;
                if (w->y > (int32_t)gfx_height() - TASKBAR_H - TITLEBAR_H) {
                    w->y = (int32_t)gfx_height() - TASKBAR_H - TITLEBAR_H;
                }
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
    } else if (ev->type == HAL_INPUT_KEY && ev->pressed) {
        if (ev->scancode == HAL_KEY_TAB || (ev->extended && ev->scancode == HAL_KEY_SUPER)) {
            g_start_open = !g_start_open;
            return;
        }
        if (ev->scancode == HAL_KEY_ESC && g_start_open) {
            g_start_open = false;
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
