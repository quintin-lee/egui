/*
 * egui_font.c - 1bpp / 4bpp A4 packed bitmap text (ASCII & sparse Unicode), integer only.
 *
 * Glyphs live in flash; a codepoint outside the baked range or sparse table
 * falls back to '?' so a stray byte can never read past the tables.
 *
 * Two font engines sit behind this file:
 *  - the built-in bitmap font (GuiFont), baked by tools/font2c.py: either
 *    1bpp mono or 4bpp A4 anti-aliased glyphs, addressed via dense ASCII
 *    range or sorted UTF-32 codepoints[];
 *  - an optional desktop vector backend (EguiFontBackend, implemented in
 *    egui_font_ft.c on FreeType) reached through ctx->font_backend.  Every
 *    measure/paint entry point here prefers the backend when it is attached
 *    and its callback is present, and falls back to the bitmap path when it
 *    is not, so non-desktop builds keep working unchanged.
 */
#include "core/egui_internal.h"

/* NUL-safe single-codepoint UTF-8 decoder (rejects overlong, surrogate, and >U+10FFFF). */
static uint32_t next_utf8_cp(const char *s, uint16_t *out_len)
{
    uint8_t b0 = (uint8_t)s[0];
    if (b0 < 0x80u) {
        *out_len = 1u;
        return (uint32_t)b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && ((uint8_t)s[1] & 0xC0u) == 0x80u) {
        uint32_t cp = (((uint32_t)(b0 & 0x1Fu)) << 6) | (uint32_t)((uint8_t)s[1] & 0x3Fu);
        if (cp >= 0x80u) {
            *out_len = 2u;
            return cp;
        }
    } else if ((b0 & 0xF0u) == 0xE0u && ((uint8_t)s[1] & 0xC0u) == 0x80u &&
               ((uint8_t)s[2] & 0xC0u) == 0x80u) {
        uint32_t cp = (((uint32_t)(b0 & 0x0Fu)) << 12) |
                      (((uint32_t)((uint8_t)s[1] & 0x3Fu)) << 6) |
                      (uint32_t)((uint8_t)s[2] & 0x3Fu);
        if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
            *out_len = 3u;
            return cp;
        }
    } else if ((b0 & 0xF8u) == 0xF0u && ((uint8_t)s[1] & 0xC0u) == 0x80u &&
               ((uint8_t)s[2] & 0xC0u) == 0x80u && ((uint8_t)s[3] & 0xC0u) == 0x80u) {
        uint32_t cp =
            (((uint32_t)(b0 & 0x07u)) << 18) | (((uint32_t)((uint8_t)s[1] & 0x3Fu)) << 12) |
            (((uint32_t)((uint8_t)s[2] & 0x3Fu)) << 6) | (uint32_t)((uint8_t)s[3] & 0x3Fu);
        if (cp >= 0x10000u && cp <= 0x10FFFFu) {
            *out_len = 4u;
            return cp;
        }
    }
    *out_len = 1u;
    return (uint32_t)'?';
}

/**
 * Binary search a sorted sparse Unicode codepoint array `cps[0..count)` for `cp`.
 * @return Matching glyph slot index, or `-1` if `cp` is absent from the subset.
 */
static int32_t sparse_cp_lookup(const uint32_t *cps, uint16_t count, uint32_t cp)
{
    uint32_t lo = 0u;
    uint32_t hi = (uint32_t)count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint32_t v = cps[mid];
        if (v == cp) return (int32_t)mid;
        if (v < cp)
            lo = mid + 1u;
        else
            hi = mid;
    }
    return -1;
}

/**
 * Resolve Unicode codepoint `cp` to a glyph slot in `f`, falling back to `'?'` if missing.
 * Supports both dense range fonts (`first_code..last_code`) and sparse Unicode subsets.
 */
static int32_t font_find_slot(const GuiFont *f, uint32_t cp)
{
    if (!f) return -1;
    if (f->codepoints && f->glyph_count > 0u) {
        int32_t slot = sparse_cp_lookup(f->codepoints, f->glyph_count, cp);
        if (slot < 0 && cp != (uint32_t)'?') {
            slot = sparse_cp_lookup(f->codepoints, f->glyph_count, (uint32_t)'?');
        }
        return slot;
    }
    if (cp < (uint32_t)f->first_code || cp > (uint32_t)f->last_code) cp = (uint32_t)'?';
    if (cp < (uint32_t)f->first_code || cp > (uint32_t)f->last_code) return -1;
    return (int32_t)(cp - (uint32_t)f->first_code);
}

/** Return horizontal advance in pixels for glyph `slot` (defaults to `f->max_width` if missing). */
static uint16_t font_slot_advance(const GuiFont *f, int32_t slot)
{
    if (!f) return 0u;
    if (slot < 0 || !f->adv) return (uint16_t)f->max_width;
    return f->adv[slot];
}

/** Read the byte offset of glyph `slot` within `f->glyphs[]` (`rows32` for large fonts). */
static uint32_t font_row_off(const GuiFont *f, uint32_t slot)
{
    if (f->rows32) return f->rows32[slot];
    if (f->rows) return (uint32_t)f->rows[slot];
    return 0u;
}

/**
 * Measure total pixel advance of UTF-8 string `s` using static bitmap font `f`.
 * @param f  Bitmap font descriptor.
 * @param s  NUL-terminated UTF-8 string.
 * @return   Horizontal pixel width (`0` if `f` or `s` is NULL).
 */
uint16_t egui_text_width(const GuiFont *f, const char *s)
{
    if (!f || !s) return 0u;
    int32_t total = 0;
    const char *p = s;
    while (*p) {
        uint16_t len = 1u;
        uint32_t cp = next_utf8_cp(p, &len);
        int32_t slot = font_find_slot(f, cp);
        total += font_slot_advance(f, slot);
        if (total >= 32767) return 32767u;
        p += len;
    }
    return (uint16_t)total;
}

