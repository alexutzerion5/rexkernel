#include <rex/gfx.h>

static uint32_t   g_backbuf[HAL_FB_MAX_W * HAL_FB_MAX_H] __attribute__((aligned(64)));
static uint32_t   g_w = 0;
static uint32_t   g_h = 0;
static bool       g_hw = false;
static gfx_rect_t g_clip;

bool gfx_init(uint32_t width, uint32_t height) {
    hal_fb_info_t info;
    if (!hal_fb_init(width, height, &info)) {
        return false;
    }
    g_w  = info.width;
    g_h  = info.height;
    g_hw = info.is_hardware;
    gfx_reset_clip();
    return true;
}

uint32_t  gfx_width(void)       { return g_w; }
uint32_t  gfx_height(void)      { return g_h; }
bool      gfx_is_hardware(void) { return g_hw; }
uint32_t *gfx_backbuffer(void)  { return g_backbuf; }

void gfx_present(void) {
    hal_fb_present(g_backbuf, g_w, g_h);
}

void gfx_set_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int32_t)g_w) w = (int32_t)g_w - x;
    if (y + h > (int32_t)g_h) h = (int32_t)g_h - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    g_clip.x = x;
    g_clip.y = y;
    g_clip.w = w;
    g_clip.h = h;
}

void gfx_reset_clip(void) {
    g_clip.x = 0;
    g_clip.y = 0;
    g_clip.w = (int32_t)g_w;
    g_clip.h = (int32_t)g_h;
}

static inline uint32_t blend_rgb(uint32_t dst, uint32_t src, uint8_t a) {
    uint32_t ia = 255U - a;
    uint32_t sr = (src >> 16) & 0xFFU, sg = (src >> 8) & 0xFFU, sb = src & 0xFFU;
    uint32_t dr = (dst >> 16) & 0xFFU, dg = (dst >> 8) & 0xFFU, db = dst & 0xFFU;
    uint32_t r  = (sr * a + dr * ia) >> 8;
    uint32_t g  = (sg * a + dg * ia) >> 8;
    uint32_t b  = (sb * a + db * ia) >> 8;
    return (r << 16) | (g << 8) | b;
}

void gfx_clear(uint32_t color) {
    uint64_t pair = ((uint64_t)color << 32) | (uint64_t)color;
    uint64_t *dst = (uint64_t *)g_backbuf;
    size_t qwords = ((size_t)g_w * (size_t)g_h) / 2UL;
    for (size_t i = 0; i < qwords; i++) {
        dst[i] = pair;
    }
}

void gfx_put_pixel(int32_t x, int32_t y, uint32_t color) {
    if (x < g_clip.x || x >= g_clip.x + g_clip.w ||
        y < g_clip.y || y >= g_clip.y + g_clip.h) {
        return;
    }
    g_backbuf[(uint32_t)y * g_w + (uint32_t)x] = color;
}

void gfx_blend_pixel(int32_t x, int32_t y, uint32_t color, uint8_t alpha) {
    if (x < g_clip.x || x >= g_clip.x + g_clip.w ||
        y < g_clip.y || y >= g_clip.y + g_clip.h) {
        return;
    }
    uint32_t *p = &g_backbuf[(uint32_t)y * g_w + (uint32_t)x];
    *p = blend_rgb(*p, color, alpha);
}

void gfx_draw_hline(int32_t x, int32_t y, int32_t len, uint32_t color) {
    if (len <= 0 || y < g_clip.y || y >= g_clip.y + g_clip.h) return;
    int32_t x0 = x;
    int32_t x1 = x + len;
    if (x0 < g_clip.x) x0 = g_clip.x;
    if (x1 > g_clip.x + g_clip.w) x1 = g_clip.x + g_clip.w;
    if (x0 >= x1) return;
    uint32_t *row = &g_backbuf[(uint32_t)y * g_w];
    for (int32_t px = x0; px < x1; px++) {
        row[px] = color;
    }
}

