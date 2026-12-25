/*
 * egui_docview_md.c - inline Markdown rich-text renderer and block parser
 *                     for TAG_DOCVIEW (pure C11, zero malloc).
 */
#include "widgets/egui_docview_internal.h"

#if EGUI_USE_DOCVIEW

/* ================================================================ Inline MD */

/** Return true if block `b` should parse inline Markdown (`bold`/`italic`/`code`/`link`). */
bool egui__dv_use_inline_md(const GuiDocViewSlot *s, const GuiDocBlock *b)
{
    if (!b || (b->flags & EGUI_DOC_PLAIN_TEXT) != 0u) return false;
    if (s && (s->flags & EGUI_DOCVIEW_PLAIN_TEXT) != 0u) return false;
    return b->kind == EGUI_DOC_PARAGRAPH || b->kind == EGUI_DOC_HEADING ||
           b->kind == EGUI_DOC_QUOTE || b->kind == EGUI_DOC_LIST_ITEM;
}

/** Fast pre-check returning true if `text[0..len)` contains any inline Markdown metacharacter. */
bool egui__dv_has_md_special(const char *text, uint32_t len)
{
    if (!text) return false;
    for (uint32_t i = 0u; i < len; i++) {
        char c = text[i];
        if (c == '*' || c == '_' || c == '`' || c == '~' || c == '[' || c == '\\') {
            return true;
        }
    }
    return false;
}

/** Return true if `c` is ASCII whitespace for inline delimiter flanking rules. */
static bool dv_is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/** Return true if `c` is ASCII alphanumeric or UTF-8 non-ASCII byte (word-interior check). */
static bool dv_is_alnum(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           ((uint8_t)c >= 0x80u);
}

/** Return true if `c` can be backslash-escaped in Markdown inline text. */
static bool dv_is_escapable(char c)
{
    return c == '\\' || c == '`' || c == '*' || c == '_' || c == '{' || c == '}' ||
           c == '[' || c == ']' || c == '(' || c == ')' || c == '#' || c == '+' ||
           c == '-' || c == '.' || c == '!' || c == '~';
}

/* Advance past a matching backtick span starting at text[pos] if closed within limit.
 * Returns closing end index (just past closing backticks), or 0 if unclosed. */
static uint32_t dv_skip_backticks(const char *text, uint32_t pos, uint32_t limit,
                                  uint32_t *out_bt, uint32_t *out_close_pos)
{
    uint32_t bt = 0u;
    while (pos + bt < limit && text[pos + bt] == '`') bt++;
    if (bt == 0u) return 0u;
    uint32_t p = pos + bt;
    while (p < limit) {
        if (text[p] == '`') {
            uint32_t rc = 0u;
            while (p + rc < limit && text[p + rc] == '`') rc++;
            if (rc == bt) {
                if (out_bt) *out_bt = bt;
                if (out_close_pos) *out_close_pos = p;
                return p + bt;
            }
            p += rc;
            continue;
        }
        p++;
    }
    return 0u;
}
/** Emit one non-empty styled inline run to consumer callback `emit`. */
static void dv_emit_run_slice(uint32_t off, uint32_t len, uint8_t style,
                              const DvLinkInfo *link, DvRunEmitFn emit, void *user)
{
    if (len == 0u) return;
    DvInlineRun r;
    r.off = off;
    r.len = len;
    r.style = style;
    if (link) r.link = *link;
    else memset(&r.link, 0, sizeof(r.link));
    emit(&r, user);
}

/**
 * Recursively scan `text[start..end)` for inline Markdown constructs (backslash escapes,
 * backtick code spans, `[label](url)` links, `~~strike~~`, and `***`/`**`/`*`/`__`/`_`
 * emphasis up to `DV_MD_MAX_DEPTH`) and emit contiguous slices via `emit`.
 */