/*
 * glyph_cov - read pixel coverage (0..255) for glyph slot `slot` at (gx, gy).
 * Supports both 1bpp mono (0 or 255) and 4bpp A4 (nib * 17 -> 0..255).
 */
static uint8_t glyph_cov(const GuiFont *f, int32_t slot, uint8_t gx, uint8_t gy)
{
    if (!f || !f->glyphs || slot < 0) return 0u;
    if (gx >= f->max_width || gy >= f->height) return 0u;
    uint32_t off = font_row_off(f, (uint32_t)slot);
    uint32_t end = font_row_off(f, (uint32_t)slot + 1u);
    if (f->bpp == 4u) {
        uint32_t wbytes = ((uint32_t)f->max_width + 1u) / 2u;
        uint32_t idx = off + (uint32_t)gy * wbytes + (uint32_t)(gx >> 1);
        if (idx >= end) return 0u;
        uint8_t byte = f->glyphs[idx];
        uint8_t nib = (gx & 1u) ? (uint8_t)(byte & 0x0Fu) : (uint8_t)(byte >> 4);
        return (uint8_t)(nib * 17u);
    }
    uint32_t wbytes = ((uint32_t)f->max_width + 7u) / 8u;
    uint32_t idx = off + (uint32_t)gy * wbytes + (uint32_t)(gx >> 3);
    if (idx >= end) return 0u;
    return ((f->glyphs[idx] >> (7u - (gx & 7u))) & 1u) ? 255u : 0u;
}

/**
 * Rasterize NUL-terminated UTF-8 string `s` at `(pen_x, pen_y)` using static bitmap font `f`.
 * Supports 1bpp mono and 4bpp A4 anti-aliased glyphs, plus desktop GPU/HiDPI pixel emission.
 */
static void blit_bitmap_str(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            int16_t pen_x, int16_t pen_y, const char *s, GuiColor color,
                            const GuiFont *f)
{
    if (!buf || !tile || !clip || !f || !f->glyphs || !s || !s[0]) return;
#if EGUI_DESKTOP
    bool is_gpu = (egui__gpu_backend() != (const GuiRenderBackend *)0);
    bool sw_direct = !is_gpu && !egui__dpi_active();
#else
    bool is_gpu = false;
    bool sw_direct = true;
#endif
    if ((!is_gpu && stride <= 0) || tile->x1 > tile->x2 || tile->y1 > tile->y2) return;
    GuiRect c = *clip;
    if (tile->x1 > c.x1) c.x1 = tile->x1;
    if (tile->y1 > c.y1) c.y1 = tile->y1;
    if (tile->x2 < c.x2) c.x2 = tile->x2;
    if (tile->y2 < c.y2) c.y2 = tile->y2;
    if (sw_direct) {
        int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
        if (stride_max_x < c.x2) c.x2 = egui__clamp_i16(stride_max_x);
    }
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t th = (int16_t)f->height;
    const char *p = s;
    while (*p) {
        if (pen_x > c.x2) break;
        uint16_t len = 1u;
        uint32_t cp = next_utf8_cp(p, &len);
        int32_t slot = font_find_slot(f, cp);
        if (slot >= 0) {
            for (int16_t gy = 0; gy < th; gy++) {
                int16_t sy = (int16_t)(pen_y + gy);
                if (sy < c.y1) continue;
                if (sy > c.y2) break;
#if EGUI_DESKTOP
                if (egui__gpu_backend() || egui__dpi_active()) {
                    for (uint8_t gx = 0; gx < f->max_width; gx++) {
                        int16_t sx = (int16_t)(pen_x + gx);
                        if (sx < c.x1) continue;
                        if (sx > c.x2) break;
                        uint8_t cov = glyph_cov(f, slot, gx, (uint8_t)gy);
                        if (cov == 0u) continue;
                        GuiColor pc = color;
#if EGUI_COLOR_DEPTH == 32
                        if (cov < 255u) {
                            uint32_t sa = (color >> 24) & 0xFFu;
                            uint32_t ea = (sa * (uint32_t)cov + 127u) / 255u;
                            if (ea == 0u) continue;
                            pc = (color & 0x00FFFFFFu) | (ea << 24);
                        }
#endif
                        egui__put_px_clipped(buf, stride, tile, &c, sx, sy, pc);
                    }
                    continue;
                }
#endif
                GuiColor *row = buf + (int32_t)(sy - tile->y1) * stride;
                for (uint8_t gx = 0; gx < f->max_width; gx++) {
                    int16_t sx = (int16_t)(pen_x + gx);
                    if (sx < c.x1) continue;
                    if (sx > c.x2) break;
                    uint8_t cov = glyph_cov(f, slot, gx, (uint8_t)gy);
                    if (cov == 255u) {
#if EGUI_COLOR_DEPTH == 32
                        row[sx - tile->x1] = egui__color_blend(row[sx - tile->x1], color, 255u);
#else
                        row[sx - tile->x1] = color;
#endif
                    } else if (cov > 0u) {
                        row[sx - tile->x1] = egui__color_blend(row[sx - tile->x1], color, cov);
                    }
                }
            }
        }
        pen_x = (int16_t)(pen_x + (int16_t)font_slot_advance(f, slot));
        p += len;
    }
}

/**
 * Paint single-line node label `n->text` clipped inside `n`'s padding box using bitmap font `f`,
 * honoring CSS `text-align` and vertical centering.
 */
