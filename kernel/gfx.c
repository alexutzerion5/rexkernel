#include <rex/gfx.h>

static uint32_t   g_backbuf[HAL_FB_MAX_W * HAL_FB_MAX_H] __attribute__((aligned(64)));
static uint32_t   g_blur_tmp[HAL_FB_MAX_W] __attribute__((aligned(64)));
static uint32_t   g_w = 0;
static uint32_t   g_h = 0;
static uint64_t   g_pitch_px = 0;
static uint32_t   g_scale_x100 = 100U;
static bool       g_hw = false;
static gfx_rect_t g_clip;

static const hal_display_profile_t g_display_profiles[] = {
    { "WXGA (QEMU Live)",  1280U,  800U, 100U, 1280ULL  * 800ULL  * 4ULL },
    { "Full HD 1080p",     1920U, 1080U, 100U, 1920ULL  * 1080ULL * 4ULL },
    { "4K UHD (2160p)",    3840U, 2160U, 200U, 3840ULL  * 2160ULL * 4ULL },
    { "8K UHD (4320p)",    7680U, 4320U, 400U, 7680ULL  * 4320ULL * 4ULL },
    { "16K UHD (8640p)",  15360U, 8640U, 800U, 15360ULL * 8640ULL * 4ULL },
};

bool gfx_init(uint32_t width, uint32_t height) {
    hal_fb_info_t info;
    if (!hal_fb_init(width, height, &info)) {
        return false;
    }
    g_w          = info.width;
    g_h          = info.height;
    g_pitch_px   = (uint64_t)info.width;
    g_scale_x100 = info.scale_x100;
    g_hw         = info.is_hardware;
    gfx_reset_clip();
    return true;
}

uint32_t  gfx_width(void)       { return g_w; }
uint32_t  gfx_height(void)      { return g_h; }
uint64_t  gfx_pitch_bytes(void) { return g_pitch_px * 4ULL; }
uint64_t  gfx_frame_bytes(void) { return g_pitch_px * 4ULL * (uint64_t)g_h; }
bool      gfx_is_hardware(void) { return g_hw; }
uint32_t *gfx_backbuffer(void)  { return g_backbuf; }

void gfx_set_scale(uint32_t scale_x100) {
    if (scale_x100 < 50U) scale_x100 = 50U;
    if (scale_x100 > 800U) scale_x100 = 800U;
    g_scale_x100 = scale_x100;
}

uint32_t gfx_scale(void) {
    return g_scale_x100;
}

int32_t gfx_dp(int32_t px) {
    int64_t scaled = ((int64_t)px * (int64_t)g_scale_x100 + (px >= 0 ? 50 : -50)) / 100;
    return (int32_t)scaled;
}

bool gfx_validate_geometry(uint32_t w, uint32_t h,
                           uint64_t *out_pitch, uint64_t *out_bytes,
                           uint32_t *out_scale) {
    if (w == 0 || h == 0 || w > HAL_FB_ARCH_MAX_W || h > HAL_FB_ARCH_MAX_H) {
        return false;
    }
    uint64_t pitch = (uint64_t)w * 4ULL;
    uint64_t bytes = pitch * (uint64_t)h;
    if (out_pitch) *out_pitch = pitch;
    if (out_bytes) *out_bytes = bytes;
    if (out_scale) *out_scale = hal_fb_recommended_scale(w, h);
    return true;
}

size_t gfx_get_display_profiles(const hal_display_profile_t **out_profiles) {
    if (out_profiles) *out_profiles = g_display_profiles;
    return sizeof(g_display_profiles) / sizeof(g_display_profiles[0]);
}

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
    if (a == 255U) return src;
    if (a == 0U)   return dst;
    uint32_t ia = 255U - a;
    uint32_t sr = (src >> 16) & 0xFFU, sg = (src >> 8) & 0xFFU, sb = src & 0xFFU;
    uint32_t dr = (dst >> 16) & 0xFFU, dg = (dst >> 8) & 0xFFU, db = dst & 0xFFU;
    uint32_t r  = (sr * a + dr * ia + 127U) / 255U;
    uint32_t g  = (sg * a + dg * ia + 127U) / 255U;
    uint32_t b  = (sb * a + db * ia + 127U) / 255U;
    return (r << 16) | (g << 8) | b;
}