void egui__dv_md_scan_range(const char *text, uint32_t start, uint32_t end,
                             uint8_t style, const DvLinkInfo *link, uint8_t depth,
                             DvRunEmitFn emit, void *user)
{
    uint32_t pos = start;
    uint32_t plain_s = start;

    while (pos < end) {
        char c = text[pos];

        /* 1. Backslash escape of ASCII punctuation. */
        if (c == '\\' && pos + 1u < end && dv_is_escapable(text[pos + 1u])) {
            dv_emit_run_slice(plain_s, pos - plain_s, style, link, emit, user);
            dv_emit_run_slice(pos + 1u, 1u, style, link, emit, user);
            pos += 2u;
            plain_s = pos;
            continue;
        }

        /* 2. Inline code span (`...` .. ````````). */
        if (c == '`') {
            uint32_t bt = 0u;
            while (pos + bt < end && text[pos + bt] == '`') bt++;
            uint32_t limit = pos + bt + DV_MD_MAX_SPAN;
            if (limit > end || limit < pos) limit = end;
            uint32_t close_pos = 0u;
            uint32_t after = dv_skip_backticks(text, pos, limit, &bt, &close_pos);
            if (after > 0u) {
                uint32_t cs = pos + bt;
                uint32_t ce = close_pos;
                if (ce - cs >= 2u && text[cs] == ' ' && text[ce - 1u] == ' ') {
                    bool has_non_space = false;
                    for (uint32_t k = cs; k < ce; k++) {
                        if (text[k] != ' ') {
                            has_non_space = true;
                            break;
                        }
                    }
                    if (has_non_space) {
                        cs++;
                        ce--;
                    }
                }
                if (ce > cs) {
                    dv_emit_run_slice(plain_s, pos - plain_s, style, link, emit, user);
                    dv_emit_run_slice(cs, ce - cs, (uint8_t)(style | DV_RUN_CODE),
                                      link, emit, user);
                    pos = after;
                    plain_s = pos;
                    continue;
                }
            }
            pos += bt;
            continue;
        }

        /* 3. Inline link [label](url). */
        if (c == '[' && (style & DV_RUN_LINK) == 0u && depth < DV_MD_MAX_DEPTH) {
            uint32_t limit1 = pos + 1u + DV_MD_MAX_SPAN;
            if (limit1 > end || limit1 < pos) limit1 = end;
            uint32_t p = pos + 1u;
            uint32_t br_depth = 1u;
            uint32_t close_br = 0u;
            bool br_abort = false;
            while (p < limit1) {
                char sc = text[p];
                if (sc == '\n' || sc == '\r') {
                    br_abort = true;
                    break;
                }
                if (sc == '\\' && p + 1u < limit1) {
                    p += 2u;
                    continue;
                }
                if (sc == '`') {
                    uint32_t b_after = dv_skip_backticks(text, p, limit1, (uint32_t *)0,
                                                         (uint32_t *)0);
                    if (b_after > 0u) {
                        p = b_after;
                        continue;
                    }
                    while (p < limit1 && text[p] == '`') p++;
                    continue;
                }
                if (sc == '[') {
                    br_depth++;
                } else if (sc == ']') {
                    br_depth--;
                    if (br_depth == 0u) {
                        close_br = p;
                        break;
                    }
                }
                p++;
            }
            if (!br_abort && close_br > pos + 1u && close_br + 1u < end &&
                text[close_br + 1u] == '(') {
                uint32_t limit2 = close_br + 2u + DV_MD_MAX_SPAN;
                if (limit2 > end || limit2 < close_br) limit2 = end;
                uint32_t q = close_br + 2u;
                uint32_t paren_depth = 1u;
                uint32_t close_paren = 0u;
                bool p_abort = false;
                while (q < limit2) {
                    char sc = text[q];
                    if (sc == '\n' || sc == '\r') {
                        p_abort = true;
                        break;
                    }
                    if (sc == '\\' && q + 1u < limit2) {
                        q += 2u;
                        continue;
                    }
                    if (sc == '(') {
                        paren_depth++;
                    } else if (sc == ')') {
                        paren_depth--;
                        if (paren_depth == 0u) {
                            close_paren = q;
                            break;
                        }
                    }
                    q++;
                }
                if (!p_abort && close_paren > close_br + 2u) {
                    uint32_t url_s = close_br + 2u;
                    uint32_t url_e = close_paren;
                    while (url_s < url_e && (text[url_s] == ' ' || text[url_s] == '\t')) url_s++;
                    while (url_e > url_s && (text[url_e - 1u] == ' ' || text[url_e - 1u] == '\t')) {
                        url_e--;
                    }
                    if (url_e > url_s) {
                        dv_emit_run_slice(plain_s, pos - plain_s, style, link, emit, user);
                        DvLinkInfo li;
                        li.link_s = pos;
                        li.url_off = url_s;
                        li.url_len = url_e - url_s;
                        li.lbl_off = pos + 1u;
                        li.lbl_len = close_br - (pos + 1u);
                        egui__dv_md_scan_range(text, pos + 1u, close_br,
                                         (uint8_t)(style | DV_RUN_LINK), &li,
                                         (uint8_t)(depth + 1u), emit, user);
                        pos = close_paren + 1u;
                        plain_s = pos;
                        continue;
                    }
                }
            }
            pos++;
            continue;
        }

        /* 4. Strikethrough (~~...~~). */
        if (c == '~' && (style & DV_RUN_STRIKE) == 0u && depth < DV_MD_MAX_DEPTH &&
            pos + 2u < end && text[pos + 1u] == '~' &&
            !dv_is_ws(text[pos + 2u]) && text[pos + 2u] != '~') {
            uint32_t limit = pos + 2u + DV_MD_MAX_SPAN;
            if (limit > end || limit < pos) limit = end;
            uint32_t p = pos + 2u;
            uint32_t close_pos = 0u;
            while (p + 1u < limit) {
                if (text[p] == '\\' && p + 1u < limit) {
                    p += 2u;
                    continue;
                }
                if (text[p] == '`') {
                    uint32_t b_after = dv_skip_backticks(text, p, limit, (uint32_t *)0,
                                                         (uint32_t *)0);
                    if (b_after > 0u) {
                        p = b_after;
                        continue;
                    }
                    while (p < limit && text[p] == '`') p++;
                    continue;
                }
                if (text[p] == '~' && text[p + 1u] == '~' &&
                    p > pos + 2u && !dv_is_ws(text[p - 1u])) {
                    close_pos = p;
                    break;
                }
                p++;
            }
            if (close_pos > pos + 2u) {
                dv_emit_run_slice(plain_s, pos - plain_s, style, link, emit, user);
                egui__dv_md_scan_range(text, pos + 2u, close_pos, (uint8_t)(style | DV_RUN_STRIKE),
                                 link, (uint8_t)(depth + 1u), emit, user);
                pos = close_pos + 2u;
                plain_s = pos;
                continue;
            }
            pos += 2u;
            continue;
        }

        /* 5. Emphasis (*, **, ***, _, __, ___). */
        if ((c == '*' || c == '_') && depth < DV_MD_MAX_DEPTH) {
            uint32_t dc = 0u;
            while (pos + dc < end && text[pos + dc] == c) dc++;
            if (dc <= 3u) {
                uint8_t add = (dc == 3u) ? (uint8_t)(DV_RUN_BOLD | DV_RUN_ITALIC)
                                         : ((dc == 2u) ? DV_RUN_BOLD : DV_RUN_ITALIC);
                bool intra_open = (c == '_' && pos > start && dv_is_alnum(text[pos - 1u]));
                if ((style & add) != add && !intra_open && pos + dc < end &&
                    !dv_is_ws(text[pos + dc]) && text[pos + dc] != c) {
                    uint32_t limit = pos + dc + DV_MD_MAX_SPAN;
                    if (limit > end || limit < pos) limit = end;
                    uint32_t p = pos + dc;
                    uint32_t close_pos = 0u;
                    while (p < limit) {
                        if (text[p] == '\\' && p + 1u < limit) {
                            p += 2u;
                            continue;
                        }
                        if (text[p] == '`') {
                            uint32_t b_after = dv_skip_backticks(text, p, limit, (uint32_t *)0,
                                                                 (uint32_t *)0);
                            if (b_after > 0u) {
                                p = b_after;
                                continue;
                            }
                            while (p < limit && text[p] == '`') p++;
                            continue;
                        }
                        if (text[p] == c) {
                            uint32_t rc = 0u;
                            while (p + rc < limit && text[p + rc] == c) rc++;
                            uint32_t cand = 0u;
                            if ((dc == 1u && rc == 1u) || (dc == 3u && rc == 3u)) {
                                cand = p;
                            } else if (dc == 2u && (rc == 2u || rc == 3u)) {
                                cand = (rc == 3u) ? (p + 1u) : p;
                            }
                            if (cand > pos + dc && !dv_is_ws(text[cand - 1u]) &&
                                (c != '_' || cand + dc == end || !dv_is_alnum(text[cand + dc]))) {
                                close_pos = cand;
                                break;
                            }
                            p += rc;
                            continue;
                        }
                        p++;
                    }
                    if (close_pos > pos + dc) {
                        dv_emit_run_slice(plain_s, pos - plain_s, style, link, emit, user);
                        egui__dv_md_scan_range(text, pos + dc, close_pos, (uint8_t)(style | add),
                                         link, (uint8_t)(depth + 1u), emit, user);
                        pos = close_pos + dc;
                        plain_s = pos;
                        continue;
                    }
                }
            }
            pos += dc;
            continue;
        }

        pos++;
    }

    dv_emit_run_slice(plain_s, end - plain_s, style, link, emit, user);
}
/** Return translucent slate background color used behind inline Markdown code spans. */
static GuiColor dv_code_pill_bg(void)
{
    return EGUI_COL(0x64u, 0x74u, 0x8Bu, 0x2Eu);
}

