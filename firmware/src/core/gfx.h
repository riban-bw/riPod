/* RGB565 framebuffer graphics with anti-aliased proportional fonts. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "config.h"

typedef uint16_t color_t;
#define RGB(r, g, b) ((color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

typedef struct {
    uint32_t off;               /* offset into bitmap (bytes)               */
    uint8_t  w, h;
    int8_t   xo, yo;            /* offset from pen x / line top             */
    uint8_t  adv;
} glyph_t;

typedef struct {
    uint16_t first, last;
    uint8_t  height, ascent;
    const glyph_t *glyphs;
    const uint8_t *bits;        /* 4bpp alpha                               */
} font_t;

extern const font_t font_menu_l, font_title_l, font_small_l;
extern const font_t font_menu_s, font_title_s, font_small_s;
extern const font_t font_np_l, font_np_s;

extern color_t gfx_fb[LCD_H][LCD_W];

color_t gfx_blend(color_t bg, color_t fg, int alpha15);
void gfx_clear(color_t c);
void gfx_fill(int x, int y, int w, int h, color_t c);
void gfx_hline(int x, int y, int w, color_t c);
void gfx_vline(int x, int y, int h, color_t c);
void gfx_rect(int x, int y, int w, int h, color_t c);
void gfx_round_rect(int x, int y, int w, int h, color_t c);
void gfx_gradient(int x, int y, int w, int h, color_t top, color_t bottom);
void gfx_tri_right(int x, int y, int h, color_t c);  /* play glyph / chevron */

/* Text. y is the top of the line box. Returns pen x after drawing.
 * If max_w > 0 the string is truncated with "..." to fit. */
int  gfx_text(const font_t *f, int x, int y, const char *s, color_t c, int max_w);
int  gfx_text_width(const font_t *f, const char *s);
int  gfx_text_center(const font_t *f, int x, int y, int w, const char *s, color_t c);
int  gfx_text_right(const font_t *f, int right_x, int y, const char *s, color_t c);