void gfx_clear(uint32_t color) {
    uint64_t pair = ((uint64_t)color << 32) | (uint64_t)color;
    uint64_t *dst = (uint64_t *)g_backbuf;
    size_t qwords = (size_t)((g_pitch_px * (uint64_t)g_h) / 2ULL);
    for (size_t i = 0; i < qwords; i++) {
        dst[i] = pair;
    }
}

void gfx_blit_buffer(const uint32_t *src, uint32_t width, uint32_t height) {
    if (!src) return;
    uint32_t w = (width < g_w) ? width : g_w;
    uint32_t h = (height < g_h) ? height : g_h;
    if (w == g_w && width == g_w) {
        size_t qwords = (size_t)(((uint64_t)w * (uint64_t)h) / 2ULL);
        const uint64_t *s64 = (const uint64_t *)src;
        uint64_t       *d64 = (uint64_t *)g_backbuf;
        for (size_t i = 0; i < qwords; i++) {
            d64[i] = s64[i];
        }
    } else {
        for (uint32_t y = 0; y < h; y++) {
            kmemcpy(&g_backbuf[(uint64_t)y * g_pitch_px],
                    &src[(uint64_t)y * (uint64_t)width],
                    (size_t)w * 4UL);
        }
    }
}

void gfx_put_pixel(int32_t x, int32_t y, uint32_t color) {
    if (x < g_clip.x || x >= g_clip.x + g_clip.w ||
        y < g_clip.y || y >= g_clip.y + g_clip.h) {
        return;
    }
    g_backbuf[(uint64_t)(uint32_t)y * g_pitch_px + (uint64_t)(uint32_t)x] = color;
}

void gfx_blend_pixel(int32_t x, int32_t y, uint32_t color, uint8_t alpha) {
    if (alpha == 0 || x < g_clip.x || x >= g_clip.x + g_clip.w ||
        y < g_clip.y || y >= g_clip.y + g_clip.h) {
        return;
    }
    uint32_t *p = &g_backbuf[(uint64_t)(uint32_t)y * g_pitch_px + (uint64_t)(uint32_t)x];
    *p = blend_rgb(*p, color, alpha);
}

void gfx_draw_hline(int32_t x, int32_t y, int32_t len, uint32_t color) {
    if (len <= 0 || y < g_clip.y || y >= g_clip.y + g_clip.h) return;
    int32_t x0 = x;
    int32_t x1 = x + len;
    if (x0 < g_clip.x) x0 = g_clip.x;
    if (x1 > g_clip.x + g_clip.w) x1 = g_clip.x + g_clip.w;
    if (x0 >= x1) return;
    uint32_t *row = &g_backbuf[(uint64_t)(uint32_t)y * g_pitch_px];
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
    if (y0 >= y1) return;
    for (int32_t py = y0; py < y1; py++) {
        g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px + (uint64_t)(uint32_t)x] = color;
    }
}

void gfx_draw_line_aa(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color) {
    int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 >= y0) ? (y1 - y0) : (y0 - y1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx - dy;
    for (;;) {
        gfx_put_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx)  { err += dx; y0 += sy; }
    }
}

void gfx_draw_thick_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t radius, uint32_t color) {
    int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 >= y0) ? (y1 - y0) : (y0 - y1);
    int32_t steps = (dx > dy) ? dx : dy;
    if (steps <= 0) {
        gfx_fill_circle_aa(x0, y0, radius, color, 255);
        return;
    }
    for (int32_t i = 0; i <= steps; i++) {
        int32_t px = x0 + (int32_t)(((int64_t)(x1 - x0) * i) / steps);
        int32_t py = y0 + (int32_t)(((int64_t)(y1 - y0) * i) / steps);
        gfx_fill_circle_aa(px, py, radius, color, 255);
    }
}