static void paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st, const GuiFont *f)
{
    if (!buf || !tile || !clip || !n || !st || !f || !n->text || !n->text[0]) return;

    int16_t ins_x = (int16_t)(st->pad_x + st->border_w);
    int16_t ins_y = (int16_t)(st->pad + st->border_w);
    GuiRect cb = {(int16_t)(n->x + ins_x), (int16_t)(n->y + ins_y),
                  (int16_t)(n->x + n->w - 1 - ins_x), (int16_t)(n->y + n->h - 1 - ins_y)};
    GuiRect c = *clip;
    if (cb.x1 > c.x1) c.x1 = cb.x1;
    if (cb.y1 > c.y1) c.y1 = cb.y1;
    if (cb.x2 < c.x2) c.x2 = cb.x2;
    if (cb.y2 < c.y2) c.y2 = cb.y2;
    if (tile->x1 > c.x1) c.x1 = tile->x1;
    if (tile->y1 > c.y1) c.y1 = tile->y1;
    if (tile->x2 < c.x2) c.x2 = tile->x2;
    if (tile->y2 < c.y2) c.y2 = tile->y2;
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t th = (int16_t)f->height;
    int16_t tw = (int16_t)egui_text_width(f, n->text);
    int16_t cw = (int16_t)(cb.x2 - cb.x1 + 1);
    int16_t chh = (int16_t)(cb.y2 - cb.y1 + 1);
    uint8_t ta = st->text_align;
    if (ta == TEXT_ALIGN_AUTO) ta = (n->tag == TAG_BTN) ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT;
    int16_t pen_x = cb.x1;
    if (ta == TEXT_ALIGN_CENTER && tw < cw)
        pen_x = (int16_t)(cb.x1 + (cw - tw) / 2);
    else if (ta == TEXT_ALIGN_RIGHT && tw < cw)
        pen_x = (int16_t)(cb.x1 + (cw - tw));
    int16_t pen_y = (int16_t)(cb.y1 + (chh - th) / 2);
    if (pen_y < cb.y1 && n->tag != TAG_BTN) pen_y = cb.y1;

    blit_bitmap_str(buf, stride, tile, &c, pen_x, pen_y, n->text, st->text_color, f);
}

/*
 * has_newline_text - does a string contain any newline?
 *
 * s: NUL-terminated string (NULL-safe).
 *
 * Scans for '\n' only.  Callers use this to decide between the single-line
 * text path and the multi-line (wrapped) text path; the wrapped path
 * treats '\n' as a hard break.
 */
static bool has_newline_text(const char *s)
{
    if (!s) return false;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') return true;
    }
    return false;
}

/*
 * utf8_cp_bytes - length (in bytes) of the UTF-8 codepoint at `p`,
 * desktop-only (the embedded profile is ASCII).
 *
 * p: pointer at a codepoint start (ASCII or UTF-8 lead byte); NUL gives 0.
 *
 * The lead byte selects 1..4 bytes; a truncated sequence returns the
 * number of well-formed bytes available (>= 1), so callers never read
 * past the string.
 */
#if EGUI_DESKTOP
static uint16_t utf8_cp_bytes(const char *p)
{
    unsigned char b = (unsigned char)p[0];
    if (b == 0u) return 0u;
    if ((b & 0x80u) == 0u) return 1u;
    uint16_t len = 1u;
    if ((b & 0xE0u) == 0xC0u)
        len = 2u;
    else if ((b & 0xF0u) == 0xE0u)
        len = 3u;
    else if ((b & 0xF8u) == 0xF0u)
        len = 4u;
    for (uint16_t i = 1u; i < len; i++) {
        if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) return i;
    }
    return len;
}
#endif

/*
 * measure_cp_w - pixel width of the codepoint at `p`.
 *
 * ctx: context (font backend / bitmap font); p: codepoint start.
 * byte_len: OUT, byte length of the codepoint (1 on the bitmap path,
 *      UTF-8 length on the backend path; truncated-sequence length when
 *      the input is malformed).
 * font_size: vector font size in pixels (backend only; the bitmap font is
 *      fixed-size, so the parameter is unused there).
 *
 * Prefers the desktop vector backend (measure callback, called with a
 * NUL-terminated copy in a 8-byte scratch buffer — enough for the 4 UTF-8
 * bytes + NUL) and falls back to the bitmap font's glyph_advance, or a
 * conservative 8 px when no font is attached at all.
 */
static int16_t measure_cp_w(const GuiCtx *ctx, const char *p, uint16_t *byte_len, uint8_t font_size)
{
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->measure) {
        uint16_t len = utf8_cp_bytes(p);
        char tmp[8];
        for (uint16_t i = 0; i < len && i < 7u; i++)
            tmp[i] = p[i];
        tmp[len < 7u ? len : 7u] = '\0';
        int16_t tw = 0, th = 0;
        ctx->font_backend->measure(ctx->font_backend->user, tmp, font_size, &tw, &th);
        *byte_len = len;
        return tw;
    }
#else
    (void)font_size;
#endif
    if (ctx && ctx->font) {
        uint16_t len = 1u;
        uint32_t cp = next_utf8_cp(p, &len);
        int32_t slot = font_find_slot(ctx->font, cp);
        *byte_len = len;
        return (int16_t)font_slot_advance(ctx->font, slot);
    }
    *byte_len = 1u;
    return 8;
}