/** Paint the 3px left rounded end-cap for an inline code pill when entering `DV_RUN_CODE`. */
static void dv_code_open_line(DvWalkMode mode, GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t x0, int64_t y0_64, int32_t *cur_x, int32_t cur_line,
                              int16_t lh, bool *code_in_line)
{
    if (*code_in_line) return;
    if (mode == DV_WALK_PAINT && tile && clip) {
        int64_t ly64 = y0_64 + (int64_t)cur_line * lh;
        if (ly64 + lh >= (int64_t)clip->y1 && ly64 - 1 <= (int64_t)clip->y2) {
            int16_t cx = dv_clamp_i16((int64_t)x0 + *cur_x);
            int16_t y1 = dv_clamp_i16(ly64);
            int16_t y2 = dv_clamp_i16(ly64 + lh - 1);
            GuiColor bg = dv_code_pill_bg();
            GuiRect r0 = { cx, y1, cx, y2 };
            GuiRect c0;
            if (egui__rect_intersect(r0, *clip, &c0)) egui_draw_rect(buf, stride, tile, &c0, r0, bg);
            GuiRect r1 = { (int16_t)(cx + 1), (int16_t)(y1 - 1),
                           (int16_t)(cx + 2), (int16_t)(y2 + 1) };
            GuiRect c1;
            if (egui__rect_intersect(r1, *clip, &c1)) egui_draw_rect(buf, stride, tile, &c1, r1, bg);
        }
    }
    *cur_x += DV_CODE_PAD;
    *code_in_line = true;
}

/** Paint the 3px right rounded end-cap for an inline code pill when exiting `DV_RUN_CODE`. */
static void dv_code_close_line(DvWalkMode mode, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip,
                               int16_t x0, int64_t y0_64, int32_t *cur_x, int32_t cur_line,
                               int16_t lh, bool *code_in_line)
{
    if (!*code_in_line) return;
    if (mode == DV_WALK_PAINT && tile && clip) {
        int64_t ly64 = y0_64 + (int64_t)cur_line * lh;
        if (ly64 + lh >= (int64_t)clip->y1 && ly64 - 1 <= (int64_t)clip->y2) {
            int16_t cx = dv_clamp_i16((int64_t)x0 + *cur_x);
            int16_t y1 = dv_clamp_i16(ly64);
            int16_t y2 = dv_clamp_i16(ly64 + lh - 1);
            GuiColor bg = dv_code_pill_bg();
            GuiRect r0 = { cx, (int16_t)(y1 - 1), (int16_t)(cx + 1), (int16_t)(y2 + 1) };
            GuiRect c0;
            if (egui__rect_intersect(r0, *clip, &c0)) egui_draw_rect(buf, stride, tile, &c0, r0, bg);
            GuiRect r1 = { (int16_t)(cx + 2), y1, (int16_t)(cx + 2), y2 };
            GuiRect c1;
            if (egui__rect_intersect(r1, *clip, &c1)) egui_draw_rect(buf, stride, tile, &c1, r1, bg);
        }
    }
    *cur_x += DV_CODE_PAD;
    *code_in_line = false;
}

/* Paint a run chunk with optional synthetic italic horizontal shear (integer bands). */
static void dv_paint_styled_slice(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip,
                                  int16_t pen_x, int16_t pen_y, int16_t lh,
                                  const char *text, uint32_t len, uint8_t fs,
                                  GuiColor color, uint8_t style)
{
    bool bold = (style & DV_RUN_BOLD) != 0u;
    if ((style & DV_RUN_ITALIC) == 0u) {
        egui__dv_paint_slice(ctx, buf, stride, tile, clip, pen_x, pen_y, text, len, fs, color, bold);
        return;
    }
    if (lh >= 12) {
        int16_t b1 = (int16_t)(lh / 3);
        int16_t b2 = (int16_t)((lh * 2) / 3);
        GuiRect bands[3] = {
            { clip->x1, pen_y, clip->x2, (int16_t)(pen_y + b1 - 1) },
            { clip->x1, (int16_t)(pen_y + b1), clip->x2, (int16_t)(pen_y + b2 - 1) },
            { clip->x1, (int16_t)(pen_y + b2), clip->x2, (int16_t)(pen_y + lh - 1) }
        };
        int16_t dx[3] = { 2, 1, 0 };
        for (int i = 0; i < 3; i++) {
            GuiRect sc;
            if (egui__rect_intersect(bands[i], *clip, &sc)) {
                egui__dv_paint_slice(ctx, buf, stride, tile, &sc,
                               (int16_t)(pen_x + dx[i]), pen_y, text, len, fs, color, bold);
            }
        }
    } else {
        int16_t mid = (int16_t)(lh / 2);
        GuiRect bands[2] = {
            { clip->x1, pen_y, clip->x2, (int16_t)(pen_y + mid - 1) },
            { clip->x1, (int16_t)(pen_y + mid), clip->x2, (int16_t)(pen_y + lh - 1) }
        };
        int16_t dx[2] = { 1, 0 };
        for (int i = 0; i < 2; i++) {
            GuiRect sc;
            if (egui__rect_intersect(bands[i], *clip, &sc)) {
                egui__dv_paint_slice(ctx, buf, stride, tile, &sc,
                               (int16_t)(pen_x + dx[i]), pen_y, text, len, fs, color, bold);
            }
        }
    }
}

typedef struct {
    const GuiCtx *ctx;
    const GuiDocViewSlot *s;
    const char *text;
    GuiColor *buf;
    const GuiRect *tile;
    const GuiRect *clip;
    int64_t y0_64;
    int64_t hit_y64;
    uint32_t bi;
    DvWalkMode mode;
    uint32_t text_len;
    uint32_t sel_a;
    uint32_t sel_b;
    uint32_t hover_link_s;
    int32_t cur_x;
    int32_t max_x;
    int32_t cur_line;
    int32_t target_line;
    uint32_t hit_off;
    DvLinkInfo hit_link;
    GuiColor fg;
    GuiColor sel_bg;
    int16_t max_w;
    int16_t stride;
    int16_t x0;
    int16_t hit_x;
    int16_t lh;
    uint8_t base_fs;
    bool has_sel;
    bool is_dark_bg;
    bool hover_link_active;
    bool code_in_line;
    uint8_t prev_style;
    bool line_hit_started;
    bool hit_off_locked;
    bool hit_is_link;
} DvMdWalkCtx;

/**
 * Paint a wrapped inline Markdown chunk: code pill background, search highlight, text selection,
 * foreground glyphs (with synthetic bold/italic), link underline, and strikethrough bar.
 */