void gfx_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    int32_t x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < g_clip.x) x0 = g_clip.x;
    if (y0 < g_clip.y) y0 = g_clip.y;
    if (x1 > g_clip.x + g_clip.w) x1 = g_clip.x + g_clip.w;
    if (y1 > g_clip.y + g_clip.h) y1 = g_clip.y + g_clip.h;
    if (x0 >= x1 || y0 >= y1) return;

    for (int32_t py = y0; py < y1; py++) {
        uint32_t *row = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
        for (int32_t px = x0; px < x1; px++) {
            row[px] = color;
        }
    }
}

void gfx_fill_rect_alpha(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (alpha == 255) {
        gfx_fill_rect(x, y, w, h, color);
        return;
    }
    int32_t x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < g_clip.x) x0 = g_clip.x;
    if (y0 < g_clip.y) y0 = g_clip.y;
    if (x1 > g_clip.x + g_clip.w) x1 = g_clip.x + g_clip.w;
    if (y1 > g_clip.y + g_clip.h) y1 = g_clip.y + g_clip.h;
    if (x0 >= x1 || y0 >= y1) return;

    for (int32_t py = y0; py < y1; py++) {
        uint32_t *row = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
        for (int32_t px = x0; px < x1; px++) {
            row[px] = blend_rgb(row[px], color, alpha);
        }
    }
}

void gfx_fill_rect_vgrad(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t top_color, uint32_t bot_color) {
    if (w <= 0 || h <= 0) return;
    uint32_t tr = (top_color >> 16) & 0xFFU, tg = (top_color >> 8) & 0xFFU, tb = top_color & 0xFFU;
    uint32_t br = (bot_color >> 16) & 0xFFU, bg = (bot_color >> 8) & 0xFFU, bb = bot_color & 0xFFU;
    for (int32_t row = 0; row < h; row++) {
        uint32_t t = (h > 1) ? (uint32_t)((row * 255) / (h - 1)) : 0;
        uint32_t r = (tr * (255U - t) + br * t) / 255U;
        uint32_t g = (tg * (255U - t) + bg * t) / 255U;
        uint32_t b = (tb * (255U - t) + bb * t) / 255U;
        gfx_draw_hline(x, y + row, w, (r << 16) | (g << 8) | b);
    }
}

void gfx_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    gfx_draw_hline(x, y, w, color);
    gfx_draw_hline(x, y + h - 1, w, color);
    gfx_draw_vline(x, y, h, color);
    gfx_draw_vline(x + w - 1, y, h, color);
}

/* Fast integer sqrt for smooth anti-aliased corner/circle coverage */
static uint32_t isqrt_u32(uint32_t n) {
    uint32_t x = n;
    uint32_t y = (x + 1U) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return x;
}

/* Fixed-point 4x4 subpixel coverage for anti-aliased rounded corners (scale=16) */
static uint8_t corner_coverage(int32_t dx, int32_t dy, int32_t r) {
    /* dx, dy are distances from circle center in pixels (>=0) */
    uint32_t r16 = (uint32_t)r * 16U;
    uint32_t d16 = isqrt_u32(((uint32_t)dx * 16U + 8U) * ((uint32_t)dx * 16U + 8U) +
                             ((uint32_t)dy * 16U + 8U) * ((uint32_t)dy * 16U + 8U));
    if (d16 + 8U <= r16) return 255U;
    if (d16 >= r16 + 8U) return 0U;
    return (uint8_t)(((r16 + 8U - d16) * 255U) / 16U);
}

