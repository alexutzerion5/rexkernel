#include <rex/de.h>
#include <rex/gfx.h>

static uint32_t g_wallpaper[HAL_FB_MAX_W * HAL_FB_MAX_H] __attribute__((aligned(64)));

const uint32_t *de_wallpaper_buffer(void) {
    return g_wallpaper;
}

static inline uint32_t clamp_u8(int32_t v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint32_t)v;
}

static inline uint32_t rgb_lerp(uint32_t c0, uint32_t c1, int32_t t256) {
    if (t256 <= 0) return c0;
    if (t256 >= 256) return c1;
    int32_t it = 256 - t256;
    uint32_t r = ((((c0 >> 16) & 0xFFU) * (uint32_t)it) + (((c1 >> 16) & 0xFFU) * (uint32_t)t256)) >> 8;
    uint32_t g = ((((c0 >> 8)  & 0xFFU) * (uint32_t)it) + (((c1 >> 8)  & 0xFFU) * (uint32_t)t256)) >> 8;
    uint32_t b = (((c0         & 0xFFU) * (uint32_t)it) + ((c1         & 0xFFU) * (uint32_t)t256)) >> 8;
    return (r << 16) | (g << 8) | b;
}

/* Smooth integer falloff 0..256 for squared distance d2 vs radius^2 r2 */
static inline int32_t smooth_blob(int64_t d2, int64_t r2) {
    if (d2 >= r2) return 0;
    int64_t u = 256 - (d2 * 256) / r2; /* 0..256 */
    /* Cubic smoothstep: u*u*(3*256 - 2*u) / 256^2 */
    int64_t s = (u * u * (768 - 2 * u)) >> 16;
    return (int32_t)s;
}

static inline uint32_t add_glow(uint32_t base, uint32_t col, int32_t weight256) {
    if (weight256 <= 0) return base;
    if (weight256 > 256) weight256 = 256;
    int32_t r = (int32_t)((base >> 16) & 0xFFU) + (((int32_t)((col >> 16) & 0xFFU) * weight256) >> 8);
    int32_t g = (int32_t)((base >> 8)  & 0xFFU) + (((int32_t)((col >> 8)  & 0xFFU) * weight256) >> 8);
    int32_t b = (int32_t)(base         & 0xFFU) + (((int32_t)(col         & 0xFFU) * weight256) >> 8);
    return (clamp_u8(r) << 16) | (clamp_u8(g) << 8) | clamp_u8(b);
}

/*
 * Procedural Windows 11 Bloom wallpaper (pure integer fixed-point, FPU-free).
 * Renders layered translucent folded silk petals with smooth highlights.
 */