static void dv_md_paint_chunk(DvMdWalkCtx *w, const DvInlineRun *run, uint32_t chunk_off,
                              uint32_t chunk_len, int32_t text_w, int32_t adv_w, uint8_t rfs)
{
    if (chunk_len == 0u || adv_w <= 0 || !w->clip || !w->tile) return;
    int64_t ly64 = w->y0_64 + (int64_t)w->cur_line * w->lh;
    int64_t x1_64 = (int64_t)w->x0 + w->cur_x;
    int64_t x2_64 = x1_64 + adv_w - 1;
    int64_t clip_y1 = (run->style & DV_RUN_CODE) ? (ly64 - 1) : ly64;
    int64_t clip_y2 = (run->style & DV_RUN_CODE) ? (ly64 + w->lh) : (ly64 + w->lh - 1);
    if (clip_y2 < (int64_t)w->clip->y1 || clip_y1 > (int64_t)w->clip->y2 ||
        x2_64 < (int64_t)w->clip->x1 || x1_64 > (int64_t)w->clip->x2) {
        return;
    }

    int16_t x1 = dv_clamp_i16(x1_64);
    int16_t x2 = dv_clamp_i16(x2_64);
    int16_t y1 = dv_clamp_i16(ly64);
    int16_t y2 = dv_clamp_i16(ly64 + w->lh - 1);

    if (run->style & DV_RUN_CODE) {
        GuiRect cbg = { x1, dv_clamp_i16(ly64 - 1), x2, dv_clamp_i16(ly64 + w->lh) };
        GuiRect cc;
        if (egui__rect_intersect(cbg, *w->clip, &cc)) {
            egui_draw_rect(w->buf, w->stride, w->tile, &cc, cbg, dv_code_pill_bg());
        }
    }

    if (w->s && w->bi != UINT32_MAX && w->s->search_len > 0u) {
        egui__dv_paint_search_range(w->ctx, w->s, w->bi, w->text, w->text_len,
                                    chunk_off, chunk_off + chunk_len, rfs,
                                    x1, y1, y2, w->buf, w->stride, w->tile, w->clip);
    }

    if (w->has_sel && w->sel_a < w->sel_b &&
        chunk_off + chunk_len > w->sel_a && chunk_off < w->sel_b) {
        uint32_t oa = (w->sel_a > chunk_off) ? w->sel_a : chunk_off;
        uint32_t ob = (w->sel_b < chunk_off + chunk_len) ? w->sel_b : (chunk_off + chunk_len);
        if (oa < ob) {
            int32_t sx1_off = egui__dv_slice_width(w->ctx, w->text, chunk_off, oa, rfs);
            int32_t sx2_off = sx1_off + egui__dv_slice_width(w->ctx, w->text, oa, ob, rfs);
            if (ob == chunk_off + chunk_len && adv_w > text_w) {
                sx2_off += (adv_w - text_w);
            }
            GuiRect sr = { dv_clamp_i16(x1_64 + sx1_off), y1,
                           dv_clamp_i16(x1_64 + sx2_off - 1), y2 };
            GuiRect sc;
            if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *w->clip, &sc)) {
                egui_draw_rect(w->buf, w->stride, w->tile, &sc, sr, w->sel_bg);
            }
        }
    }

    bool is_link = (run->style & DV_RUN_LINK) != 0u;
    bool is_hov_link = is_link && w->hover_link_active && run->link.link_s == w->hover_link_s;
    GuiColor fg = w->fg;
    if (is_link) {
        if (w->is_dark_bg) {
            fg = is_hov_link ? EGUI_COL(0x93u, 0xC5u, 0xFDu) : EGUI_COL(0x60u, 0xA5u, 0xFAu);
        } else {
            fg = is_hov_link ? EGUI_COL(0x1Du, 0x4Eu, 0xD8u) : EGUI_COL(0x25u, 0x63u, 0xEBu);
        }
    }

    dv_paint_styled_slice(w->ctx, w->buf, w->stride, w->tile, w->clip, x1, y1, w->lh,
                          w->text + chunk_off, chunk_len, rfs, fg, run->style);

    if (is_link) {
        int16_t uy = dv_clamp_i16(ly64 + w->lh - 2);
        if (uy < y1) uy = y1;
        GuiRect ur = { x1, uy, x2, uy };
        GuiRect uc;
        if (egui__rect_intersect(ur, *w->clip, &uc)) {
            egui_draw_rect(w->buf, w->stride, w->tile, &uc, ur, fg);
        }
    }
    if ((run->style & DV_RUN_STRIKE) != 0u) {
        int16_t sy_mid = dv_clamp_i16(ly64 + w->lh / 2);
        GuiRect str = { x1, sy_mid, x2, sy_mid };
        GuiRect sc;
        if (egui__rect_intersect(str, *w->clip, &sc)) {
            egui_draw_rect(w->buf, w->stride, w->tile, &sc, str, fg);
        }
    }
}

/**
 * Hit-test an inline Markdown chunk on `w->target_line`, recording clicked link metadata and
 * nearest UTF-8 character byte offset.
 */
static void dv_md_hit_chunk(DvMdWalkCtx *w, const DvInlineRun *run, uint32_t chunk_off,
                            uint32_t chunk_len, int32_t adv_w, uint8_t rfs)
{
    if (w->cur_line != w->target_line) return;
    int64_t ly64 = w->y0_64 + (int64_t)w->cur_line * w->lh;
    int64_t x1_64 = (int64_t)w->x0 + w->cur_x;
    if ((run->style & DV_RUN_LINK) != 0u &&
        w->hit_y64 >= ly64 && w->hit_y64 < ly64 + w->lh &&
        (int64_t)w->hit_x >= x1_64 && (int64_t)w->hit_x < x1_64 + adv_w) {
        w->hit_is_link = true;
        w->hit_link = run->link;
    }

    if (!w->line_hit_started) {
        w->line_hit_started = true;
        w->hit_off = chunk_off;
    }
    if (w->hit_off_locked) return;

    int32_t rel_x = (int32_t)((int64_t)w->hit_x - x1_64);
    if (rel_x <= 0) {
        w->hit_off_locked = true;
        return;
    }

    uint32_t pos = 0u;
    int32_t acc = 0;
    while (pos < chunk_len) {
        uint16_t clen = 0u;
        int16_t cw = egui__dv_cp_width_bounded(w->ctx, w->text, chunk_off + chunk_len,
                                         chunk_off + pos, &clen, rfs);
        if (clen == 0u) break;
        if (acc + cw / 2 >= rel_x) {
            w->hit_off = chunk_off + pos;
            w->hit_off_locked = true;
            return;
        }
        acc += cw;
        pos += clen;
        w->hit_off = chunk_off + pos;
    }
}

/** Close any open inline code pill, paint newline selection marker, and advance to next line. */
static void dv_md_newline(DvMdWalkCtx *w, uint32_t nl_off)
{
    if (w->code_in_line) {
        dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                           w->x0, w->y0_64, &w->cur_x, w->cur_line, w->lh, &w->code_in_line);
    }
    if (w->mode == DV_WALK_PAINT && w->has_sel &&
        w->sel_a <= nl_off && w->sel_b > nl_off && w->tile && w->clip) {
        int64_t ly64 = w->y0_64 + (int64_t)w->cur_line * w->lh;
        if (ly64 + w->lh - 1 >= (int64_t)w->clip->y1 && ly64 <= (int64_t)w->clip->y2) {
            GuiRect sr = { dv_clamp_i16((int64_t)w->x0 + w->cur_x), dv_clamp_i16(ly64),
                           dv_clamp_i16((int64_t)w->x0 + w->cur_x + 3),
                           dv_clamp_i16(ly64 + w->lh - 1) };
            GuiRect sc;
            if (egui__rect_intersect(sr, *w->clip, &sc)) {
                egui_draw_rect(w->buf, w->stride, w->tile, &sc, sr, w->sel_bg);
            }
        }
    } else if (w->mode == DV_WALK_HIT && w->cur_line == w->target_line && !w->line_hit_started) {
        w->line_hit_started = true;
        w->hit_off = nl_off;
        w->hit_off_locked = true;
    }
    if (w->cur_x > w->max_x) w->max_x = w->cur_x;
    w->cur_x = 0;
    w->cur_line++;
    w->prev_style = 0u;
}

