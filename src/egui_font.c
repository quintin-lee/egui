/*
 * egui_font.c - 1bpp packed bitmap text, integer only.
 * Glyphs live in flash; a codepoint outside the baked range falls back to '?'
 * so a stray byte can never read past the tables.
 */
#include "egui.h"

static uint16_t glyph_advance(const GuiFont *f, uint16_t code)
{
    if (code < f->first_code || code > f->last_code) code = '?';
    if (code < f->first_code || code > f->last_code) return f->max_width;
    return f->adv[code - f->first_code];
}

uint16_t egui_text_width(const GuiFont *f, const char *s)
{
    if (!f || !s) return 0;
    uint16_t total = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        total = (uint16_t)(total + glyph_advance(f, *p));
    }
    return total;
}

static bool glyph_bit(const GuiFont *f, uint16_t code, uint8_t gx, uint8_t gy)
{
    if (code < f->first_code || code > f->last_code) code = '?';
    if (code < f->first_code || code > f->last_code) return false;
    uint16_t slot = (uint16_t)(code - f->first_code);
    uint16_t off = f->rows[slot];
    uint16_t wbytes = (uint16_t)((f->max_width + 7u) / 8u);
    uint32_t bit = (uint32_t)off + (uint32_t)gy * wbytes + (gx >> 3);
    return (f->glyphs[bit] >> (7 - (gx & 7))) & 1u;
}

static void paint_text(GuiColor *buf, int16_t stride, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st, const GuiFont *f)
{
    if (!f || !n->text) return;

    int16_t tile_w = (int16_t)(clip->x2 - clip->x1 + 1);
    int16_t tile_h = (int16_t)(clip->y2 - clip->y1 + 1);
    int16_t th = (int16_t)f->height;
    int16_t pen_x = n->x;
    int16_t pen_y = n->y;
    const unsigned char *p = (const unsigned char *)n->text;

    for (; *p; p++) {
        uint16_t code = *p;
        if (code < f->first_code || code > f->last_code) code = '?';
        if (code >= f->first_code && code <= f->last_code) {
            for (int16_t gy = 0; gy < th; gy++) {
                int16_t y = (int16_t)(pen_y + gy - clip->y1);
                if (y < 0) continue;
                if (y >= tile_h) break;
                for (uint8_t gx = 0; gx < f->max_width; gx++) {
                    if (!glyph_bit(f, code, gx, (uint8_t)gy)) continue;
                    int16_t x = (int16_t)(pen_x + gx - clip->x1);
                    if (x < 0) continue;
                    if (x >= tile_w) break;
                    buf[(int32_t)y * stride + x] = st->text_color;
                }
            }
        }
        pen_x = (int16_t)(pen_x + glyph_advance(f, *p));
        if (pen_x > clip->x2) break;
    }
}

/* called from egui_draw.c, which owns the ctx and its font pointer */
void egui_paint_text(GuiColor *buf, int16_t stride, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st, const GuiFont *f)
{
    paint_text(buf, stride, clip, n, st, f);
}