void de_wallpaper_render(de_wallpaper_id_t wp, uint32_t w, uint32_t h) {
    if (w > HAL_FB_MAX_W) w = HAL_FB_MAX_W;
    if (h > HAL_FB_MAX_H) h = HAL_FB_MAX_H;

    int32_t cx = (int32_t)(w / 2U);
    int32_t cy = (int32_t)(h / 2U);

    for (uint32_t py = 0; py < h; py++) {
        uint32_t *row = &g_wallpaper[(uint64_t)py * (uint64_t)w];
        int32_t dy = (int32_t)py - cy;
        int32_t y_t = (h > 1) ? (int32_t)((py * 256U) / (h - 1U)) : 0;

        for (uint32_t px = 0; px < w; px++) {
            int32_t dx = (int32_t)px - cx;
            int32_t x_t = (w > 1) ? (int32_t)((px * 256U) / (w - 1U)) : 0;
            uint32_t col;

            if (wp == WP_BLOOM_BLUE) {
                /* Rich midnight navy backdrop gradient */
                col = rgb_lerp(0x030B1E, 0x081A3D, (y_t * 2 + x_t) / 3);

                /* Petal 1: Large left-sweeping deep sapphire fold */
                int64_t p1x = (int64_t)(dx + 140) * 5 / 7;
                int64_t p1y = (int64_t)(dy + 30)  * 6 / 5;
                int32_t b1  = smooth_blob(p1x * p1x + p1y * p1y, 330LL * 330LL);
                col = rgb_lerp(col, 0x0F3894, (b1 * 210) >> 8);

                /* Petal 2: Upper-right curved royal blue silk */
                int64_t u2 = (int64_t)(dx - 95) * 6 + (int64_t)(dy + 80) * 4;
                int64_t v2 = -(int64_t)(dx - 95) * 4 + (int64_t)(dy + 80) * 6;
                int64_t d2 = (u2 * u2) / 96 + (v2 * v2) / 36;
                int32_t b2 = smooth_blob(d2, 260LL * 260LL);
                col = rgb_lerp(col, 0x1A62E0, (b2 * 225) >> 8);

                /* Petal 3: Lower-right sweeping azure bloom */
                int64_t u3 = (int64_t)(dx - 135) * 7 - (int64_t)(dy - 75) * 3;
                int64_t v3 = (int64_t)(dx - 135) * 3 + (int64_t)(dy - 75) * 7;
                int64_t d3 = (u3 * u3) / 110 + (v3 * v3) / 42;
                int32_t b3 = smooth_blob(d3, 250LL * 250LL);
                col = rgb_lerp(col, 0x2684F7, (b3 * 210) >> 8);

                /* Petal 4: Center-top luminous cyan-blue folded crest */
                int64_t u4 = (int64_t)(dx - 15) * 8 - (int64_t)(dy + 45) * 3;
                int64_t v4 = (int64_t)(dx - 15) * 3 + (int64_t)(dy + 45) * 8;
                int64_t d4 = (u4 * u4) / 88 + (v4 * v4) / 32;
                int32_t b4 = smooth_blob(d4, 210LL * 210LL);
                col = rgb_lerp(col, 0x52B6FF, (b4 * 195) >> 8);

                /* Petal 5: Crisp ice-blue inner specular fold */
                int64_t u5 = (int64_t)(dx + 45) * 7 + (int64_t)(dy - 35) * 4;
                int64_t v5 = -(int64_t)(dx + 45) * 4 + (int64_t)(dy - 35) * 7;
                int64_t d5 = (u5 * u5) / 80 + (v5 * v5) / 22;
                int32_t b5 = smooth_blob(d5, 175LL * 175LL);
                col = add_glow(col, 0x5AC8FF, (b5 * 140) >> 8);

                /* Deep velvet core shadow for 3D folded depth */
                int64_t dc = (int64_t)(dx - 20) * (dx - 20) + (int64_t)(dy - 10) * (dy - 10) * 2;
                int32_t bc = smooth_blob(dc, 125LL * 125LL);
                col = rgb_lerp(col, 0x0B2366, (bc * 145) >> 8);
            } else if (wp == WP_MIDNIGHT_SLATE) {
                col = rgb_lerp(0x0B0F17, 0x162233, (x_t + y_t) / 2);
                int64_t d1 = (int64_t)(dx + 180) * (dx + 180) / 2 + (int64_t)(dy + 60) * (dy + 60);
                int32_t b1 = smooth_blob(d1, 290LL * 290LL);
                col = add_glow(col, 0x1C4E78, (b1 * 180) >> 8);

                int64_t d2 = (int64_t)(dx - 170) * (dx - 170) / 2 + (int64_t)(dy - 50) * (dy - 50);
                int32_t b2 = smooth_blob(d2, 270LL * 270LL);
                col = add_glow(col, 0x12666B, (b2 * 165) >> 8);
            } else {
                /* WP_WARM_SUNSET */
                col = rgb_lerp(0x180C24, 0x351733, y_t);
                int64_t d1 = (int64_t)(dx + 110) * (dx + 110) / 2 + (int64_t)(dy + 40) * (dy + 40);
                int32_t b1 = smooth_blob(d1, 310LL * 310LL);
                col = rgb_lerp(col, 0xB8325A, (b1 * 200) >> 8);

                int64_t d2 = (int64_t)(dx - 100) * (dx - 100) / 2 + (int64_t)(dy - 30) * (dy - 30);
                int32_t b2 = smooth_blob(d2, 260LL * 260LL);
                col = add_glow(col, 0xF28C38, (b2 * 175) >> 8);

                int64_t d3 = (int64_t)dx * dx + (int64_t)(dy + 80) * (dy + 80) * 2;
                int32_t b3 = smooth_blob(d3, 210LL * 210LL);
                col = add_glow(col, 0xFF6B8B, (b3 * 120) >> 8);
            }

            row[px] = col;
        }
    }
}

/* ---------------- Crisp Multi-Color Vector App Icons ---------------- */