void gfx_draw_vline(int32_t x, int32_t y, int32_t len, uint32_t color) {
    if (len <= 0 || x < g_clip.x || x >= g_clip.x + g_clip.w) return;
    int32_t y0 = y;
    int32_t y1 = y + len;
    if (y0 < g_clip.y) y0 = g_clip.y;
    if (y1 > g_clip.y + g_clip.h) y1 = g_clip.y + g_clip.h;
    for (int32_t py = y0; py < y1; py++) {
        g_backbuf[(uint32_t)py * g_w + (uint32_t)x] = color;
    }
}

void gfx_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color) {
    int32_t dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;

    for (;;) {
        gfx_put_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    int32_t x0 = (x < g_clip.x) ? g_clip.x : x;
    int32_t y0 = (y < g_clip.y) ? g_clip.y : y;
    int32_t x1 = (x + w > g_clip.x + g_clip.w) ? (g_clip.x + g_clip.w) : (x + w);
    int32_t y1 = (y + h > g_clip.y + g_clip.h) ? (g_clip.y + g_clip.h) : (y + h);
    if (x0 >= x1 || y0 >= y1) return;

    for (int32_t py = y0; py < y1; py++) {
        uint32_t *row = &g_backbuf[(uint32_t)py * g_w];
        for (int32_t px = x0; px < x1; px++) {
            row[px] = color;
        }
    }
}

void gfx_fill_rect_alpha(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0) return;
    int32_t x0 = (x < g_clip.x) ? g_clip.x : x;
    int32_t y0 = (y < g_clip.y) ? g_clip.y : y;
    int32_t x1 = (x + w > g_clip.x + g_clip.w) ? (g_clip.x + g_clip.w) : (x + w);
    int32_t y1 = (y + h > g_clip.y + g_clip.h) ? (g_clip.y + g_clip.h) : (y + h);
    if (x0 >= x1 || y0 >= y1) return;

    for (int32_t py = y0; py < y1; py++) {
        uint32_t *row = &g_backbuf[(uint32_t)py * g_w];
        for (int32_t px = x0; px < x1; px++) {
            row[px] = blend_rgb(row[px], color, alpha);
        }
    }
}

void gfx_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    gfx_draw_hline(x, y, w, color);
    gfx_draw_hline(x, y + h - 1, w, color);
    gfx_draw_vline(x, y, h, color);
    gfx_draw_vline(x + w - 1, y, h, color);
}

static inline int32_t corner_inset(int32_t r, int32_t dy) {
    /* Small crisp integer corner inset for r in 1..6 */
    if (r <= 0 || dy >= r) return 0;
    int32_t dist = r - dy;
    int32_t r2 = r * r;
    int32_t d2 = dist * dist;
    int32_t x = 0;
    while ((x + 1) * (x + 1) + d2 <= r2) x++;
    int32_t inset = r - x;
    return (inset > 0) ? inset : 0;
}

void gfx_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { gfx_fill_rect(x, y, w, h, color); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    for (int32_t row = 0; row < h; row++) {
        int32_t inset = 0;
        if (row < r) {
            inset = corner_inset(r, row);
        } else if (row >= h - r) {
            inset = corner_inset(r, h - 1 - row);
        }
        gfx_draw_hline(x + inset, y + row, w - 2 * inset, color);
    }
}

void gfx_draw_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { gfx_draw_rect(x, y, w, h, color); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    for (int32_t row = 0; row < h; row++) {
        int32_t inset = 0;
        if (row < r) {
            inset = corner_inset(r, row);
        } else if (row >= h - r) {
            inset = corner_inset(r, h - 1 - row);
        }
        if (row == 0 || row == h - 1) {
            gfx_draw_hline(x + inset, y + row, w - 2 * inset, color);
        } else {
            gfx_put_pixel(x + inset, y + row, color);
            gfx_put_pixel(x + w - 1 - inset, y + row, color);
        }
    }
}

void gfx_draw_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t spread) {
    if (spread <= 0) return;
    for (int32_t i = spread; i >= 1; i--) {
        uint8_t alpha = (uint8_t)(28 - (i * 22) / (spread + 1));
        gfx_fill_rect_alpha(x - i + 2, y - i + 4, w + 2 * i, h + 2 * i, 0x000000, alpha);
    }
}