/*
 * next_wrapped_line - produce the next visual line of a wrapping text block.
 *
 * ctx: context (font backend / bitmap font for codepoint widths).
 * p_cursor: IN/OUT cursor into the string; on return it points just past
 *      the produced line ('\n' consumed when it ends a line).
 * font_size: vector font size in pixels (ignored on the bitmap path).
 * max_w: maximum line width in pixels (a value <= 0 clamps to 1).
 * out_start: OUT pointer to the line's first byte.
 * out_bytes: OUT byte length of the line (excluding the newline).
 * out_w: OUT measured width of the line.
 *
 * Returns false only at the end of the string.  Line breaking rules:
 *  - a codepoint that would push the line past max_w starts a break;
 *  - trailing spaces at the break position are consumed, so a line never
 *    ends in spaces;
 *  - multi-byte (UTF-8 / non-ASCII) codepoints break after themselves
 *    rather than mid-sequence, keeping byte alignment intact (is_mb);
 *  - '\n' is a hard break, ending the line immediately.
 *
 * The state machine tracks: nonspace_end/nonspace_w (end of the last run
 * of non-space bytes), break_end/break_next (a candidate break recorded
 * when entering a trailing-space run, or right after a multi-byte char)
 * and in_trailing_space (whether the break candidate comes from a space
 * run).  All three candidates lose to "break right here" when the width
 * overflows, which keeps long unbroken words cutting at max_w instead of
 * overflowing.
 */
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

    // State machine: one pass over the line's bytes, tracking where the
    // last safe break point was so an overflowing codepoint can be
    // deferred to the next visual line without overflowing the current one.
    //
    // - nonspace_end / nonspace_w: end of the last run of non-space bytes
    //   (i.e. the byte just before the most recent space run finished, or
    //   the byte right after the last multi-byte char seen).  This is the
    //   preferred break position when the next codepoint overflows: it
    //   leaves no trailing space at the line end.
    //
    // - break_end / break_w: the most recent recorded safe break point.
    //   When entering a trailing-space run it is set to the end of the
    //   preceding word (nonspace_end), so the produced line does not
    //   carry trailing spaces; for a multi-byte char it is set to the
    //   char's end byte (UTF-8 must break at char boundaries, not
    //   mid-sequence).  NULL means "no safe break yet".
    //
    // - in_trailing_space: whether we are currently inside a run of
    //   spaces; the first space of a run records break_end = the byte
    //   just before the run started (i.e. end of the preceding word).
    //   break_next is updated on every space to "past the current run",
    //   so when we break we resume after all the spaces.
    while (*p && *p != '\n') {
        uint16_t cp_len = 0;
        int16_t cp_w = measure_cp_w(ctx, p, &cp_len, font_size);
        bool is_space = (cp_len == 1u && *p == ' ');
        bool is_mb = (cp_len > 1u || (unsigned char)*p >= 0x80u);

        // Overflow check: the next codepoint would push the line past
        // max_w.  Pick the best break point in priority order:
        // 1. If we are on a space, consume all trailing spaces and break
        //    at the last non-space byte (the space belongs to the next
        //    line, not this one).
        // 2. If we have a recorded safe break (space-run or multi-byte
        //    boundary), break there and resume at break_next.
        // 3. Otherwise break right here (a long unbroken word is cut
        //    mid-word, which is the only option that fits max_w).
        if (p > start && (int32_t)cur_w + (int32_t)cp_w > (int32_t)max_w) {
            if (is_space) {
                /* consume trailing spaces across line break */
                const char *sp = p + cp_len;
                while (*sp == ' ')
                    sp++;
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

        // No overflow: absorb this codepoint into the current line.
        cur_w = (int16_t)(cur_w + cp_w);
        p += cp_len;
        if (is_space) {
            // Enter (or continue) a trailing-space run.  The first space
            // of the run records the break point (end of the preceding
            // word); later spaces only advance break_next.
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
            // Multi-byte chars must break at their end, not mid-sequence.
            // Record a candidate break right after this char so an
            // overflow on the *next* char can snap back to this boundary.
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

/*
 * egui_measure_text_wrapped - size of a wrapped text block (public API).
 *
 * ctx: context (font backend / bitmap font).
 * s: text; font_size: vector font size in pixels.
 * max_w: wrap width in pixels.
 * w, h: OUT; either may be NULL (only the requested dimension is written).
 *
 * Walks the block line by line with next_wrapped_line; the returned width
 * is the widest line and the height is lines * line height
 * (egui_font_line_height, minimum 14 px when the font is unattached).
 * Empty/NULL input measures as 0x0.
 */
void egui_measure_text_wrapped(const GuiCtx *ctx, const char *s, uint8_t font_size, int16_t max_w,
                               int16_t *w, int16_t *h)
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

/*
 * egui_paint_text - public single-line text painter (bitmap font).
 *
 * Called from egui_draw.c, which owns the ctx and its font pointer; the
 * font is passed in explicitly (f) because the caller may hold a node
 * while the context's default font is being swapped.
 *
 * buf, stride: tile buffer and row pitch.
 * tile: tile being rendered; clip: global clip window.
 * n: node; st: resolved CSS; f: font tables.
 *
 * Delegates to paint_text (single line, alignment-aware, no wrapping).
 */
/* called from egui_draw.c, which owns the ctx and its font pointer */
void egui_paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st, const GuiFont *f)
{
    paint_text(buf, stride, tile, clip, n, st, f);
}

/*
 * egui_font_line_height - line height of the active font engine (public API).
 *
 * ctx: context; font_size: vector font size in pixels.
 *
 * Prefers the desktop backend's line_height callback; falls back to the
 * bitmap font's height; a fontless ctx estimates font_size itself (or 14 px
 * when font_size is 0).
 */
int16_t egui_font_line_height(const GuiCtx *ctx, uint8_t font_size)
{
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->line_height) {
        return ctx->font_backend->line_height(ctx->font_backend->user, font_size);
    }
#endif
    if (ctx && ctx->font) return (int16_t)ctx->font->height;
    uint8_t px = (uint8_t)(font_size & EGUI_FONT_SIZE_MASK);
    return px ? (int16_t)px : 14;
}

/*
 * egui_measure_text - single-line size of a string (public API).
 *
 * ctx: context; s: string (empty/NULL measures 0x0); font_size: vector
 *      font size in pixels (unused on the bitmap path).
 * w, h: OUT width/height in pixels; either may be NULL.
 *
 * Prefers the desktop backend's measure callback (UTF-8, full widths), then
 * the bitmap font (advance sum + fixed height).
 */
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

/*
 * egui_paint_text_ex - paint a node's label with the active font engine.
 *
 * ctx: context (font backend / bitmap font); buf, stride: tile buffer and
 *      row pitch; tile: tile being rendered; clip: global clip window.
 * n: node whose n->text is painted; st: resolved CSS.
 *
 * Routing rules:
 *  - white-space:normal, or any text containing a newline, always takes
 *    the wrapped path (egui_paint_str_wrapped) so multi-line text renders
 *    regardless of engine;
 *  - otherwise a desktop backend with a paint callback renders the whole
 *    line in one call (measure + position + paint, alignment-aware like
 *    paint_text), falling back to the bitmap paint_text when no backend
 *    is attached.
 */
void egui_paint_text_ex(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    if (!ctx || !n->text || !n->text[0]) return;
    if (st->white_space == WHITE_SPACE_NORMAL || has_newline_text(n->text)) {
        int16_t ins_x = (int16_t)(st->pad_x + st->border_w);
        int16_t ins_y = (int16_t)(st->pad + st->border_w);
        GuiRect cb = {(int16_t)(n->x + ins_x), (int16_t)(n->y + ins_y),
                      (int16_t)(n->x + n->w - 1 - ins_x), (int16_t)(n->y + n->h - 1 - ins_y)};
        uint8_t ta = st->text_align;
        if (ta == TEXT_ALIGN_AUTO) ta = (n->tag == TAG_BTN) ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT;
        egui_paint_str_wrapped(ctx, buf, stride, tile, clip, cb, n->text, st->font_size,
                               st->text_color, ta);
        return;
    }
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->paint && n->text && n->text[0]) {
        int16_t ins_x = (int16_t)(st->pad_x + st->border_w);
        int16_t ins_y = (int16_t)(st->pad + st->border_w);
        GuiRect cb = {(int16_t)(n->x + ins_x), (int16_t)(n->y + ins_y),
                      (int16_t)(n->x + n->w - 1 - ins_x), (int16_t)(n->y + n->h - 1 - ins_y)};
        GuiRect c = *clip;
        if (cb.x1 > c.x1) c.x1 = cb.x1;
        if (cb.y1 > c.y1) c.y1 = cb.y1;
        if (cb.x2 < c.x2) c.x2 = cb.x2;
        if (cb.y2 < c.y2) c.y2 = cb.y2;
        if (c.x1 > c.x2 || c.y1 > c.y2) return;

        int16_t tw = 0, th = 0;
        egui_measure_text(ctx, n->text, st->font_size, &tw, &th);
        int16_t cw = (int16_t)(cb.x2 - cb.x1 + 1);
        int16_t chh = (int16_t)(cb.y2 - cb.y1 + 1);
        uint8_t ta = st->text_align;
        if (ta == TEXT_ALIGN_AUTO) ta = (n->tag == TAG_BTN) ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT;
        int16_t pen_x = cb.x1;
        if (ta == TEXT_ALIGN_CENTER && tw < cw)
            pen_x = (int16_t)(cb.x1 + (cw - tw) / 2);
        else if (ta == TEXT_ALIGN_RIGHT && tw < cw)
            pen_x = (int16_t)(cb.x1 + (cw - tw));
        int16_t pen_y = (int16_t)(cb.y1 + (chh - th) / 2);
        if (pen_y < cb.y1 && n->tag != TAG_BTN) pen_y = cb.y1;
        ctx->font_backend->paint(ctx->font_backend->user, buf, stride, tile, &c, pen_x, pen_y,
                                 n->text, st->font_size, st->text_color);
        return;
    }
#endif
    paint_text(buf, stride, tile, clip, n, st, ctx ? ctx->font : (const GuiFont *)0);
}

/*
 * paint_bitmap_str_at - rasterize a string with the bitmap font at an
 * explicit pen position.
 *
 * buf, stride: tile buffer and row pitch; tile: tile being rendered;
 * clip: global clip window (both combined; pixels outside are skipped).
 * pen_x, pen_y: top-left pen in screen coordinates.
 * s: NUL-terminated string; color: ink color; f: font tables.
 *
 * Same per-glyph blit loop as paint_text but with a caller-supplied pen
 * and color (no alignment / content-box logic); the pen advances by
 * glyph_advance and the loop stops when the next glyph starts past the
 * clip's right edge.  Out-of-range codepoints fall back to '?'.
 */
static void paint_bitmap_str_at(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                const GuiRect *clip, int16_t pen_x, int16_t pen_y, const char *s,
                                GuiColor color, const GuiFont *f)
{
    blit_bitmap_str(buf, stride, tile, clip, pen_x, pen_y, s, color, f);
}

/*
 * paint_str_at - paint a string at an explicit pen with the active engine.
 *
 * ctx: context (font backend / bitmap font).
 * buf, stride: tile buffer and row pitch; tile: tile being rendered;
 * clip: global clip window.
 * pen_x, pen_y: top-left pen in screen coordinates.
 * s: string; font_size: vector font size in pixels; color: ink color.
 *
 * Desktop backend with a paint callback is preferred (UTF-8 vector text);
 * otherwise the bitmap font paints via paint_bitmap_str_at (a fontless
 * ctx with empty input is a no-op).
 */
static void paint_str_at(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                         const GuiRect *clip, int16_t pen_x, int16_t pen_y, const char *s,
                         uint8_t font_size, GuiColor color)
{
    if (!s || !s[0]) return;
#if EGUI_DESKTOP
    if (ctx && ctx->font_backend && ctx->font_backend->paint) {
        ctx->font_backend->paint(ctx->font_backend->user, buf, stride, tile, clip, pen_x, pen_y, s,
                                 font_size, color);
        return;
    }
#else
    (void)font_size;
#endif
    if (ctx && ctx->font) {
        paint_bitmap_str_at(buf, stride, tile, clip, pen_x, pen_y, s, color, ctx->font);
    }
}

/*
 * egui__cp_width - public accessor for measure_cp_w (used by the input
 * widget in egui.c to size selection rectangles).
 *
 * ctx, p, byte_len, font_size: as measure_cp_w.  Returns the codepoint's
 * pixel width and stores its byte length in *byte_len.
 */
int16_t egui__cp_width(const GuiCtx *ctx, const char *p, uint16_t *byte_len, uint8_t font_size)
{
    return measure_cp_w(ctx, p, byte_len, font_size);
}

/*
 * egui__paint_str_at - public wrapper for paint_str_at (cross-translation-
 * unit entry point; the static version is internal to this file).
 *
 * All parameters as paint_str_at.
 */
void egui__paint_str_at(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, int16_t pen_x, int16_t pen_y, const char *s,
                        uint8_t font_size, GuiColor color)
{
    paint_str_at(ctx, buf, stride, tile, clip, pen_x, pen_y, s, font_size, color);
}

/*
 * egui_paint_str_in_rect - paint a single line of text inside a box
 * (public API).
 *
 * ctx: context; buf, stride: tile buffer and row pitch; tile: tile being
 *      rendered; clip: global clip window.
 * box: target rect (the text is positioned within it); text: string;
 *      font_size: vector font size in pixels; color: ink; text_align:
 *      LEFT/CENTER/RIGHT.
 *
 * The line is measured (egui_measure_text), then centered/right-aligned
 * inside the box's width when it fits, vertically centered when the box is
 * taller than one line height.  Painting itself goes through paint_str_at
 * (backend or bitmap).  No-op when the box does not intersect the clip.
 */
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
    if (text_align == TEXT_ALIGN_CENTER && tw < cw)
        pen_x = (int16_t)(box.x1 + (cw - tw) / 2);
    else if (text_align == TEXT_ALIGN_RIGHT && tw < cw)
        pen_x = (int16_t)(box.x1 + (cw - tw));
    int16_t pen_y = (int16_t)(box.y1 + (chh - th) / 2);
    if (pen_y < box.y1) pen_y = box.y1;
    paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, text, font_size, color);
}