void de_draw_start_icon(int32_t x, int32_t y, int32_t size) {
    int32_t gap = (size >= 20) ? 2 : 1;
    int32_t cell = (size - gap) / 2;
    int32_t r = (cell >= 8) ? 2 : 1;
    gfx_fill_round_rect_aa(x,            y,            cell, cell, r, 0x60CDFF, 255);
    gfx_fill_round_rect_aa(x + cell+gap, y,            cell, cell, r, 0x43B4F5, 255);
    gfx_fill_round_rect_aa(x,            y + cell+gap, cell, cell, r, 0x269AE8, 255);
    gfx_fill_round_rect_aa(x + cell+gap, y + cell+gap, cell, cell, r, 0x0078D4, 255);
}

void de_draw_folder_icon(int32_t x, int32_t y, int32_t size) {
    int32_t tab_w = (size * 44) / 100;
    int32_t tab_h = (size * 22) / 100;
    int32_t body_y = y + tab_h - 2;
    int32_t body_h = size - tab_h - 2;
    int32_t r = (size >= 24) ? 4 : 2;
    /* Back tab */
    gfx_fill_round_rect_aa(x + 1, y + 2, tab_w, tab_h + 4, 2, 0xD99216, 255);
    gfx_fill_round_rect_aa(x + 1, body_y, size - 2, body_h, r, 0xE8A825, 255);
    /* Front golden flap */
    gfx_fill_round_rect_aa(x + 1, body_y + 3, size - 2, body_h - 3, r, 0xFFD452, 255);
    gfx_fill_rect_alpha(x + 3, body_y + 4, size - 6, 2, 0xFFF2B2, 180);
}

void de_draw_file_icon(int32_t x, int32_t y, int32_t size) {
    int32_t w = (size * 76) / 100;
    int32_t ox = x + (size - w) / 2;
    int32_t r = (size >= 24) ? 3 : 2;
    gfx_fill_round_rect_aa(ox, y + 1, w, size - 2, r, 0xEBF3FA, 255);
    gfx_fill_round_rect_aa(ox, y + 1, w, (size * 24) / 100, r, 0x2EA3F2, 255);
    int32_t ly = y + (size * 40) / 100;
    for (int i = 0; i < 3; i++) {
        int32_t lw = (i == 2) ? (w * 55) / 100 : (w * 72) / 100;
        gfx_fill_rect(ox + (w * 14) / 100, ly + i * (size / 6), lw, 2, 0x8AA4BE);
    }
}

void de_draw_thispc_icon(int32_t x, int32_t y, int32_t size) {
    int32_t mon_h = (size * 68) / 100;
    int32_t r = (size >= 24) ? 4 : 2;
    /* Monitor bezel */
    gfx_fill_round_rect_aa(x + 1, y + 2, size - 2, mon_h, r, 0x3A4556, 255);
    /* Screen */
    gfx_fill_round_rect_aa(x + 3, y + 4, size - 6, mon_h - 4, r - 1, 0x1D8CF8, 255);
    gfx_fill_rect_alpha(x + 5, y + 6, (size - 10) / 2, (mon_h - 8) / 2, 0x80D8FF, 150);
    /* Stand */
    int32_t sw = size / 4;
    gfx_fill_rect(x + (size - sw) / 2, y + 2 + mon_h, sw, size / 7, 0x8E9BAE);
    gfx_fill_round_rect_aa(x + size / 4, y + size - 4, size / 2, 3, 1, 0xB8C4D4, 255);
}

