/*
 * egui_font.c - 1bpp packed bitmap text, integer only.
 * Glyphs live in flash; a codepoint outside the baked range falls back to '?'
 * so a stray byte can never read past the tables.
 */
#include "egui_internal.h"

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

static bool has_newline_text(const char *s)
{
    if (!s) return false;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') return true;
    }
    return false;
}

#if EGUI_DESKTOP
static uint16_t utf8_cp_bytes(const char *p)
{
    unsigned char b = (unsigned char)p[0];
    if (b == 0u) return 0u;
    if ((b & 0x80u) == 0u) return 1u;
    uint16_t len = 1u;
    if ((b & 0xE0u) == 0xC0u) len = 2u;
    else if ((b & 0xF0u) == 0xE0u) len = 3u;
    else if ((b & 0xF8u) == 0xF0u) len = 4u;
    for (uint16_t i = 1u; i < len; i++) {
        if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) return i;
    }
    return len;
}
#endif

static int16_t measure_cp_w(const GuiCtx *ctx, const char *p, uint16_t *byte_len, uint8_t font_size)
{
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->measure) {
        uint16_t len = utf8_cp_bytes(p);
        char tmp[8];
        for (uint16_t i = 0; i < len && i < 7u; i++) tmp[i] = p[i];
        tmp[len < 7u ? len : 7u] = '\0';
        int16_t tw = 0, th = 0;
        ctx->font_backend->measure(ctx->font_backend->user, tmp, font_size, &tw, &th);
        *byte_len = len;
        return tw;
    }
#else
    (void)font_size;
#endif
    *byte_len = 1u;
    if (ctx && ctx->font) return (int16_t)glyph_advance(ctx->font, (unsigned char)p[0]);
    return 8;
}

static bool next_wrapped_line(const GuiCtx *ctx, const char **p_cursor, uint8_t font_size,
                              int16_t max_w, const char **out_start, uint16_t *out_bytes,
                              int16_t *out_w)
{
    const char *start = *p_cursor;
    if (!start || !*start) return false;
    if (max_w <= 0) max_w = 1;

    const char *p = start;
    const char *nonspace_end = start;
    const char *break_end = (const char *)0;
    const char *break_next = (const char *)0;
    int16_t cur_w = 0;
    int16_t nonspace_w = 0;
    int16_t break_w = 0;
    bool in_trailing_space = false;

    while (*p && *p != '\n') {
        uint16_t cp_len = 0;
        int16_t cp_w = measure_cp_w(ctx, p, &cp_len, font_size);
        bool is_space = (cp_len == 1u && *p == ' ');
        bool is_mb = (cp_len > 1u || (unsigned char)*p >= 0x80u);

        if (p > start && (int32_t)cur_w + (int32_t)cp_w > (int32_t)max_w) {
            if (is_space) {
                /* consume trailing spaces across line break */
                const char *sp = p + cp_len;
                while (*sp == ' ') sp++;
                *out_start = start;
                *out_bytes = (uint16_t)(nonspace_end - start);
                *out_w = nonspace_w;
                *p_cursor = (*sp == '\n') ? (sp + 1) : sp;
                return true;
            }
            if (break_end && break_end > start) {
                *out_start = start;
                *out_bytes = (uint16_t)(break_end - start);
                *out_w = break_w;
                *p_cursor = break_next;
                return true;
            }
            *out_start = start;
            *out_bytes = (uint16_t)(p - start);
            *out_w = cur_w;
            *p_cursor = p;
            return true;
        }

        cur_w = (int16_t)(cur_w + cp_w);
        p += cp_len;
        if (is_space) {
            if (!in_trailing_space) {
                break_end = nonspace_end;
                break_w = nonspace_w;
                in_trailing_space = true;
            }
            break_next = p;
        } else {
            in_trailing_space = false;
            nonspace_end = p;
            nonspace_w = cur_w;
            if (is_mb) {
                break_end = p;
                break_w = cur_w;
                break_next = p;
            }
        }
    }

    *out_start = start;
    *out_bytes = (uint16_t)(p - start);
    *out_w = cur_w;
    *p_cursor = (*p == '\n') ? (p + 1) : p;
    return true;
}