/*
 * egui_paint_str_wrapped - paint a multi-line wrapped text block in a box
 * (public API).
 *
 * ctx: context; buf, stride: tile buffer and row pitch; tile: tile being
 *      rendered; clip: global clip window.
 * box: wrap rect; text: string; font_size: vector font size in pixels;
 *      color: ink; text_align: LEFT/CENTER/RIGHT (applied per visual line
 *      when the line is narrower than the box).
 *
 * Lines are produced by next_wrapped_line against the box's inner width
 * and painted top-down by paint_str_at with one line-height plus 2 px
 * leading per line.  A single short line is vertically centered when the
 * box is taller than one line height (the multi-line block always starts
 * at the box's top).  Each line is copied into a 256-byte scratch buffer
 * (tmp) so the backend only sees a NUL-terminated fragment; lines that
 * fall past the clip stop the loop.
 */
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

    int32_t pen_y = box.y1;
    if (tot_h > 0 && tot_h <= lh && chh > lh) {
        pen_y = (int32_t)box.y1 + (chh - lh) / 2;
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
            if (copy_n < lb) {
                while (copy_n > 0u && ((uint8_t)ls[copy_n] & 0xC0u) == 0x80u)
                    copy_n--;
            }
            for (uint16_t i = 0; i < copy_n; i++)
                tmp[i] = ls[i];
            tmp[copy_n] = '\0';
            int16_t pen_x = box.x1;
            if (text_align == TEXT_ALIGN_CENTER && lw < cw)
                pen_x = (int16_t)(box.x1 + (cw - lw) / 2);
            else if (text_align == TEXT_ALIGN_RIGHT && lw < cw)
                pen_x = (int16_t)(box.x1 + (cw - lw));
            paint_str_at(ctx, buf, stride, tile, &c, pen_x, (int16_t)pen_y, tmp, font_size, color);
        }
        pen_y += (int32_t)lh + 2;
    }
}