void de_draw_app_icon(de_app_id_t app, int32_t x, int32_t y, int32_t size) {
    int32_t r = (size >= 24) ? 6 : 4;
    switch (app) {
    case APP_EXPLORER:
        de_draw_folder_icon(x, y, size);
        break;
    case APP_NOTEPAD:
        de_draw_file_icon(x, y, size);
        break;
    case APP_CALCULATOR: {
        gfx_fill_round_rect_aa(x + 2, y + 1, size - 4, size - 2, r, 0x2B3A4E, 255);
        gfx_draw_round_rect_aa(x + 2, y + 1, size - 4, size - 2, r, 0x5A7394, 180);
        /* Screen */
        int32_t sh = (size * 26) / 100;
        gfx_fill_round_rect_aa(x + 5, y + 4, size - 10, sh, 2, 0x7ED4FF, 255);
        /* Keypad dots */
        int32_t ky = y + 6 + sh;
        int32_t kw = (size - 12) / 3;
        int32_t kh = (size - 10 - sh) / 2;
        if (kw < 3) kw = 3;
        if (kh < 3) kh = 3;
        for (int row = 0; row < 2; row++) {
            for (int col = 0; col < 3; col++) {
                uint32_t bc = (row == 1 && col == 2) ? 0x38A3FF : 0xB9CBE0;
                gfx_fill_round_rect_aa(x + 5 + col * (kw + 1), ky + row * (kh + 1), kw - 1, kh - 1, 1, bc, 255);
            }
        }
        break;
    }
    case APP_TASKMGR: {
        gfx_fill_round_rect_aa(x + 1, y + 2, size - 2, size - 4, r, 0x162432, 255);
        gfx_draw_round_rect_aa(x + 1, y + 2, size - 2, size - 4, r, 0x2EC98A, 210);
        /* Emerald pulse waveform */
        int32_t mid = y + size / 2 + 1;
        gfx_draw_line_aa(x + 4, mid, x + size / 3, mid, 0x34E89E);
        gfx_draw_line_aa(x + size / 3, mid, x + size / 2, y + size / 4, 0x34E89E);
        gfx_draw_line_aa(x + size / 2, y + size / 4, x + (size * 2) / 3, y + (size * 3) / 4, 0x34E89E);
        gfx_draw_line_aa(x + (size * 2) / 3, y + (size * 3) / 4, x + size - 4, mid, 0x34E89E);
        break;
    }
    case APP_TERMINAL: {
        gfx_fill_round_rect_aa(x + 1, y + 2, size - 2, size - 4, r, 0x1A1D24, 255);
        gfx_fill_round_rect_aa(x + 1, y + 2, size - 2, size / 4 + 1, 3, 0x343B48, 255);
        gfx_draw_round_rect_aa(x + 1, y + 2, size - 2, size - 4, r, 0x5A6475, 180);
        /* >_ prompt */
        int32_t py = y + size / 2 + 2;
        gfx_draw_line_aa(x + 6, py - 4, x + 11, py, 0x60CDFF);
        gfx_draw_line_aa(x + 11, py, x + 6, py + 4, 0x60CDFF);
        gfx_fill_rect(x + 13, py + 3, size / 4 + 1, 2, 0xE6EDF5);
        break;
    }
    case APP_PAINT: {
        /* Artist palette */
        gfx_fill_circle_aa(x + size / 2, y + size / 2, size / 2 - 2, 0xF0C987, 255);
        gfx_fill_circle_aa(x + size / 3, y + size / 3, size / 8 + 1, 0xFF5252, 255);
        gfx_fill_circle_aa(x + (size * 2) / 3, y + size / 3, size / 8 + 1, 0x40C4FF, 255);
        gfx_fill_circle_aa(x + size / 3, y + (size * 2) / 3, size / 8 + 1, 0x69F0AE, 255);
        gfx_fill_circle_aa(x + (size * 2) / 3, y + (size * 2) / 3, size / 8 + 1, 0xFFD740, 255);
        break;
    }
    case APP_SETTINGS: {
        /* Metallic gear */
        int32_t cx = x + size / 2;
        int32_t cy = y + size / 2;
        int32_t rad = size / 2 - 3;
        gfx_fill_rect(cx - 2, y + 1, 4, size - 2, 0x8BA0B8);
        gfx_fill_rect(x + 1, cy - 2, size - 2, 4, 0x8BA0B8);
        gfx_fill_circle_aa(cx, cy, rad, 0x9EB3CA, 255);
        gfx_fill_circle_aa(cx, cy, rad / 2, 0x1E2633, 255);
        gfx_fill_circle_aa(cx, cy, rad / 4 + 1, 0x60CDFF, 255);
        break;
    }
    default:
        break;
    }
}

void de_draw_tray_icons(int32_t x, int32_t y, uint32_t color) {
    /* Wi-Fi signal bars */
    gfx_fill_rect(x,      y + 8, 2, 4, color);
    gfx_fill_rect(x + 4,  y + 5, 2, 7, color);
    gfx_fill_rect(x + 8,  y + 2, 2, 10, color);
    /* Speaker icon */
    gfx_fill_rect(x + 18, y + 4, 3, 5, color);
    gfx_fill_rect(x + 21, y + 2, 2, 9, color);
    gfx_draw_vline(x + 25, y + 4, 5, color);
    /* Battery icon */
    gfx_draw_rect(x + 33, y + 3, 15, 8, color);
    gfx_fill_rect(x + 35, y + 5, 10, 4, 0x4CD964);
    gfx_fill_rect(x + 48, y + 5, 2, 4, color);
}