void gfx_fill_round_rect_aa(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (r <= 0) {
        gfx_fill_rect_alpha(x, y, w, h, color, alpha);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    /* Middle band (full width, no corner math) */
    if (h > 2 * r) {
        gfx_fill_rect_alpha(x, y + r, w, h - 2 * r, color, alpha);
    }
    /* Top and bottom center spans */
    if (w > 2 * r) {
        gfx_fill_rect_alpha(x + r, y, w - 2 * r, r, color, alpha);
        gfx_fill_rect_alpha(x + r, y + h - r, w - 2 * r, r, color, alpha);
    }
    /* Four anti-aliased corner quadrants */
    for (int32_t cy = 0; cy < r; cy++) {
        int32_t dy = r - 1 - cy;
        for (int32_t cx = 0; cx < r; cx++) {
            int32_t dx = r - 1 - cx;
            uint8_t cov = corner_coverage(dx, dy, r);
            if (cov == 0) continue;
            uint8_t a = (uint8_t)(((uint32_t)cov * (uint32_t)alpha + 127U) / 255U);
            if (a == 0) continue;
            gfx_blend_pixel(x + cx,         y + cy,         color, a);
            gfx_blend_pixel(x + w - 1 - cx, y + cy,         color, a);
            gfx_blend_pixel(x + cx,         y + h - 1 - cy, color, a);
            gfx_blend_pixel(x + w - 1 - cx, y + h - 1 - cy, color, a);
        }
    }
}

void gfx_draw_round_rect_aa(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (r <= 0) {
        gfx_fill_rect_alpha(x, y, w, 1, color, alpha);
        gfx_fill_rect_alpha(x, y + h - 1, w, 1, color, alpha);
        gfx_fill_rect_alpha(x, y + 1, 1, h - 2, color, alpha);
        gfx_fill_rect_alpha(x + w - 1, y + 1, 1, h - 2, color, alpha);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    gfx_fill_rect_alpha(x + r, y, w - 2 * r, 1, color, alpha);
    gfx_fill_rect_alpha(x + r, y + h - 1, w - 2 * r, 1, color, alpha);
    gfx_fill_rect_alpha(x, y + r, 1, h - 2 * r, color, alpha);
    gfx_fill_rect_alpha(x + w - 1, y + r, 1, h - 2 * r, color, alpha);

    for (int32_t cy = 0; cy < r; cy++) {
        int32_t dy = r - 1 - cy;
        for (int32_t cx = 0; cx < r; cx++) {
            int32_t dx = r - 1 - cx;
            uint8_t outer = corner_coverage(dx, dy, r);
            uint8_t inner = (r > 1) ? corner_coverage(dx, dy, r - 1) : 0;
            uint8_t ring = (outer > inner) ? (uint8_t)(outer - inner) : 0;
            if (ring == 0) continue;
            uint8_t a = (uint8_t)(((uint32_t)ring * (uint32_t)alpha + 127U) / 255U);
            if (a == 0) continue;
            gfx_blend_pixel(x + cx,         y + cy,         color, a);
            gfx_blend_pixel(x + w - 1 - cx, y + cy,         color, a);
            gfx_blend_pixel(x + cx,         y + h - 1 - cy, color, a);
            gfx_blend_pixel(x + w - 1 - cx, y + h - 1 - cy, color, a);
        }
    }
}

void gfx_fill_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color) {
    gfx_fill_round_rect_aa(x, y, w, h, r, color, 255);
}

void gfx_draw_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color) {
    gfx_draw_round_rect_aa(x, y, w, h, r, color, 255);
}

void gfx_fill_circle_aa(int32_t cx, int32_t cy, int32_t r, uint32_t color, uint8_t alpha) {
    if (r <= 0 || alpha == 0) return;
    for (int32_t dy = -r; dy <= r; dy++) {
        int32_t ady = (dy < 0) ? -dy : dy;
        for (int32_t dx = -r; dx <= r; dx++) {
            int32_t adx = (dx < 0) ? -dx : dx;
            uint8_t cov = corner_coverage(adx, ady, r);
            if (cov == 0) continue;
            uint8_t a = (uint8_t)(((uint32_t)cov * (uint32_t)alpha + 127U) / 255U);
            if (a > 0) gfx_blend_pixel(cx + dx, cy + dy, color, a);
        }
    }
}

