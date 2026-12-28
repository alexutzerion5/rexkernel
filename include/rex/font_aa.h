#pragma once

#include <rex/types.h>

typedef struct gfx_glyph {
    uint32_t offset;
    uint8_t  w;
    uint8_t  h;
    int8_t   xoff;
    int8_t   yoff;
    uint8_t  advance;
} gfx_glyph_t;

typedef struct gfx_font {
    uint8_t            line_height;
    uint8_t            ascent;
    uint8_t            first_char;
    uint8_t            last_char;
    const gfx_glyph_t *glyphs;
    const uint8_t     *alpha;
} gfx_font_t;

extern const gfx_font_t g_font_ui_12;
extern const gfx_font_t g_font_ui_14;
extern const gfx_font_t g_font_ui_14b;
extern const gfx_font_t g_font_ui_18b;
extern const gfx_font_t g_font_mono_13;