/*
 * input_caret_px - x offset (pixels) of the caret at byte position `pos`
 * in input buffer `s`.
 *
 * ctx: context; s: NUL-terminated buffer; pos: caret position in bytes.
 *      (0-based; counting only codepoint starts, continuation bytes of
 *      UTF-8 sequences are skipped.)
 * font_size: vector font size in pixels (backend only).
 *
 * Desktop backend's caret_x callback is preferred; the bitmap path sums
 * per-codepoint advances up to `pos` (saturating at 32767).  A fontless
 * ctx estimates 8 px per position.  Used by egui_paint_input to place the
 * caret and selection rectangle.
 */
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
        uint16_t i = 0u;
        while (i < pos && s[i]) {
            uint16_t len = 1u;
            uint32_t cp = next_utf8_cp(&s[i], &len);
            if ((uint32_t)i + len > pos) break;
            int32_t slot = font_find_slot(ctx->font, cp);
            total += (int32_t)font_slot_advance(ctx->font, slot);
            if (total >= 32767) return 32767;
            i = (uint16_t)(i + len);
        }
        return (int16_t)total;
    }
    int32_t total = 0;
    for (uint16_t i = 0u; i < pos && s[i]; i++) {
        if (((uint8_t)s[i] & 0xC0u) != 0x80u) total += 8;
        if (total >= 32767) return 32767;
    }
    return (int16_t)total;
}

/*
 * egui__caret_x - public accessor for input_caret_px (used by the input
 * widget in egui.c to convert a caret byte position to a pixel x).
 *
 * All parameters as input_caret_px.
 */
int16_t egui__caret_x(const GuiCtx *ctx, const char *s, uint16_t pos, uint8_t font_size)
{
    return input_caret_px(ctx, s, pos, font_size);
}

/*
 * count_utf8_cps - number of UTF-8 codepoints in the first `len` bytes of
 * `s` (stops early at NUL).
 *
 * Counts bytes that are not continuation bytes ((b & 0xC0) != 0x80), so
 * a truncated tail sequence counts as one (it is still a codepoint start).
 * Used to size the password mask (one star per codepoint) and the IME
 * prefix length.
 */
static uint16_t count_utf8_cps(const char *s, uint16_t len)
{
    uint16_t cps = 0u;
    for (uint16_t i = 0u; i < len && s[i]; i++) {
        if (((uint8_t)s[i] & 0xC0u) != 0x80u) cps++;
    }
    return cps;
}

/*
 * input_slot_caret_px - caret x offset for an input slot at a given byte
 * position.
 *
 * ctx: context; slot: input slot (NULL-safe); pos: caret byte position.
 * font_size: vector font size in pixels.
 *
 * Password slots do not expose the buffer text, so the caret is estimated
 * as (codepoints before pos) * (advance of a single star, min 8 px), which
 * keeps caret motion monotonic and matches paint_mask_stars' layout.
 * Regular slots delegate to input_caret_px on slot->buf.
 */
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