/* Fast separable 2-pass box blur for frosted-glass Acrylic/Mica panels */
void gfx_blur_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius) {
    if (w <= 0 || h <= 0 || radius <= 0) return;
    int32_t x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < g_clip.x) x0 = g_clip.x;
    if (y0 < g_clip.y) y0 = g_clip.y;
    if (x1 > g_clip.x + g_clip.w) x1 = g_clip.x + g_clip.w;
    if (y1 > g_clip.y + g_clip.h) y1 = g_clip.y + g_clip.h;
    int32_t bw = x1 - x0;
    int32_t bh = y1 - y0;
    if (bw <= 1 || bh <= 1) return;
    if (radius > 16) radius = 16;

    /* Pass 1: Horizontal sliding-window sum */
    for (int32_t py = y0; py < y1; py++) {
        uint32_t *row = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
        uint32_t sr = 0, sg = 0, sb = 0;
        int32_t cnt = 0;
        for (int32_t k = 0; k <= radius && k < bw; k++) {
            uint32_t c = row[x0 + k];
            sr += (c >> 16) & 0xFFU;
            sg += (c >> 8)  & 0xFFU;
            sb += c & 0xFFU;
            cnt++;
        }
        for (int32_t i = 0; i < bw; i++) {
            g_blur_tmp[i] = ((sr / (uint32_t)cnt) << 16) |
                            ((sg / (uint32_t)cnt) << 8)  |
                            (sb / (uint32_t)cnt);
            int32_t rem = i - radius;
            if (rem >= 0) {
                uint32_t c = row[x0 + rem];
                sr -= (c >> 16) & 0xFFU;
                sg -= (c >> 8)  & 0xFFU;
                sb -= c & 0xFFU;
                cnt--;
            }
            int32_t add = i + radius + 1;
            if (add < bw) {
                uint32_t c = row[x0 + add];
                sr += (c >> 16) & 0xFFU;
                sg += (c >> 8)  & 0xFFU;
                sb += c & 0xFFU;
                cnt++;
            }
        }
        for (int32_t i = 0; i < bw; i++) {
            row[x0 + i] = g_blur_tmp[i];
        }
    }

    /* Pass 2: Vertical sliding-window sum (only if bh <= HAL_FB_MAX_W) */
    if (bh <= (int32_t)HAL_FB_MAX_W) {
        for (int32_t px = x0; px < x1; px++) {
            uint32_t sr = 0, sg = 0, sb = 0;
            int32_t cnt = 0;
            for (int32_t k = 0; k <= radius && k < bh; k++) {
                uint32_t c = g_backbuf[(uint64_t)(uint32_t)(y0 + k) * g_pitch_px + (uint64_t)(uint32_t)px];
                sr += (c >> 16) & 0xFFU;
                sg += (c >> 8)  & 0xFFU;
                sb += c & 0xFFU;
                cnt++;
            }
            for (int32_t i = 0; i < bh; i++) {
                g_blur_tmp[i] = ((sr / (uint32_t)cnt) << 16) |
                                ((sg / (uint32_t)cnt) << 8)  |
                                (sb / (uint32_t)cnt);
                int32_t rem = i - radius;
                if (rem >= 0) {
                    uint32_t c = g_backbuf[(uint64_t)(uint32_t)(y0 + rem) * g_pitch_px + (uint64_t)(uint32_t)px];
                    sr -= (c >> 16) & 0xFFU;
                    sg -= (c >> 8)  & 0xFFU;
                    sb -= c & 0xFFU;
                    cnt--;
                }
                int32_t add = i + radius + 1;
                if (add < bh) {
                    uint32_t c = g_backbuf[(uint64_t)(uint32_t)(y0 + add) * g_pitch_px + (uint64_t)(uint32_t)px];
                    sr += (c >> 16) & 0xFFU;
                    sg += (c >> 8)  & 0xFFU;
                    sb += c & 0xFFU;
                    cnt++;
                }
            }
            for (int32_t i = 0; i < bh; i++) {
                g_backbuf[(uint64_t)(uint32_t)(y0 + i) * g_pitch_px + (uint64_t)(uint32_t)px] = g_blur_tmp[i];
            }
        }
    }
}

void gfx_draw_shadow_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t spread, uint8_t max_alpha) {
    if (spread <= 0 || max_alpha == 0) return;
    /* 4-layer soft diffused shadow offset slightly downward */
    for (int32_t i = spread; i >= 1; i -= 2) {
        uint8_t a = (uint8_t)((uint32_t)max_alpha * (uint32_t)(spread - i + 1) / (uint32_t)(spread * 2));
        if (a < 3) a = 3;
        gfx_fill_round_rect_aa(x - i, y - i + 4, w + 2 * i, h + 2 * i, r + i / 2, 0x000000, a);
    }
}

