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

/* Glyphs are fixed max_width x height cells (see tools/font2c.py), so the bit
 * address is cell base + row * stride + column byte, never past the cell. */
static bool glyph_bit(const GuiFont *f, uint16_t code, uint8_t gx, uint8_t gy)
{
    if (code < f->first_code || code > f->last_code) code = '?';
    if (code < f->first_code || code > f->last_code) return false;
    if (gx >= f->max_width || gy >= f->height) return false;
    uint16_t slot = (uint16_t)(code - f->first_code);
    uint16_t off = f->rows[slot];
    uint16_t wbytes = (uint16_t)((f->max_width + 7u) / 8u);
    uint32_t idx = (uint32_t)off + (uint32_t)gy * wbytes + (gx >> 3);
    if (idx >= f->rows[slot + 1]) return false; /* empty / truncated cell */
    return (f->glyphs[idx] >> (7 - (gx & 7))) & 1u;
}

static void paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st, const GuiFont *f)
{
    if (!f || !n->text || !n->text[0]) return;

    /* content box: the node minus padding (and border); text never leaves it */
    int16_t inset = (int16_t)(st->pad + st->border_w);
    GuiRect cb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                   (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect c = *clip;
    if (cb.x1 > c.x1) c.x1 = cb.x1;
    if (cb.y1 > c.y1) c.y1 = cb.y1;
    if (cb.x2 < c.x2) c.x2 = cb.x2;
    if (cb.y2 < c.y2) c.y2 = cb.y2;
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t th = (int16_t)f->height;
    int16_t tw = (int16_t)egui_text_width(f, n->text);
    int16_t cw = (int16_t)(cb.x2 - cb.x1 + 1);
    int16_t chh = (int16_t)(cb.y2 - cb.y1 + 1);
    /* buttons center their caption by default; text-align overrides when set */
    uint8_t ta = st->text_align;
    if (ta == TEXT_ALIGN_AUTO) ta = (n->tag == TAG_BTN) ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT;
    int16_t pen_x = cb.x1;
    if (ta == TEXT_ALIGN_CENTER && tw < cw) pen_x = (int16_t)(cb.x1 + (cw - tw) / 2);
    else if (ta == TEXT_ALIGN_RIGHT && tw < cw) pen_x = (int16_t)(cb.x1 + (cw - tw));
    int16_t pen_y = (int16_t)(cb.y1 + (chh - th) / 2);
    if (pen_y < cb.y1 && n->tag != TAG_BTN) pen_y = cb.y1;

    for (const unsigned char *p = (const unsigned char *)n->text; *p; p++) {
        uint16_t code = *p;
        if (code < f->first_code || code > f->last_code) code = '?';
        if (pen_x > c.x2) break;
        for (int16_t gy = 0; gy < th; gy++) {
            int16_t sy = (int16_t)(pen_y + gy);
            if (sy < c.y1) continue;
            if (sy > c.y2) break;
            GuiColor *row = buf + (int32_t)(sy - tile->y1) * stride;
            for (uint8_t gx = 0; gx < f->max_width; gx++) {
                int16_t sx = (int16_t)(pen_x + gx);
                if (sx < c.x1) continue;
                if (sx > c.x2) break;
                if (glyph_bit(f, code, gx, (uint8_t)gy)) row[sx - tile->x1] = st->text_color;
            }
        }
        pen_x = (int16_t)(pen_x + glyph_advance(f, *p));
    }
}

/* called from egui_draw.c, which owns the ctx and its font pointer */
void egui_paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st, const GuiFont *f)
{
    paint_text(buf, stride, tile, clip, n, st, f);
}

int16_t egui_font_line_height(const GuiCtx *ctx, uint8_t font_size)
{
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->line_height) {
        return ctx->font_backend->line_height(ctx->font_backend->user, font_size);
    }
#endif
    if (ctx && ctx->font) return (int16_t)ctx->font->height;
    return font_size ? (int16_t)font_size : 14;
}

void egui_measure_text(const GuiCtx *ctx, const char *s, uint8_t font_size, int16_t *w, int16_t *h)
{
    int16_t tw = 0, th = 0;
    if (s && s[0]) {
#if EGUI_DESKTOP
        if (ctx && ctx->font_backend && ctx->font_backend->measure) {
            ctx->font_backend->measure(ctx->font_backend->user, s, font_size, &tw, &th);
        } else
#endif
        if (ctx && ctx->font) {
            tw = (int16_t)egui_text_width(ctx->font, s);
            th = (int16_t)ctx->font->height;
        }
    }
#if !EGUI_DESKTOP
    (void)font_size;
#endif
    if (w) *w = tw;
    if (h) *h = th;
}

void egui_paint_text_ex(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->paint && n->text && n->text[0]) {
        int16_t inset = (int16_t)(st->pad + st->border_w);
        GuiRect cb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        GuiRect c = *clip;
        if (cb.x1 > c.x1) c.x1 = cb.x1;
        if (cb.y1 > c.y1) c.y1 = cb.y1;
        if (cb.x2 < c.x2) c.x2 = cb.x2;
        if (cb.y2 < c.y2) c.y2 = cb.y2;
        if (c.x1 > c.x2 || c.y1 > c.y2) return;

        int16_t tw = 0, th = 0;
        ctx->font_backend->measure(ctx->font_backend->user, n->text, st->font_size, &tw, &th);
        int16_t cw = (int16_t)(cb.x2 - cb.x1 + 1);
        int16_t chh = (int16_t)(cb.y2 - cb.y1 + 1);
        uint8_t ta = st->text_align;
        if (ta == TEXT_ALIGN_AUTO) ta = (n->tag == TAG_BTN) ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT;
        int16_t pen_x = cb.x1;
        if (ta == TEXT_ALIGN_CENTER && tw < cw) pen_x = (int16_t)(cb.x1 + (cw - tw) / 2);
        else if (ta == TEXT_ALIGN_RIGHT && tw < cw) pen_x = (int16_t)(cb.x1 + (cw - tw));
        int16_t pen_y = (int16_t)(cb.y1 + (chh - th) / 2);
        if (pen_y < cb.y1 && n->tag != TAG_BTN) pen_y = cb.y1;
        ctx->font_backend->paint(ctx->font_backend->user, buf, stride, tile, &c,
                                 pen_x, pen_y, n->text, st->font_size, st->text_color);
        return;
    }
#endif
    paint_text(buf, stride, tile, clip, n, st, ctx ? ctx->font : (const GuiFont *)0);
}