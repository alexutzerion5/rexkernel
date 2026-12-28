#pragma once

#include <rex/types.h>
#include <rex/hal.h>
#include <rex/font_aa.h>

typedef struct gfx_rect {
    int32_t x, y, w, h;
} gfx_rect_t;

bool      gfx_init(uint32_t width, uint32_t height);
uint32_t  gfx_width(void);
uint32_t  gfx_height(void);
uint64_t  gfx_pitch_bytes(void);
uint64_t  gfx_frame_bytes(void);
bool      gfx_is_hardware(void);
uint32_t *gfx_backbuffer(void);
void      gfx_present(void);

/* Resolution-independent DPI scaling & 16K (15360x8640) geometry helpers */
void      gfx_set_scale(uint32_t scale_x100);
uint32_t  gfx_scale(void);
int32_t   gfx_dp(int32_t px);
bool      gfx_validate_geometry(uint32_t w, uint32_t h,
                                uint64_t *out_pitch, uint64_t *out_bytes,
                                uint32_t *out_scale);
size_t    gfx_get_display_profiles(const hal_display_profile_t **out_profiles);

void gfx_set_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void gfx_reset_clip(void);

void gfx_clear(uint32_t color);
void gfx_blit_buffer(const uint32_t *src, uint32_t width, uint32_t height);
void gfx_put_pixel(int32_t x, int32_t y, uint32_t color);
void gfx_blend_pixel(int32_t x, int32_t y, uint32_t color, uint8_t alpha);
void gfx_draw_hline(int32_t x, int32_t y, int32_t len, uint32_t color);
void gfx_draw_vline(int32_t x, int32_t y, int32_t len, uint32_t color);
void gfx_draw_line_aa(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);
void gfx_draw_thick_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t radius, uint32_t color);

void gfx_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void gfx_fill_rect_alpha(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, uint8_t alpha);
void gfx_fill_rect_vgrad(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t top_color, uint32_t bot_color);
void gfx_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void gfx_fill_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color);
void gfx_draw_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color);

/* Windows 11 smooth anti-aliased primitives, Acrylic blur & soft drop shadows */
void gfx_fill_round_rect_aa(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color, uint8_t alpha);
void gfx_draw_round_rect_aa(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color, uint8_t alpha);
void gfx_fill_circle_aa(int32_t cx, int32_t cy, int32_t r, uint32_t color, uint8_t alpha);
void gfx_blur_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius);
void gfx_draw_shadow_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t spread, uint8_t max_alpha);

/* Anti-aliased TrueType font rendering */
int32_t gfx_measure_text_aa(const char *str, const gfx_font_t *font);
void    gfx_draw_text_aa(int32_t x, int32_t y, const char *str, const gfx_font_t *font, uint32_t color);
void    gfx_draw_text_aa_shadow(int32_t x, int32_t y, const char *str, const gfx_font_t *font, uint32_t color, uint8_t shadow_alpha);
void    gfx_draw_text_aa_clipped(int32_t x, int32_t y, int32_t max_w, const char *str, const gfx_font_t *font, uint32_t color);

/* Legacy 8x16 bitmap font (retained for kernel diagnostics) */
extern const uint8_t g_rex_font8x16[95][16];
void gfx_draw_char(int32_t x, int32_t y, char c, uint32_t fg);
void gfx_draw_text(int32_t x, int32_t y, const char *str, uint32_t fg);
void gfx_draw_text_clipped(int32_t x, int32_t y, int32_t max_chars, const char *str, uint32_t fg);

/* Backwards-compatible aliases & sparkline helper */
#define GFX_FONT_W 8
#define GFX_FONT_H 16
static inline void gfx_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t c) {
    gfx_fill_round_rect_aa(x, y, w, h, r, c, 255);
}
static inline void gfx_draw_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t c) {
    gfx_draw_round_rect_aa(x, y, w, h, r, c, 255);
}
static inline void gfx_draw_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r) {
    gfx_draw_shadow_round_rect(x, y, w, h, r, 8, 90);
}
static inline void gfx_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t c) {
    gfx_draw_line_aa(x0, y0, x1, y1, c);
}
void gfx_draw_sparkline(int32_t x, int32_t y, int32_t w, int32_t h,
                        const uint32_t *samples, size_t count,
                        uint32_t line_color, uint32_t fill_color);

size_t   gfx_count_nonbg_pixels(uint32_t bg_color);
uint64_t gfx_checksum_rect(int32_t x, int32_t y, int32_t w, int32_t h);