/* ---------------- Anti-Aliased TrueType Font Rendering ---------------- */
int32_t gfx_measure_text_aa(const char *str, const gfx_font_t *font) {
    if (!str || !font) return 0;
    int32_t width = 0;
    while (*str) {
        uint8_t c = (uint8_t)*str++;
        if (c < font->first_char || c > font->last_char) c = ' ';
        width += (int32_t)font->glyphs[c - font->first_char].advance;
    }
    return width;
}

void gfx_draw_text_aa(int32_t x, int32_t y, const char *str, const gfx_font_t *font, uint32_t color) {
    if (!str || !font) return;
    int32_t cx = x;
    while (*str) {
        uint8_t c = (uint8_t)*str++;
        if (c == '\n') {
            cx = x;
            y += (int32_t)font->line_height;
            continue;
        }
        if (c < font->first_char || c > font->last_char) c = ' ';
        const gfx_glyph_t *g = &font->glyphs[c - font->first_char];
        if (g->w > 0 && g->h > 0) {
            const uint8_t *src = &font->alpha[g->offset];
            int32_t gx = cx + (int32_t)g->xoff;
            int32_t gy = y  + (int32_t)g->yoff;
            for (uint8_t row = 0; row < g->h; row++) {
                int32_t py = gy + (int32_t)row;
                if (py < g_clip.y || py >= g_clip.y + g_clip.h) {
                    src += g->w;
                    continue;
                }
                uint32_t *dst_row = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
                for (uint8_t col = 0; col < g->w; col++) {
                    uint8_t a = *src++;
                    if (a == 0) continue;
                    int32_t px = gx + (int32_t)col;
                    if (px < g_clip.x || px >= g_clip.x + g_clip.w) continue;
                    dst_row[px] = blend_rgb(dst_row[px], color, a);
                }
            }
        }
        cx += (int32_t)g->advance;
    }
}

void gfx_draw_text_aa_shadow(int32_t x, int32_t y, const char *str, const gfx_font_t *font, uint32_t color, uint8_t shadow_alpha) {
    if (!str || !font) return;
    if (shadow_alpha > 0) {
        int32_t cx = x;
        const char *p = str;
        while (*p) {
            uint8_t c = (uint8_t)*p++;
            if (c < font->first_char || c > font->last_char) c = ' ';
            const gfx_glyph_t *g = &font->glyphs[c - font->first_char];
            if (g->w > 0 && g->h > 0) {
                const uint8_t *src = &font->alpha[g->offset];
                int32_t gx = cx + (int32_t)g->xoff;
                int32_t gy = y  + (int32_t)g->yoff + 1;
                for (uint8_t row = 0; row < g->h; row++) {
                    int32_t py = gy + (int32_t)row;
                    if (py < g_clip.y || py >= g_clip.y + g_clip.h) {
                        src += g->w;
                        continue;
                    }
                    uint32_t *dst_row = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
                    for (uint8_t col = 0; col < g->w; col++) {
                        uint8_t a = *src++;
                        if (a == 0) continue;
                        int32_t px = gx + (int32_t)col;
                        if (px < g_clip.x || px >= g_clip.x + g_clip.w) continue;
                        uint8_t sa = (uint8_t)(((uint32_t)a * (uint32_t)shadow_alpha) / 255U);
                        if (sa > 0) dst_row[px] = blend_rgb(dst_row[px], 0x000000, sa);
                    }
                }
            }
            cx += (int32_t)g->advance;
        }
    }
    gfx_draw_text_aa(x, y, str, font, color);
}

void gfx_draw_text_aa_clipped(int32_t x, int32_t y, int32_t max_w, const char *str, const gfx_font_t *font, uint32_t color) {
    if (!str || !font || max_w <= 0) return;
    gfx_rect_t prev = g_clip;
    int32_t nx0 = (x > prev.x) ? x : prev.x;
    int32_t nx1 = (x + max_w < prev.x + prev.w) ? (x + max_w) : (prev.x + prev.w);
    if (nx1 > nx0) {
        g_clip.x = nx0;
        g_clip.w = nx1 - nx0;
        gfx_draw_text_aa(x, y, str, font, color);
    }
    g_clip = prev;
}