void gfx_draw_char(int32_t x, int32_t y, char c, uint32_t fg) {
    if (c < 0x20 || c > 0x7E) return;
    const uint8_t *glyph = g_rex_font8x16[(unsigned char)c - 0x20];
    for (int32_t row = 0; row < GFX_FONT_H; row++) {
        uint8_t bits = glyph[row];
        if (!bits) continue;
        int32_t py = y + row;
        if (py < g_clip.y || py >= g_clip.y + g_clip.h) continue;
        uint32_t *dst = &g_backbuf[(uint32_t)py * g_w];
        for (int32_t col = 0; col < GFX_FONT_W; col++) {
            if (bits & (0x80U >> col)) {
                int32_t px = x + col;
                if (px >= g_clip.x && px < g_clip.x + g_clip.w) {
                    dst[px] = fg;
                }
            }
        }
    }
}

void gfx_draw_text(int32_t x, int32_t y, const char *s, uint32_t fg) {
    if (!s) return;
    int32_t cx = x;
    while (*s) {
        if (*s == '\n') {
            cx = x;
            y += GFX_FONT_H;
        } else {
            gfx_draw_char(cx, y, *s, fg);
            cx += GFX_FONT_W;
        }
        s++;
    }
}

void gfx_draw_text_clipped(int32_t x, int32_t y, int32_t max_px, const char *s, uint32_t fg) {
    if (!s || max_px < GFX_FONT_W) return;
    int32_t cx = x;
    int32_t limit = x + max_px - GFX_FONT_W;
    while (*s && *s != '\n' && cx <= limit) {
        gfx_draw_char(cx, y, *s, fg);
        cx += GFX_FONT_W;
        s++;
    }
}

void gfx_draw_sparkline(int32_t x, int32_t y, int32_t w, int32_t h,
                        const uint32_t *values, size_t count,
                        uint32_t line_color, uint32_t grid_color) {
    if (w < 16 || h < 16 || !values || count < 2) return;

    /* Subtle horizontal guide lines */
    for (int i = 1; i <= 3; i++) {
        gfx_draw_hline(x, y + (h * i) / 4, w, grid_color);
    }

    uint32_t max_v = 1;
    uint32_t min_v = values[0];
    for (size_t i = 0; i < count; i++) {
        if (values[i] > max_v) max_v = values[i];
        if (values[i] < min_v) min_v = values[i];
    }
    uint32_t span = (max_v > min_v) ? (max_v - min_v) : 1;

    int32_t prev_px = x;
    int32_t prev_py = y + h - 4 - (int32_t)(((uint64_t)(values[0] - min_v) * (uint64_t)(h - 8)) / span);

    for (size_t i = 1; i < count; i++) {
        int32_t px = x + (int32_t)((i * (size_t)(w - 1)) / (count - 1));
        int32_t py = y + h - 4 - (int32_t)(((uint64_t)(values[i] - min_v) * (uint64_t)(h - 8)) / span);
        gfx_draw_line(prev_px, prev_py, px, py, line_color);
        gfx_draw_line(prev_px, prev_py + 1, px, py + 1, line_color);
        prev_px = px;
        prev_py = py;
    }
}

uint64_t gfx_checksum_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    uint64_t hash = 14695981039346656037ULL;
    for (int32_t py = y; py < y + h && py < (int32_t)g_h; py++) {
        if (py < 0) continue;
        const uint32_t *row = &g_backbuf[(uint32_t)py * g_w];
        for (int32_t px = x; px < x + w && px < (int32_t)g_w; px++) {
            if (px < 0) continue;
            hash ^= (uint64_t)row[px];
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

size_t gfx_count_nonbg_pixels(uint32_t bg_color) {
    size_t n = (size_t)g_w * (size_t)g_h;
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (g_backbuf[i] != bg_color) cnt++;
    }
    return cnt;
}