/** `DvRunEmitFn` consumer performing word-level wrapping and dispatching to paint/hit handlers. */
static void dv_md_emit_run(const DvInlineRun *run, void *user)
{
    DvMdWalkCtx *w = (DvMdWalkCtx *)user;
    if (!run || run->len == 0u) return;

    bool is_code = (run->style & DV_RUN_CODE) != 0u;
    if (w->code_in_line && !is_code) {
        dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                           w->x0, w->y0_64, &w->cur_x, w->cur_line, w->lh, &w->code_in_line);
    }
    if (w->cur_x > 0 && !(run->style & DV_RUN_ITALIC) && (w->prev_style & DV_RUN_ITALIC)) {
        w->cur_x += 1;
    }
    w->prev_style = run->style;

    bool has_fb = false;
#if EGUI_DESKTOP
    has_fb = (w->ctx && w->ctx->font_backend != 0);
#endif
    uint8_t rfs = is_code ? (uint8_t)(w->base_fs | EGUI_FONT_MONO)
                          : ((has_fb && (run->style & DV_RUN_BOLD) != 0u)
                                 ? (uint8_t)(w->base_fs | EGUI_FONT_BOLD)
                                 : w->base_fs);
    bool faux_bold = ((run->style & DV_RUN_BOLD) != 0u) && (!has_fb || is_code);
    int32_t italic_pad = (run->style & DV_RUN_ITALIC) ? ((w->lh >= 12) ? 2 : 1) : 0;
    uint32_t pos = run->off;
    uint32_t end = run->off + run->len;

    while (pos < end) {
        char ch = w->text[pos];
        if (ch == '\r') {
            dv_md_newline(w, pos);
            pos++;
            if (pos < end && w->text[pos] == '\n') pos++;
            continue;
        }
        if (ch == '\n') {
            dv_md_newline(w, pos);
            pos++;
            continue;
        }
        if (ch == ' ') {
            uint16_t clen = 0u;
            int16_t sw = egui__dv_cp_width_bounded(w->ctx, w->text, end, pos, &clen, rfs);
            if (clen == 0u) clen = 1u;
            int32_t open_pad = (is_code && !w->code_in_line) ? DV_CODE_PAD : 0;
            if (w->cur_x > 0 && w->cur_x + open_pad + sw > w->max_w) {
                if (w->code_in_line) {
                    dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                       w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                       w->lh, &w->code_in_line);
                }
                if (w->cur_x > w->max_x) w->max_x = w->cur_x;
                w->cur_x = 0;
                w->cur_line++;
                pos += clen;
                continue;
            }
            if (is_code && !w->code_in_line) {
                dv_code_open_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                  w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                  w->lh, &w->code_in_line);
            }
            if (w->mode == DV_WALK_HIT) {
                dv_md_hit_chunk(w, run, pos, clen, sw, rfs);
            } else if (w->mode == DV_WALK_PAINT) {
                dv_md_paint_chunk(w, run, pos, clen, sw, sw, rfs);
            }
            w->cur_x += sw;
            pos += clen;
            continue;
        }

        /* Word up to space / newline / run end. */
        uint32_t w_start = pos;
        int32_t ww = 0;
        while (pos < end && w->text[pos] != ' ' && w->text[pos] != '\n' && w->text[pos] != '\r') {
            uint16_t clen = 0u;
            int16_t cw = egui__dv_cp_width_bounded(w->ctx, w->text, end, pos, &clen, rfs);
            if (clen == 0u) break;
            ww += cw;
            pos += clen;
        }
        uint32_t w_bytes = pos - w_start;
        if (w_bytes == 0u) break;
        int32_t adv_w = ww + (faux_bold ? 1 : 0);
        int32_t open_pad = (is_code && !w->code_in_line) ? DV_CODE_PAD : 0;
        int32_t close_pad = is_code ? DV_CODE_PAD : 0;

        if (w->cur_x > 0 && w->cur_x + open_pad + adv_w + close_pad + italic_pad > w->max_w) {
            if (w->code_in_line) {
                dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                   w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                   w->lh, &w->code_in_line);
            }
            if (w->cur_x > w->max_x) w->max_x = w->cur_x;
            w->cur_x = 0;
            w->cur_line++;
            open_pad = is_code ? DV_CODE_PAD : 0;
        }

        if (w->cur_x + open_pad + adv_w + close_pad + italic_pad <= w->max_w) {
            if (is_code && !w->code_in_line) {
                dv_code_open_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                  w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                  w->lh, &w->code_in_line);
            }
            if (w->mode == DV_WALK_HIT) {
                dv_md_hit_chunk(w, run, w_start, w_bytes, adv_w, rfs);
            } else if (w->mode == DV_WALK_PAINT) {
                dv_md_paint_chunk(w, run, w_start, w_bytes, ww, adv_w, rfs);
            }
            w->cur_x += adv_w;
        } else {
            /* Word wider than max_w: break per codepoint. */
            uint32_t cp_pos = w_start;
            while (cp_pos < w_start + w_bytes) {
                uint16_t clen = 0u;
                int16_t cw = egui__dv_cp_width_bounded(w->ctx, w->text, w_start + w_bytes,
                                                 cp_pos, &clen, rfs);
                if (clen == 0u) break;
                int32_t cp_open = (is_code && !w->code_in_line) ? DV_CODE_PAD : 0;
                if (w->cur_x > 0 && w->cur_x + cp_open + cw + italic_pad > w->max_w) {
                    if (w->code_in_line) {
                        dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                           w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                           w->lh, &w->code_in_line);
                    }
                    if (w->cur_x > w->max_x) w->max_x = w->cur_x;
                    w->cur_x = 0;
                    w->cur_line++;
                }
                if (is_code && !w->code_in_line) {
                    dv_code_open_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                      w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                      w->lh, &w->code_in_line);
                }
                if (w->mode == DV_WALK_HIT) {
                    dv_md_hit_chunk(w, run, cp_pos, clen, cw, rfs);
                } else if (w->mode == DV_WALK_PAINT) {
                    dv_md_paint_chunk(w, run, cp_pos, clen, cw, cw, rfs);
                }
                w->cur_x += cw;
                cp_pos += clen;
            }
        }
    }
}

