#pragma once

#include <rex/types.h>
#include <rex/hal.h>

#define GFX_FONT_W 8
#define GFX_FONT_H 16

typedef struct gfx_rect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} gfx_rect_t;

extern const uint8_t g_rex_font8x16[95][16];

bool      gfx_init(uint32_t width, uint32_t height);
uint32_t  gfx_width(void);
uint32_t  gfx_height(void);
bool      gfx_is_hardware(void);
uint32_t *gfx_backbuffer(void);
void      gfx_present(void);

void gfx_set_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void gfx_reset_clip(void);

void gfx_clear(uint32_t color);
void gfx_put_pixel(int32_t x, int32_t y, uint32_t color);
void gfx_blend_pixel(int32_t x, int32_t y, uint32_t color, uint8_t alpha);

void gfx_draw_hline(int32_t x, int32_t y, int32_t len, uint32_t color);
void gfx_draw_vline(int32_t x, int32_t y, int32_t len, uint32_t color);
void gfx_draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);

void gfx_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void gfx_fill_rect_alpha(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, uint8_t alpha);
void gfx_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);

void gfx_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color);
void gfx_draw_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t color);
void gfx_draw_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t spread);

void gfx_draw_char(int32_t x, int32_t y, char c, uint32_t fg);
void gfx_draw_text(int32_t x, int32_t y, const char *s, uint32_t fg);
void gfx_draw_text_clipped(int32_t x, int32_t y, int32_t max_px, const char *s, uint32_t fg);

void gfx_draw_sparkline(int32_t x, int32_t y, int32_t w, int32_t h,
                        const uint32_t *values, size_t count,
                        uint32_t line_color, uint32_t grid_color);

uint64_t gfx_checksum_rect(int32_t x, int32_t y, int32_t w, int32_t h);
size_t   gfx_count_nonbg_pixels(uint32_t bg_color);