/* ---------------- Legacy 8x16 Bitmap Font ---------------- */
void gfx_draw_char(int32_t x, int32_t y, char c, uint32_t fg) {
    uint8_t uc = (uint8_t)c;
    if (uc < 32 || uc > 126) uc = '?';
    const uint8_t *glyph = g_rex_font8x16[uc - 32];
    for (int32_t row = 0; row < 16; row++) {
        int32_t py = y + row;
        if (py < g_clip.y || py >= g_clip.y + g_clip.h) continue;
        uint8_t bits = glyph[row];
        if (!bits) continue;
        uint32_t *dst = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
        for (int32_t col = 0; col < 8; col++) {
            if (bits & (0x80U >> col)) {
                int32_t px = x + col;
                if (px >= g_clip.x && px < g_clip.x + g_clip.w) {
                    dst[px] = fg;
                }
            }
        }
    }
}

void gfx_draw_text(int32_t x, int32_t y, const char *str, uint32_t fg) {
    if (!str) return;
    int32_t cx = x;
    while (*str) {
        if (*str == '\n') {
            cx = x;
            y += 16;
        } else {
            gfx_draw_char(cx, y, *str, fg);
            cx += 8;
        }
        str++;
    }
}

void gfx_draw_text_clipped(int32_t x, int32_t y, int32_t max_chars, const char *str, uint32_t fg) {
    if (!str || max_chars <= 0) return;
    int32_t cx = x;
    int32_t n = 0;
    while (*str && n < max_chars) {
        if (*str == '\n') break;
        gfx_draw_char(cx, y, *str, fg);
        cx += 8;
        str++;
        n++;
    }
}

void gfx_draw_sparkline(int32_t x, int32_t y, int32_t w, int32_t h,
                        const uint32_t *samples, size_t count,
                        uint32_t line_color, uint32_t fill_color) {
    if (!samples || count < 2 || w <= 2 || h <= 2) return;
    uint32_t max_v = 1;
    for (size_t i = 0; i < count; i++) {
        if (samples[i] > max_v) max_v = samples[i];
    }
    int32_t prev_x = x;
    int32_t prev_y = y + h - 1 - (int32_t)(((uint64_t)samples[0] * (uint64_t)(h - 2)) / max_v);
    for (size_t i = 1; i < count; i++) {
        int32_t cur_x = x + (int32_t)(((uint64_t)i * (uint64_t)(w - 1)) / (count - 1));
        int32_t cur_y = y + h - 1 - (int32_t)(((uint64_t)samples[i] * (uint64_t)(h - 2)) / max_v);
        /* Vertical area fill under segment */
        for (int32_t px = prev_x; px <= cur_x; px++) {
            int32_t span = cur_x - prev_x;
            int32_t py = (span > 0) ? (prev_y + ((cur_y - prev_y) * (px - prev_x)) / span) : cur_y;
            if (py < y + h - 1) {
                gfx_fill_rect_alpha(px, py, 1, (y + h - 1) - py, fill_color, 110);
            }
        }
        gfx_draw_line_aa(prev_x, prev_y, cur_x, cur_y, line_color);
        gfx_draw_line_aa(prev_x, prev_y + 1, cur_x, cur_y + 1, line_color);
        prev_x = cur_x;
        prev_y = cur_y;
    }
}

size_t gfx_count_nonbg_pixels(uint32_t bg_color) {
    size_t count = 0;
    size_t total = (size_t)(g_pitch_px * (uint64_t)g_h);
    for (size_t i = 0; i < total; i++) {
        if (g_backbuf[i] != bg_color) count++;
    }
    return count;
}

uint64_t gfx_checksum_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int32_t)g_w) w = (int32_t)g_w - x;
    if (y + h > (int32_t)g_h) h = (int32_t)g_h - y;
    uint64_t sum = 0;
    for (int32_t py = y; py < y + h; py++) {
        const uint32_t *row = &g_backbuf[(uint64_t)(uint32_t)py * g_pitch_px];
        for (int32_t px = x; px < x + w; px++) {
            sum = (sum * 131ULL) ^ (uint64_t)row[px];
        }
    }
    return sum;
}