static DvWalkRes dv_md_walk(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                            DvWalkMode mode,
                            const char *text, uint32_t text_len,
                            uint8_t fs, int16_t max_w, bool bold,
                            GuiColor fg, bool is_dark_bg,
                            bool hover_link_active, uint32_t hover_link_s,
                            bool has_sel, uint32_t sel_a, uint32_t sel_b, GuiColor sel_bg,
                            GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            int16_t x0, int64_t y0_64,
                            int16_t hit_x, int64_t hit_y64)
{
    DvWalkRes res;
    memset(&res, 0, sizeof(res));
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    if (max_w <= 4) max_w = 4;

    if (!text || text_len == 0u) {
        return egui__dv_text_walk_ex(ctx, s, bi, mode, text, text_len, fs, max_w, bold, fg,
                                     has_sel, sel_a, sel_b, sel_bg, buf, stride, tile, clip,
                                     x0, y0_64, hit_x, hit_y64);
    }

    DvMdWalkCtx w;
    memset(&w, 0, sizeof(w));
    w.ctx = ctx;
    w.s = s;
    w.bi = bi;
    w.mode = mode;
    w.text = text;
    w.text_len = text_len;
    w.base_fs = fs;
    w.max_w = max_w;
    w.fg = fg;
    w.has_sel = has_sel;
    w.sel_a = sel_a;
    w.sel_b = sel_b;
    w.sel_bg = sel_bg;
    w.is_dark_bg = is_dark_bg;
    w.hover_link_active = hover_link_active;
    w.hover_link_s = hover_link_s;
    w.buf = buf;
    w.stride = stride;
    w.tile = tile;
    w.clip = clip;
    w.x0 = x0;
    w.y0_64 = y0_64;
    w.hit_x = hit_x;
    w.hit_y64 = hit_y64;
    w.lh = lh;
    if (mode == DV_WALK_HIT) {
        if (hit_y64 < y0_64) w.target_line = 0;
        else w.target_line = (int32_t)((hit_y64 - y0_64) / lh);
    }

    uint8_t base_style = bold ? DV_RUN_BOLD : 0u;
    egui__dv_md_scan_range(text, 0u, text_len, base_style, (const DvLinkInfo *)0, 0u,
                     dv_md_emit_run, &w);
    if (w.code_in_line) {
        dv_code_close_line(mode, buf, stride, tile, clip, x0, y0_64,
                           &w.cur_x, w.cur_line, lh, &w.code_in_line);
    }
    if (w.cur_x > w.max_x) w.max_x = w.cur_x;

    if (mode == DV_WALK_HIT) {
        res.hit_off = w.line_hit_started ? w.hit_off : text_len;
        res.hit_is_link = w.hit_is_link;
        res.hit_link = w.hit_link;
    }
    res.max_line_w = (w.max_x > max_w) ? max_w : (int16_t)w.max_x;
    res.total_h = (w.cur_line + 1) * lh;
    return res;
}

DvWalkRes egui__dv_walk_block_text(const GuiCtx *ctx, const GuiDocViewSlot *s,
                                    const GuiDocBlock *b, DvWalkMode mode,
                                    const char *text, uint32_t text_len,
                                    uint8_t fs, int16_t max_w, bool bold,
                                    GuiColor fg, bool is_dark_bg,
                                    bool hover_link_active, uint32_t hover_link_s,
                                    bool has_sel, uint32_t sel_a, uint32_t sel_b,
                                    GuiColor sel_bg, GuiColor *buf, int16_t stride,
                                    const GuiRect *tile, const GuiRect *clip,
                                    int16_t x0, int64_t y0_64,
                                    int16_t hit_x, int64_t hit_y64)
{
    uint32_t bi = UINT32_MAX;
    if (s && s->blocks && b && b >= s->blocks) {
        uint32_t idx_blk = (uint32_t)(b - s->blocks);
        if (idx_blk < s->count) bi = idx_blk;
    }
    if (b && b->kind == EGUI_DOC_CODE) {
        DvSyntaxLang lang = egui__dv_detect_lang(b->title, b->title_len);
        if (lang != DV_LANG_NONE) {
            return egui__dv_code_walk_ex(ctx, s, bi, mode, text, text_len, fs, max_w, fg, lang,
                                          has_sel, sel_a, sel_b, sel_bg, buf, stride,
                                          tile, clip, x0, y0_64, hit_x, hit_y64);
        }
    }
    if (b && (b->kind == EGUI_DOC_TOOL_CALL || (b->flags & EGUI_DOC_ANSI) != 0u) &&
        ((b->flags & EGUI_DOC_ANSI) != 0u ||
         (text && text_len > 0u && memchr(text, '\x1b', text_len) != NULL))) {
        return egui__dv_ansi_walk(ctx, mode, text, text_len, fs, max_w, fg, is_dark_bg,
                                  has_sel, sel_a, sel_b, sel_bg, buf, stride,
                                  tile, clip, x0, y0_64, hit_x, hit_y64);
    }
    if (egui__dv_use_inline_md(s, b) && egui__dv_has_md_special(text, text_len)) {
        return dv_md_walk(ctx, s, bi, mode, text, text_len, fs, max_w, bold, fg, is_dark_bg,
                          hover_link_active, hover_link_s, has_sel, sel_a, sel_b, sel_bg,
                          buf, stride, tile, clip, x0, y0_64, hit_x, hit_y64);
    }
    return egui__dv_text_walk_ex(ctx, s, bi, mode, text, text_len, fs, max_w, bold, fg,
                                 has_sel, sel_a, sel_b, sel_bg, buf, stride, tile, clip,
                                 x0, y0_64, hit_x, hit_y64);
}

/* ================================================================ Markdown */