void egui_measure_text_wrapped(const GuiCtx *ctx, const char *s, uint8_t font_size,
                               int16_t max_w, int16_t *w, int16_t *h)
{
    int16_t lh = egui_font_line_height(ctx, font_size);
    if (lh <= 0) lh = 14;
    if (!ctx || !s || !s[0]) {
        if (w) *w = 0;
        if (h) *h = 0;
        return;
    }
    const char *cur = s;
    const char *ls = (const char *)0;
    uint16_t lb = 0;
    int16_t lw = 0;
    int16_t max_lw = 0;
    int32_t lines = 0;
    while (next_wrapped_line(ctx, &cur, font_size, max_w, &ls, &lb, &lw)) {
        if (lw > max_lw) max_lw = lw;
        lines++;
    }
    int32_t total_h = (lines > 0) ? (lines * lh + (lines - 1) * 2) : 0;
    if (total_h > 32767) total_h = 32767;
    if (w) *w = max_lw;
    if (h) *h = (int16_t)total_h;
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
    if (!ctx || !n->text || !n->text[0]) return;
    if (st->white_space == WHITE_SPACE_NORMAL || has_newline_text(n->text)) {
        int16_t inset = (int16_t)(st->pad + st->border_w);
        GuiRect cb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        uint8_t ta = st->text_align;
        if (ta == TEXT_ALIGN_AUTO) ta = (n->tag == TAG_BTN) ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT;
        egui_paint_str_wrapped(ctx, buf, stride, tile, clip, cb, n->text, st->font_size,
                               st->text_color, ta);
        return;
    }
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

static void paint_bitmap_str_at(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                                const char *s, GuiColor color, const GuiFont *f)
{
    if (!f || !s || !s[0]) return;
    int16_t th = (int16_t)f->height;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        uint16_t code = *p;
        if (code < f->first_code || code > f->last_code) code = '?';
        if (pen_x > clip->x2) break;
        for (int16_t gy = 0; gy < th; gy++) {
            int16_t sy = (int16_t)(pen_y + gy);
            if (sy < clip->y1) continue;
            if (sy > clip->y2) break;
            GuiColor *row = buf + (int32_t)(sy - tile->y1) * stride;
            for (uint8_t gx = 0; gx < f->max_width; gx++) {
                int16_t sx = (int16_t)(pen_x + gx);
                if (sx < clip->x1) continue;
                if (sx > clip->x2) break;
                if (glyph_bit(f, code, gx, (uint8_t)gy)) row[sx - tile->x1] = color;
            }
        }
        pen_x = (int16_t)(pen_x + glyph_advance(f, *p));
    }
}

static void paint_str_at(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                         const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                         const char *s, uint8_t font_size, GuiColor color)
{
    if (!s || !s[0]) return;
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->paint) {
        ctx->font_backend->paint(ctx->font_backend->user, buf, stride, tile, clip,
                                 pen_x, pen_y, s, font_size, color);
        return;
    }
#else
    (void)font_size;
#endif
    if (ctx && ctx->font) {
        paint_bitmap_str_at(buf, stride, tile, clip, pen_x, pen_y, s, color, ctx->font);
    }
}

int16_t egui__cp_width(const GuiCtx *ctx, const char *p, uint16_t *byte_len, uint8_t font_size)
{
    return measure_cp_w(ctx, p, byte_len, font_size);
}

void egui__paint_str_at(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                        const char *s, uint8_t font_size, GuiColor color)
{
    paint_str_at(ctx, buf, stride, tile, clip, pen_x, pen_y, s, font_size, color);
}

void egui_paint_str_in_rect(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                            const GuiRect *clip, GuiRect box, const char *text, uint8_t font_size,
                            GuiColor color, uint8_t text_align)
{
    if (!ctx || !text || !text[0]) return;
    GuiRect c = *clip;
    if (box.x1 > c.x1) c.x1 = box.x1;
    if (box.y1 > c.y1) c.y1 = box.y1;
    if (box.x2 < c.x2) c.x2 = box.x2;
    if (box.y2 < c.y2) c.y2 = box.y2;
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t tw = 0, th = 0;
    egui_measure_text(ctx, text, font_size, &tw, &th);
    if (th <= 0) return;
    int16_t cw = (int16_t)(box.x2 - box.x1 + 1);
    int16_t chh = (int16_t)(box.y2 - box.y1 + 1);
    int16_t pen_x = box.x1;
    if (text_align == TEXT_ALIGN_CENTER && tw < cw) pen_x = (int16_t)(box.x1 + (cw - tw) / 2);
    else if (text_align == TEXT_ALIGN_RIGHT && tw < cw) pen_x = (int16_t)(box.x1 + (cw - tw));
    int16_t pen_y = (int16_t)(box.y1 + (chh - th) / 2);
    if (pen_y < box.y1) pen_y = box.y1;
    paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, text, font_size, color);
}

