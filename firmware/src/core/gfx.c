#include "gfx.h"
#include <string.h>

#include "font_menu_l.h"
#include "font_title_l.h"
#include "font_small_l.h"
#include "font_menu_s.h"
#include "font_title_s.h"
#include "font_small_s.h"
#include "font_np_l.h"
#include "font_np_s.h"

color_t gfx_fb[LCD_H][LCD_W];

color_t gfx_blend(color_t bg, color_t fg, int a)   /* a: 0..15 */
{
    if (a <= 0) return bg;
    if (a >= 15) return fg;
    int br = bg >> 11, bgg = (bg >> 5) & 63, bb = bg & 31;
    int fr = fg >> 11, fgg = (fg >> 5) & 63, fb = fg & 31;
    int r = br + ((fr - br) * a + 7) / 15;
    int g = bgg + ((fgg - bgg) * a + 7) / 15;
    int b = bb + ((fb - bb) * a + 7) / 15;
    return (color_t)((r << 11) | (g << 5) | b);
}

static inline void put(int x, int y, color_t c)
{
    if ((unsigned)x < LCD_W && (unsigned)y < LCD_H) gfx_fb[y][x] = c;
}

void gfx_clear(color_t c) { gfx_fill(0, 0, LCD_W, LCD_H, c); }

void gfx_fill(int x, int y, int w, int h, color_t c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) gfx_fb[y + j][x + i] = c;
}

void gfx_hline(int x, int y, int w, color_t c) { gfx_fill(x, y, w, 1, c); }
void gfx_vline(int x, int y, int h, color_t c) { gfx_fill(x, y, 1, h, c); }

void gfx_rect(int x, int y, int w, int h, color_t c)
{
    gfx_hline(x, y, w, c);
    gfx_hline(x, y + h - 1, w, c);
    gfx_vline(x, y, h, c);
    gfx_vline(x + w - 1, y, h, c);
}

void gfx_round_rect(int x, int y, int w, int h, color_t c)
{
    gfx_hline(x + 1, y, w - 2, c);
    gfx_hline(x + 1, y + h - 1, w - 2, c);
    gfx_vline(x, y + 1, h - 2, c);
    gfx_vline(x + w - 1, y + 1, h - 2, c);
}

void gfx_gradient(int x, int y, int w, int h, color_t top, color_t bot)
{
    for (int j = 0; j < h; j++) {
        int a = h > 1 ? (j * 15 + (h - 1) / 2) / (h - 1) : 0;
        gfx_fill(x, y + j, w, 1, gfx_blend(top, bot, a));
    }
}

void gfx_tri_right(int x, int y, int h, color_t c)
{
    /* Solid right-pointing triangle, h rows tall. */
    for (int j = 0; j < h; j++) {
        int d = j < h / 2 ? j : h - 1 - j;
        gfx_hline(x, y + j, d + 1, c);
    }
}

/* ---- text ---- */

static uint32_t utf8_next(const char **ps)
{
    const uint8_t *s = (const uint8_t *)*ps;
    uint32_t c = *s++;
    int extra = 0;
    if (c >= 0xF0)      { c &= 0x07; extra = 3; }
    else if (c >= 0xE0) { c &= 0x0F; extra = 2; }
    else if (c >= 0xC0) { c &= 0x1F; extra = 1; }
    else if (c >= 0x80) { c = '?'; }
    while (extra-- && (*s & 0xC0) == 0x80) c = (c << 6) | (*s++ & 0x3F);
    *ps = (const char *)s;
    return c;
}

static const glyph_t *glyph_for(const font_t *f, uint32_t cp)
{
    switch (cp) {                      /* common typographic substitutions */
    case 0x2018: case 0x2019: case 0x2032: cp = '\''; break;
    case 0x201C: case 0x201D: cp = '"'; break;
    case 0x2010: case 0x2013: case 0x2014: cp = '-'; break;
    case 0x2026: cp = '.'; break;
    }
    if (cp < f->first || cp > f->last || (cp >= 0x7F && cp <= 0x9F)) cp = '?';
    return &f->glyphs[cp - f->first];
}

static void draw_glyph(const font_t *f, const glyph_t *g, int x, int y, color_t c)
{
    const uint8_t *p = f->bits + g->off;
    int n = 0;
    for (int j = 0; j < g->h; j++) {
        int py = y + g->yo + j;
        for (int i = 0; i < g->w; i++, n++) {
            int a = (n & 1) ? (p[n >> 1] & 15) : (p[n >> 1] >> 4);
            if (!a) continue;
            int px = x + g->xo + i;
            if ((unsigned)px < LCD_W && (unsigned)py < LCD_H)
                gfx_fb[py][px] = gfx_blend(gfx_fb[py][px], c, a);
        }
    }
}

int gfx_text_width(const font_t *f, const char *s)
{
    int w = 0;
    while (*s) w += glyph_for(f, utf8_next(&s))->adv;
    return w;
}

int gfx_text(const font_t *f, int x, int y, const char *s, color_t c, int max_w)
{
    int limit = max_w > 0 && gfx_text_width(f, s) > max_w
                    ? x + max_w - 3 * glyph_for(f, '.')->adv : 0x7FFF;
    while (*s) {
        const glyph_t *g = glyph_for(f, utf8_next(&s));
        if (x + g->adv > limit) {
            for (int i = 0; i < 3; i++) {
                const glyph_t *d = glyph_for(f, '.');
                draw_glyph(f, d, x, y, c);
                x += d->adv;
            }
            break;
        }
        draw_glyph(f, g, x, y, c);
        x += g->adv;
    }
    return x;
}

int gfx_text_center(const font_t *f, int x, int y, int w, const char *s, color_t c)
{
    int tw = gfx_text_width(f, s);
    if (tw > w) return gfx_text(f, x, y, s, c, w);
    return gfx_text(f, x + (w - tw) / 2, y, s, c, 0);
}

int gfx_text_right(const font_t *f, int right_x, int y, const char *s, color_t c)
{
    return gfx_text(f, right_x - gfx_text_width(f, s), y, s, c, 0);
}