static bool md_ieq_lit(const char *s, uint32_t len, const char *lit, uint32_t lit_len)
{
    if (!s || len != lit_len) return false;
    for (uint32_t i = 0u; i < lit_len; i++) {
        char a = s[i];
        char b = lit[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

/** Extract target file path from a unified diff's `+++ b/<path>` header line. */
static void md_diff_title_from_body(const char *body, uint32_t len,
                                    const char **out_title, uint16_t *out_len)
{
    uint32_t pos = 0u;
    while (body && pos < len) {
        uint32_t next = 0u;
        uint32_t le = md_line_end(body, len, pos, &next);
        uint32_t llen = le - pos;
        if (dv_starts_lit(body + pos, llen, "+++ ", 4u)) {
            uint32_t ts = pos + 4u;
            uint32_t te = md_trim_right(body, ts, le);
            uint32_t tab = ts;
            while (tab < te && body[tab] != '\t') tab++;
            te = md_trim_right(body, ts, tab);
            if (!(te - ts == 9u && dv_starts_lit(body + ts, te - ts, "/dev/null", 9u))) {
                if (te - ts > 2u && body[ts] == 'b' && body[ts + 1u] == '/') ts += 2u;
                if (te > ts) {
                    uint32_t n = te - ts;
                    *out_title = body + ts;
                    *out_len = (n > 65535u) ? 65535u : (uint16_t)n;
                    return;
                }
            }
        }
        pos = next;
    }
}

/** Match an opening/closing fenced code marker (3+ backticks or tildes) and optional info string. */
static bool md_parse_fence(const char *src, uint32_t s, uint32_t e,
                           char *out_ch, uint32_t *out_count,
                           uint32_t *out_lang_s, uint32_t *out_lang_e)
{
    uint32_t p = md_skip_hs(src, s, e);
    if (p - s > 3u || p >= e) return false;
    char fc = src[p];
    if (fc != '`' && fc != '~') return false;
    uint32_t cnt = 0u;
    while (p + cnt < e && src[p + cnt] == fc) cnt++;
    if (cnt < 3u) return false;
    uint32_t ls = md_skip_hs(src, p + cnt, e);
    uint32_t le = md_trim_right(src, ls, e);
    if (fc == '`') {
        for (uint32_t k = ls; k < le; k++) {
            if (src[k] == '`') return false;
        }
    }
    if (out_ch) *out_ch = fc;
    if (out_count) *out_count = cnt;
    if (out_lang_s) *out_lang_s = ls;
    if (out_lang_e) *out_lang_e = le;
    return true;
}

/** Match a thematic break / horizontal rule (`---`, `***`, or `___` with optional spaces). */
static bool md_is_divider(const char *src, uint32_t s, uint32_t e)
{
    uint32_t p = md_skip_hs(src, s, e);
    if (p >= e) return false;
    char ch = src[p];
    if (ch != '-' && ch != '*' && ch != '_') return false;
    uint32_t cnt = 0u;
    for (; p < e; p++) {
        if (src[p] == ch) cnt++;
        else if (src[p] != ' ' && src[p] != '\t') return false;
    }
    return cnt >= 3u;
}

/** Match an ATX heading (`#`..`######` followed by whitespace) and clamp level to `1..3`. */
static bool md_is_heading(const char *src, uint32_t s, uint32_t e,
                          uint16_t *out_lvl, uint32_t *out_ts, uint32_t *out_te)
{
    uint32_t p = md_skip_hs(src, s, e);
    if (p - s > 3u || p >= e || src[p] != '#') return false;
    uint32_t cnt = 0u;
    while (p + cnt < e && src[p + cnt] == '#' && cnt < 6u) cnt++;
    if (p + cnt >= e || (src[p + cnt] != ' ' && src[p + cnt] != '\t')) return false;
    if (out_lvl) *out_lvl = (cnt > 3u) ? 3u : (uint16_t)cnt;
    uint32_t ts = md_skip_hs(src, p + cnt, e);
    uint32_t te = md_trim_right(src, ts, e);
    if (out_ts) *out_ts = ts;
    if (out_te) *out_te = te;
    return true;
}

/** Match a Markdown blockquote line beginning with `>`. */
static bool md_is_quote(const char *src, uint32_t s, uint32_t e,
                        uint32_t *out_ts, uint32_t *out_te)
{
    uint32_t p = md_skip_hs(src, s, e);
    if (p - s > 3u || p >= e || src[p] != '>') return false;
    p++;
    if (p < e && (src[p] == ' ' || src[p] == '\t')) p++;
    if (out_ts) *out_ts = p;
    if (out_te) *out_te = md_trim_right(src, p, e);
    return true;
}

/** Match an unordered (`-`/`*`/`+`) or ordered (`1.`/`1)`) Markdown list item prefix. */
static bool md_is_list_item(const char *src, uint32_t s, uint32_t e,
                            uint32_t *out_ms, uint32_t *out_me,
                            uint32_t *out_ts, uint32_t *out_te)
{
    uint32_t p = md_skip_hs(src, s, e);
    if (p >= e) return false;
    if ((src[p] == '-' || src[p] == '*' || src[p] == '+') &&
        p + 1u < e && (src[p + 1u] == ' ' || src[p + 1u] == '\t')) {
        uint32_t ts = md_skip_hs(src, p + 1u, e);
        if (out_ms) *out_ms = 0u;
        if (out_me) *out_me = 0u;
        if (out_ts) *out_ts = ts;
        if (out_te) *out_te = md_trim_right(src, ts, e);
        return true;
    }
    if (src[p] >= '0' && src[p] <= '9') {
        uint32_t q = p;
        while (q < e && src[q] >= '0' && src[q] <= '9' && (q - p) < 4u) q++;
        if (q + 1u < e && (src[q] == '.' || src[q] == ')') &&
            (src[q + 1u] == ' ' || src[q + 1u] == '\t')) {
            uint32_t ts = md_skip_hs(src, q + 1u, e);
            if (out_ms) *out_ms = p;
            if (out_me) *out_me = q + 1u;
            if (out_ts) *out_ts = ts;
            if (out_te) *out_te = md_trim_right(src, ts, e);
            return true;
        }
    }
    return false;
}

/** Check whether the current header line plus next delimiter line form a valid GFM table. */
static bool md_is_table_start(const char *src, uint32_t len, uint32_t s, uint32_t e,
                              uint32_t next)
{
    if (!src || next >= len || !egui__dv_table_has_unescaped_pipe(src, s, e)) return false;
    uint32_t cs[DV_TABLE_MAX_COLS];
    uint32_t ce[DV_TABLE_MAX_COLS];
    uint32_t c1 = egui__dv_table_split_row(src, s, e, cs, ce);
    if (c1 == 0u) return false;
    uint32_t nnext = 0u;
    uint32_t le2 = md_line_end(src, len, next, &nnext);
    uint32_t c2 = 0u;
    if (!egui__dv_table_parse_sep(src, next, le2, (DvColAlign *)0, &c2)) return false;
    return c2 == c1;
}

/** Return true if line `[s, e)` interrupts a preceding paragraph by opening a new block kind. */
static bool md_line_starts_block(const char *src, uint32_t s, uint32_t e)
{
    return md_parse_fence(src, s, e, (char *)0, (uint32_t *)0, (uint32_t *)0, (uint32_t *)0) ||
           md_is_divider(src, s, e) ||
           md_is_heading(src, s, e, (uint16_t *)0, (uint32_t *)0, (uint32_t *)0) ||
           md_is_quote(src, s, e, (uint32_t *)0, (uint32_t *)0) ||
           md_is_list_item(src, s, e, (uint32_t *)0, (uint32_t *)0, (uint32_t *)0, (uint32_t *)0);
}

/**
 * Zero-malloc Markdown block parser emitting non-owning slices (`src + offset`, `len`) into
 * caller-supplied `out_blocks[0..max_blocks)`. Supports fenced code/diff blocks, headings,
 * horizontal rules, blockquotes, lists, GFM tables, and paragraphs while staying streaming-safe
 * on unclosed code fences.
 * @param src         Source Markdown/text buffer (must outlive `out_blocks`).
 * @param len         Byte length of `src`.
 * @param out_blocks  Caller-owned destination block array.
 * @param max_blocks  Capacity of `out_blocks`.
 * @return            Number of blocks populated in `out_blocks`.
 */
uint32_t egui_md_parse_blocks(const char *src, uint32_t len, GuiDocBlock *out_blocks,
                              uint32_t max_blocks)
{
    if (!src || len == 0u || !out_blocks || max_blocks == 0u) return 0u;
    uint32_t count = 0u;
    uint32_t pos = 0u;

    while (pos < len && count < max_blocks) {
        uint32_t next = 0u;
        uint32_t le = md_line_end(src, len, pos, &next);
        uint32_t ls = md_skip_hs(src, pos, le);
        if (ls >= le) {
            pos = next;
            continue;
        }

        GuiDocBlock blk;
        memset(&blk, 0, sizeof(blk));
        blk.id = count;

        char fence_ch = 0;
        uint32_t fence_cnt = 0u, lang_s = 0u, lang_e = 0u;
        uint16_t h_lvl = 1u;
        uint32_t ts = 0u, te = 0u, ms = 0u, me = 0u;

        if (md_parse_fence(src, pos, le, &fence_ch, &fence_cnt, &lang_s, &lang_e)) {
            uint32_t tok_s = lang_s;
            uint32_t tok_e = tok_s;
            while (tok_e < lang_e && src[tok_e] != ' ' && src[tok_e] != '\t') tok_e++;
            bool is_diff = md_ieq_lit(src + tok_s, tok_e - tok_s, "diff", 4u) ||
                           md_ieq_lit(src + tok_s, tok_e - tok_s, "patch", 5u);
            blk.kind = is_diff ? EGUI_DOC_DIFF : EGUI_DOC_CODE;
            uint32_t body_s = next;
            uint32_t body_e = body_s;
            uint32_t scan = next;
            bool closed = false;
            while (scan < len) {
                uint32_t snext = 0u;
                uint32_t sle = md_line_end(src, len, scan, &snext);
                char cf = 0;
                uint32_t ccnt = 0u, cls = 0u, cle = 0u;
                if (md_parse_fence(src, scan, sle, &cf, &ccnt, &cls, &cle) &&
                    cf == fence_ch && ccnt >= fence_cnt && cls == cle) {
                    body_e = (scan > body_s) ? scan : body_s;
                    /* Strip one trailing newline immediately before closing fence. */
                    if (body_e > body_s && src[body_e - 1u] == '\n') body_e--;
                    if (body_e > body_s && src[body_e - 1u] == '\r') body_e--;
                    pos = snext;
                    closed = true;
                    break;
                }
                body_e = sle;
                scan = snext;
            }
            if (!closed) {
                body_e = len;
                pos = len;
            }
            if (body_e > body_s) {
                blk.text = src + body_s;
                blk.text_len = body_e - body_s;
            }
            if (is_diff) {
                uint32_t rem_s = md_skip_hs(src, tok_e, lang_e);
                if (lang_e > rem_s) {
                    uint32_t ll = lang_e - rem_s;
                    blk.title = src + rem_s;
                    blk.title_len = (ll > 65535u) ? 65535u : (uint16_t)ll;
                } else if (blk.text && blk.text_len > 0u) {
                    md_diff_title_from_body(blk.text, blk.text_len, &blk.title, &blk.title_len);
                }
                if (!blk.title && tok_e > tok_s) {
                    uint32_t ll = tok_e - tok_s;
                    blk.title = src + tok_s;
                    blk.title_len = (ll > 65535u) ? 65535u : (uint16_t)ll;
                }
            } else if (lang_e > lang_s) {
                uint32_t ll = lang_e - lang_s;
                blk.title = src + lang_s;
                blk.title_len = (ll > 65535u) ? 65535u : (uint16_t)ll;
            }
            out_blocks[count++] = blk;
            continue;
        }

        if (md_is_divider(src, pos, le)) {
            blk.kind = EGUI_DOC_DIVIDER;
            out_blocks[count++] = blk;
            pos = next;
            continue;
        }

        if (md_is_heading(src, pos, le, &h_lvl, &ts, &te)) {
            blk.kind = EGUI_DOC_HEADING;
            blk.flags = h_lvl & EGUI_DOC_HEADING_MASK;
            if (te > ts) {
                blk.text = src + ts;
                blk.text_len = te - ts;
            }
            out_blocks[count++] = blk;
            pos = next;
            continue;
        }

        if (md_is_quote(src, pos, le, &ts, &te)) {
            blk.kind = EGUI_DOC_QUOTE;
            if (te > ts) {
                blk.text = src + ts;
                blk.text_len = te - ts;
            }
            out_blocks[count++] = blk;
            pos = next;
            continue;
        }

        if (md_is_list_item(src, pos, le, &ms, &me, &ts, &te)) {
            blk.kind = EGUI_DOC_LIST_ITEM;
            if (me > ms) {
                uint32_t ml = me - ms;
                blk.title = src + ms;
                blk.title_len = (ml > 65535u) ? 65535u : (uint16_t)ml;
            }
            if (te > ts) {
                blk.text = src + ts;
                blk.text_len = te - ts;
            }
            out_blocks[count++] = blk;
            pos = next;
            continue;
        }

        if (md_is_table_start(src, len, pos, le, next)) {
            uint32_t tbl_s = ls;
            uint32_t l2next = 0u;
            uint32_t l2e = md_line_end(src, len, next, &l2next);
            uint32_t tbl_e = md_trim_right(src, tbl_s, l2e);
            pos = l2next;
            while (pos < len) {
                uint32_t nnext = 0u;
                uint32_t nle = md_line_end(src, len, pos, &nnext);
                uint32_t nls = md_skip_hs(src, pos, nle);
                if (nls >= nle || md_line_starts_block(src, pos, nle) ||
                    !egui__dv_table_has_unescaped_pipe(src, nls, nle)) {
                    break;
                }
                tbl_e = md_trim_right(src, tbl_s, nle);
                pos = nnext;
            }
            blk.kind = EGUI_DOC_TABLE;
            if (tbl_e > tbl_s) {
                blk.text = src + tbl_s;
                blk.text_len = tbl_e - tbl_s;
            }
            out_blocks[count++] = blk;
            continue;
        }

        /* Merge consecutive plain lines into one paragraph block. */
        uint32_t para_s = ls;
        uint32_t para_e = md_trim_right(src, para_s, le);
        pos = next;
        while (pos < len) {
            uint32_t nnext = 0u;
            uint32_t nle = md_line_end(src, len, pos, &nnext);
            uint32_t nls = md_skip_hs(src, pos, nle);
            if (nls >= nle || md_line_starts_block(src, pos, nle) ||
                md_is_table_start(src, len, pos, nle, nnext)) {
                break;
            }
            para_e = md_trim_right(src, para_s, nle);
            pos = nnext;
        }
        blk.kind = EGUI_DOC_PARAGRAPH;
        if (para_e > para_s) {
            blk.text = src + para_s;
            blk.text_len = para_e - para_s;
        }
        out_blocks[count++] = blk;
    }
    return count;
}

#else
typedef int egui_disabled_tu_docview_md_t;
#endif /* EGUI_USE_DOCVIEW */