void egui_paint_str_wrapped(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                            const GuiRect *clip, GuiRect box, const char *text, uint8_t font_size,
                            GuiColor color, uint8_t text_align)
{
    if (!ctx || !text || !text[0]) return;
    GuiRect c = *clip;
    if (box.x1 > c.x1) c.x1 = box.x1;
    if (box.y1 > c.y1) c.y1 = box.y1;
    if (box.x2 < c.x2) c.x2 = box.x2;
    if (box.y2 < c.y2) c.y2 = box.y2;
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t cw = (int16_t)(box.x2 - box.x1 + 1);
    int16_t chh = (int16_t)(box.y2 - box.y1 + 1);
    int16_t lh = egui_font_line_height(ctx, font_size);
    if (lh <= 0) lh = 14;
    int16_t tot_w = 0, tot_h = 0;
    egui_measure_text_wrapped(ctx, text, font_size, cw, &tot_w, &tot_h);
    (void)tot_w;

    int16_t pen_y = box.y1;
    if (tot_h > 0 && tot_h <= lh && chh > lh) {
        pen_y = (int16_t)(box.y1 + (chh - lh) / 2);
    }

    const char *cur = text;
    const char *ls = (const char *)0;
    uint16_t lb = 0;
    int16_t lw = 0;
    char tmp[256];
    while (next_wrapped_line(ctx, &cur, font_size, cw, &ls, &lb, &lw)) {
        if (pen_y > c.y2) break;
        if (pen_y + lh - 1 >= c.y1 && lb > 0) {
            uint16_t copy_n = (lb < sizeof(tmp) - 1u) ? lb : (uint16_t)(sizeof(tmp) - 1u);
            for (uint16_t i = 0; i < copy_n; i++) tmp[i] = ls[i];
            tmp[copy_n] = '\0';
            int16_t pen_x = box.x1;
            if (text_align == TEXT_ALIGN_CENTER && lw < cw) pen_x = (int16_t)(box.x1 + (cw - lw) / 2);
            else if (text_align == TEXT_ALIGN_RIGHT && lw < cw) pen_x = (int16_t)(box.x1 + (cw - lw));
            paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, tmp, font_size, color);
        }
        pen_y = (int16_t)(pen_y + lh + 2);
    }
}

static int16_t input_caret_px(const GuiCtx *ctx, const char *s, uint16_t pos, uint8_t font_size)
{
    if (!s || pos == 0) return 0;
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->caret_x) {
        return ctx->font_backend->caret_x(ctx->font_backend->user, s, pos, font_size);
    }
#else
    (void)font_size;
#endif
    if (ctx && ctx->font) {
        int32_t total = 0;
        for (uint16_t i = 0; i < pos && s[i]; i++) {
            uint8_t ch = (uint8_t)s[i];
            if ((ch & 0xC0u) == 0x80u) continue;
            total += glyph_advance(ctx->font, ch);
        }
        return (int16_t)(total > 32767 ? 32767 : total);
    }
    return (int16_t)(pos * 8);
}

int16_t egui__caret_x(const GuiCtx *ctx, const char *s, uint16_t pos, uint8_t font_size)
{
    return input_caret_px(ctx, s, pos, font_size);
}

static uint16_t count_utf8_cps(const char *s, uint16_t len)
{
    uint16_t cps = 0u;
    for (uint16_t i = 0u; i < len && s[i]; i++) {
        if (((uint8_t)s[i] & 0xC0u) != 0x80u) cps++;
    }
    return cps;
}

static int16_t input_slot_caret_px(const GuiCtx *ctx, const GuiInputSlot *slot, uint16_t pos,
                                   uint8_t font_size)
{
    if (!slot || !slot->buf || pos == 0u) return 0;
    if ((slot->flags & EGUI_INPUT_PASSWORD) != 0u) {
        int16_t sw = input_caret_px(ctx, "*", 1u, font_size);
        if (sw <= 0) sw = 8;
        int32_t total = (int32_t)count_utf8_cps(slot->buf, pos) * (int32_t)sw;
        return (int16_t)(total > 32767 ? 32767 : total);
    }
    return input_caret_px(ctx, slot->buf, pos, font_size);
}