/*
 * paint_mask_stars - paint `count` '*' characters at a pen (password mask).
 *
 * ctx: context; buf, stride: tile buffer and row pitch; tile: tile being
 *      rendered; clip: global clip window.
 * pen_x, pen_y: top-left pen in screen coordinates; count: number of
 *      stars to paint; font_size: vector font size in pixels; color: ink.
 *
 * Stars are emitted in 64-character chunks (the scratch buffer stars[]
 * holds 64) so very long passwords do not require a large stack frame;
 * each chunk is painted via paint_str_at and the pen advances by
 * (advance of one star, min 8 px) * chunk size.  The star advance comes
 * from input_caret_px(ctx, "*", 1u) so it matches the caret math used by
 * input_slot_caret_px.
 */
static void paint_mask_stars(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                             const GuiRect *clip, int16_t pen_x, int16_t pen_y, uint16_t count,
                             uint8_t font_size, GuiColor color)
{
    if (count == 0u) return;
    int16_t sw = input_caret_px(ctx, "*", 1u, font_size);
    if (sw <= 0) sw = 8;
    char stars[65];
    uint16_t chunk = count < 64u ? count : 64u;
    for (uint16_t i = 0u; i < chunk; i++)
        stars[i] = '*';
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

/*
 * fill_clipped_argb - fill a clipped screen rect with a semi-transparent
 * ARGB color (32-bit depth only; 16-bit is a plain overwrite).
 *
 * buf, stride: tile buffer and row pitch; tile: tile being rendered;
 * clip: global clip window (the fill is intersected with it before any
 *      write; a non-intersecting rect is a no-op).
 * x1, y1, x2, y2: screen bounds of the fill region (inclusive).
 * color: ARGB; the 32-bit path honors the alpha channel — alpha 0 is a
 *      no-op, alpha 255 is a straight overwrite, and anything in between
 *      is a premultiplied src-over blend
 *      (new = src*a + dst*(255-a), +127 rounding), with the result
 *      written back with a forced 0xFF alpha so partially-blended pixels
 *      do not stack their alpha.  The 16-bit path has no alpha channel
 *      and overwrites unconditionally.
 */
static void fill_clipped_argb(GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                              GuiColor color)
{
    egui_draw_rect(buf, stride, tile, clip, (GuiRect){x1, y1, x2, y2}, color);
}

/*
 * egui_paint_input - paint an input slot's text, selection, and caret
 * (public API, called from paint_node when an input node is bound).
 *
 * ctx: context; buf, stride: tile buffer and row pitch; tile: tile being
 *      rendered; clip: global clip window; n: input node; st: resolved
 *      CSS.
 *
 * Slot lookup: desktop slots carry their node index directly in
 * n->input_slot; embedded scans ctx->inputs for the slot whose node
 * field matches.  A node without a live slot (or a slot with no buffer)
 * is a no-op.
 *
 * Layout: the content box (node minus padding+border) is clipped against
 * `clip`; the text pen sits at the box's top (or vertically centered when
 * the box is taller than one line height) and is shifted left by
 * slot->scroll_x (horizontal scroll offset).
 *
 * Painting order (all through paint_str_at / paint_mask_stars /
 * fill_clipped_argb):
 *  1. Selection highlight: when focused and sel_anchor != caret, a
 *     semi-transparent blue rect spans both caret positions (the
 *     rectangle covers the full line height, alpha 0x55 ARGB in 32-bit).
 *  2. Text: either the visible buffer (paint_str_at, or paint_mask_stars
 *     for password slots), or, on desktop with an active IME composition,
 *     only the prefix up to the caret — the composition string
 *     (ctx->ime_comp) is then painted just past the caret, underlined
 *     with a 1 px fill, and any remaining text after the caret
 *     continues after the underline.  IME composition is desktop-only;
 *     embedded builds never take this branch (has_ime is false).
 *  3. Placeholder: an empty (or IME-only) slot paints its placeholder
 *     string in a 50% opacity shade of the text color.
 *  4. Caret: when focused, a 2 px wide fill_clipped_argb bar in the
 *     text color, positioned at the caret's x (past the IME underline
 *     when composing), spanning the line height minus 1 px top/bottom.
 */
#if EGUI_DESKTOP
void egui__paint_ime_comp(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                          const GuiRect *clip, int16_t x, int16_t y, int16_t lh, uint8_t font_size,
                          GuiColor fg, GuiColor accent, int16_t *out_w, int16_t *out_caret_x)
{
    if (out_w) *out_w = 0;
    if (out_caret_x) *out_caret_x = x;
    if (!ctx || ctx->ime_comp[0] == '\0' || !tile || !clip) return;

    uint16_t comp_len = 0u;
    uint16_t max_len = (uint16_t)(sizeof(ctx->ime_comp) - 1u);
    while (comp_len < max_len && ctx->ime_comp[comp_len] != '\0')
        comp_len++;

    int16_t ime_w = 0, ime_h = 0;
    egui_measure_text(ctx, ctx->ime_comp, font_size, &ime_w, &ime_h);

    uint16_t cur = (ctx->ime_cursor <= comp_len) ? ctx->ime_cursor : comp_len;
    uint16_t avail = (uint16_t)(comp_len - cur);
    uint16_t slen = (ctx->ime_sel_len <= avail) ? ctx->ime_sel_len : avail;
    int16_t cur_px = (cur == comp_len) ? ime_w : egui__caret_x(ctx, ctx->ime_comp, cur, font_size);
    if (out_w) *out_w = ime_w;
    if (out_caret_x) *out_caret_x = (int16_t)(x + cur_px);

    if (ime_w <= 0) return;
    GuiRect c;
    if (!egui__rect_intersect(*clip, *tile, &c)) return;

    int16_t sel_end_px = cur_px;
    if (slen > 0u) {
        uint16_t sel_end = (uint16_t)(cur + slen);
        sel_end_px =
            (sel_end == comp_len) ? ime_w : egui__caret_x(ctx, ctx->ime_comp, sel_end, font_size);
        if (sel_end_px > cur_px) {
#if EGUI_COLOR_DEPTH == 32
            GuiColor hi_c = (accent & 0x00FFFFFFu) | 0x38000000u;
#else
            GuiColor hi_c = 0xBDFEu;
#endif
            fill_clipped_argb(buf, stride, tile, &c, (int16_t)(x + cur_px), y,
                              (int16_t)(x + sel_end_px - 1), (int16_t)(y + lh - 1), hi_c);
        }
    }

    paint_str_at(ctx, buf, stride, tile, &c, x, y, ctx->ime_comp, font_size, fg);
    fill_clipped_argb(buf, stride, tile, &c, x, (int16_t)(y + lh - 1), (int16_t)(x + ime_w - 1),
                      (int16_t)(y + lh - 1), fg);
    if (slen > 0u && sel_end_px > cur_px) {
        int16_t uy1 = (lh >= 2) ? (int16_t)(y + lh - 2) : (int16_t)(y + lh - 1);
        fill_clipped_argb(buf, stride, tile, &c, (int16_t)(x + cur_px), uy1,
                          (int16_t)(x + sel_end_px - 1), (int16_t)(y + lh - 1), accent);
    }
}
#endif

/**
 * Paint an editable `TAG_INPUT` node's text, selection highlight, placeholder (if empty),
 * horizontal scroll viewport, blinking/focused caret, and Desktop IME composition underline.
 * @param ctx     Context holding input slots, font backend, and IME preedit state.
 * @param buf     Destination tile buffer.
 * @param stride  Tile row pitch in pixels.
 * @param tile    Tile bounding rectangle.
 * @param clip    Caller clip rectangle.
 * @param n       `TAG_INPUT` node.
 * @param st      Resolved computed CSS style for `n`.
 */
void egui_paint_input(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                      const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    if (!ctx || !buf || !tile || !clip || !n || !st) return;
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

    int16_t ins_x = (int16_t)(st->pad_x + st->border_w);
    int16_t ins_y = (int16_t)(st->pad + st->border_w);
    GuiRect cb = {(int16_t)(n->x + ins_x), (int16_t)(n->y + ins_y),
                  (int16_t)(n->x + n->w - 1 - ins_x), (int16_t)(n->y + n->h - 1 - ins_y)};
    GuiRect c = *clip;
    if (cb.x1 > c.x1) c.x1 = cb.x1;
    if (cb.y1 > c.y1) c.y1 = cb.y1;
    if (cb.x2 < c.x2) c.x2 = cb.x2;
    if (cb.y2 < c.y2) c.y2 = cb.y2;
    if (tile->x1 > c.x1) c.x1 = tile->x1;
    if (tile->y1 > c.y1) c.y1 = tile->y1;
    if (tile->x2 < c.x2) c.x2 = tile->x2;
    if (tile->y2 < c.y2) c.y2 = tile->y2;
    if (c.x1 > c.x2 || c.y1 > c.y2) return;

    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t chh = (int16_t)(cb.y2 - cb.y1 + 1);
    int16_t pen_y = (int16_t)(cb.y1 + (chh - lh) / 2);
    if (pen_y < cb.y1) pen_y = cb.y1;
    int16_t pen_x = (int16_t)(cb.x1 - slot->scroll_x);

    bool focused = ((n->state & ST_FOCUSED) != 0) && (ctx->focused_node < ctx->node_count) &&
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

    int16_t ime_caret_x = pen_x;
    if (slot->len > 0 || has_ime) {
        if (!has_ime) {
            if (masked) {
                paint_mask_stars(ctx, buf, stride, tile, &c, pen_x, pen_y,
                                 count_utf8_cps(slot->buf, slot->len), st->font_size,
                                 st->text_color);
            } else {
                paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, slot->buf, st->font_size,
                             st->text_color);
            }
        }
#if EGUI_DESKTOP
        else {
            int16_t cx = pen_x;
            if (masked) {
                paint_mask_stars(ctx, buf, stride, tile, &c, pen_x, pen_y,
                                 count_utf8_cps(slot->buf, slot->caret), st->font_size,
                                 st->text_color);
                cx = (int16_t)(pen_x + input_slot_caret_px(ctx, slot, slot->caret, st->font_size));
            } else {
                char prefix[512];
                uint16_t plen = slot->caret < (uint16_t)(sizeof(prefix) - 1)
                                    ? slot->caret
                                    : (uint16_t)(sizeof(prefix) - 1);
                if (plen < slot->caret) {
                    while (plen > 0u && ((uint8_t)slot->buf[plen] & 0xC0u) == 0x80u)
                        plen--;
                }
                for (uint16_t i = 0; i < plen; i++)
                    prefix[i] = slot->buf[i];
                prefix[plen] = '\0';
                paint_str_at(ctx, buf, stride, tile, &c, pen_x, pen_y, prefix, st->font_size,
                             st->text_color);
                cx = (int16_t)(pen_x + input_slot_caret_px(ctx, slot, plen, st->font_size));
            }
            int16_t ime_w = 0;
            egui__paint_ime_comp(ctx, buf, stride, tile, &c, cx, pen_y, lh, st->font_size,
                                 st->text_color, EGUI_COL(0x25u, 0x63u, 0xEBu), &ime_w,
                                 &ime_caret_x);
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
        paint_str_at(ctx, buf, stride, tile, &c, cb.x1, pen_y, slot->placeholder, st->font_size,
                     ph_c);
    }

    if (focused) {
        int16_t cx =
            has_ime ? ime_caret_x
                    : (int16_t)(pen_x + input_slot_caret_px(ctx, slot, slot->caret, st->font_size));
        fill_clipped_argb(buf, stride, tile, &c, cx, (int16_t)(pen_y + 1), (int16_t)(cx + 1),
                          (int16_t)(pen_y + lh - 2), st->text_color);
    }
}