static void paint_mask_stars(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip, int16_t pen_x,
                             int16_t pen_y, uint16_t count, uint8_t font_size, GuiColor color)
{
    if (count == 0u) return;
    int16_t sw = input_caret_px(ctx, "*", 1u, font_size);
    if (sw <= 0) sw = 8;
    char stars[65];
    uint16_t chunk = count < 64u ? count : 64u;
    for (uint16_t i = 0u; i < chunk; i++) stars[i] = '*';
    uint16_t rem = count;
    int16_t x = pen_x;
    while (rem > 0u) {
        uint16_t n = rem < 64u ? rem : 64u;
        stars[n] = '\0';
        paint_str_at(ctx, buf, stride, tile, clip, x, pen_y, stars, font_size, color);
        x = (int16_t)(x + (int16_t)n * sw);
        rem = (uint16_t)(rem - n);
    }
}

static void fill_clipped_argb(GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                              GuiColor color)
{
    if (x1 < clip->x1) x1 = clip->x1;
    if (y1 < clip->y1) y1 = clip->y1;
    if (x2 > clip->x2) x2 = clip->x2;
    if (y2 > clip->y2) y2 = clip->y2;
    if (x1 > x2 || y1 > y2) return;
#if EGUI_COLOR_DEPTH == 32
    uint32_t a = (color >> 24) & 0xFFu;
    if (a == 0u) return;
    uint32_t inv_a = 255u - a;
    uint32_t sr = (color >> 16) & 0xFFu, sg = (color >> 8) & 0xFFu, sb = color & 0xFFu;
    for (int16_t y = y1; y <= y2; y++) {
        GuiColor *row = buf + (int32_t)(y - tile->y1) * stride;
        for (int16_t x = x1; x <= x2; x++) {
            if (a == 255u) {
                row[x - tile->x1] = color;
            } else {
                GuiColor dst = row[x - tile->x1];
                uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
                uint32_t r = (sr * a + dr * inv_a + 127u) / 255u;
                uint32_t g = (sg * a + dg * inv_a + 127u) / 255u;
                uint32_t b = (sb * a + db * inv_a + 127u) / 255u;
                row[x - tile->x1] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }
#else
    for (int16_t y = y1; y <= y2; y++) {
        GuiColor *row = buf + (int32_t)(y - tile->y1) * stride;
        for (int16_t x = x1; x <= x2; x++) row[x - tile->x1] = color;
    }
#endif
}

void egui_paint_input(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                      const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    if (!ctx || !n) return;
    const GuiInputSlot *slot = (const GuiInputSlot *)0;
#if EGUI_DESKTOP
    if (n->input_slot < EGUI_MAX_INPUTS) slot = &ctx->inputs[n->input_slot];
#else
    GuiIdx idx = (GuiIdx)(n - ctx->nodes);
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            slot = &ctx->inputs[i];
            break;
        }
    }
#endif
    if (!slot || !slot->buf) return;

    int16_t inset = (int16_t)(st->pad + st->border_w);
    GuiRect cb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                   (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect c = *clip;
    if (cb.x1 > c.x1) c.x1 = cb.x1;
    if (cb.y1 > c.y1) c.y1 = cb.y1;
    if (cb.x2 < c.x2) c.x2 = cb.x2;
    if (cb.y2 < c.y2) c.y2 = cb.y2;
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t chh = (int16_t)(cb.y2 - cb.y1 + 1);
    int16_t pen_y = (int16_t)(cb.y1 + (chh - lh) / 2);
    if (pen_y < cb.y1) pen_y = cb.y1;
    int16_t pen_x = (int16_t)(cb.x1 - slot->scroll_x);

    bool focused = ((n->state & ST_FOCUSED) != 0) &&
                   (ctx->focused_node < ctx->node_count) &&
                   (&ctx->nodes[ctx->focused_node] == n);
    bool masked = ((slot->flags & EGUI_INPUT_PASSWORD) != 0u);
#if EGUI_DESKTOP
    bool has_ime = focused && (ctx->ime_comp[0] != '\0');
#else
    bool has_ime = false;
#endif

    if (focused && slot->sel_anchor != slot->caret) {
        uint16_t a = slot->sel_anchor < slot->caret ? slot->sel_anchor : slot->caret;
        uint16_t b = slot->sel_anchor > slot->caret ? slot->sel_anchor : slot->caret;
        int16_t sx1 = (int16_t)(pen_x + input_slot_caret_px(ctx, slot, a, st->font_size));
        int16_t sx2 = (int16_t)(pen_x + input_slot_caret_px(ctx, slot, b, st->font_size) - 1);
#if EGUI_COLOR_DEPTH == 32
        GuiColor sel_c = 0x553B82F6u;
#else
        GuiColor sel_c = 0x331Eu;
#endif
        fill_clipped_argb(buf, stride, tile, &c, sx1, pen_y, sx2, (int16_t)(pen_y + lh - 1), sel_c);
    }

    if (slot->len > 0 || has_ime) {
        if (!has_ime) {
            if (masked) {
                paint_mask_stars(ctx, buf, stride, tile, &c, pen_x, pen_y,
                                 count_utf8_cps(slot->buf, slot->len), st->font_size,
                                 st->text_color);
            } else {
                paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, slot->buf,
                             st->font_size, st->text_color);
            }
        }
#if EGUI_DESKTOP
        else {
            if (masked) {
                paint_mask_stars(ctx, buf, stride, tile, &c, pen_x, pen_y,
                                 count_utf8_cps(slot->buf, slot->caret), st->font_size,
                                 st->text_color);
            } else {
                char prefix[512];
                uint16_t plen = slot->caret < (uint16_t)(sizeof(prefix) - 1)
                                    ? slot->caret
                                    : (uint16_t)(sizeof(prefix) - 1);
                for (uint16_t i = 0; i < plen; i++) prefix[i] = slot->buf[i];
                prefix[plen] = '\0';
                paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, prefix,
                             st->font_size, st->text_color);
            }
            int16_t cx = (int16_t)(pen_x + input_slot_caret_px(ctx, slot, slot->caret, st->font_size));
            int16_t ime_w = 0, ime_h = 0;
            egui_measure_text(ctx, ctx->ime_comp, st->font_size, &ime_w, &ime_h);
            paint_str_at(ctx, buf, stride, tile, &c, cx, pen_y, ctx->ime_comp,
                         st->font_size, st->text_color);
            fill_clipped_argb(buf, stride, tile, &c, cx, (int16_t)(pen_y + lh - 1),
                              (int16_t)(cx + ime_w - 1), (int16_t)(pen_y + lh - 1), st->text_color);
            if (slot->caret < slot->len) {
                if (masked) {
                    paint_mask_stars(ctx, buf, stride, tile, &c, (int16_t)(cx + ime_w), pen_y,
                                     count_utf8_cps(slot->buf + slot->caret,
                                                    (uint16_t)(slot->len - slot->caret)),
                                     st->font_size, st->text_color);
                } else {
                    paint_str_at(ctx, buf, stride, tile, &c, (int16_t)(cx + ime_w), pen_y,
                                 slot->buf + slot->caret, st->font_size, st->text_color);
                }
            }
        }
#endif
    } else if (slot->placeholder && slot->placeholder[0]) {
#if EGUI_COLOR_DEPTH == 32
        GuiColor ph_c = (st->text_color & 0x00FFFFFFu) | 0x80000000u;
#else
        GuiColor ph_c = 0x8410u;
#endif
        paint_str_at(ctx, buf, stride, tile, &c, cb.x1, pen_y, slot->placeholder,
                     st->font_size, ph_c);
    }

    if (focused) {
        int16_t cx = (int16_t)(pen_x + input_slot_caret_px(ctx, slot, slot->caret, st->font_size));
#if EGUI_DESKTOP
        if (has_ime) {
            int16_t ime_w = 0, ime_h = 0;
            egui_measure_text(ctx, ctx->ime_comp, st->font_size, &ime_w, &ime_h);
            cx = (int16_t)(cx + ime_w);
        }
#endif
        fill_clipped_argb(buf, stride, tile, &c, cx, (int16_t)(pen_y + 1),
                          (int16_t)(cx + 1), (int16_t)(pen_y + lh - 2), st->text_color);
    }
}