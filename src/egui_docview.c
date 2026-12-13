/*
 * egui_docview.c - virtualized variable-height streaming AI document widget
 *                  (TAG_DOCVIEW) and zero-malloc incremental Markdown parser.
 *
 * Pure C11, zero malloc, zero float/double. All block positions are tracked in
 * 32-bit/64-bit pixel coordinates so documents easily exceed the 16-bit 32767px
 * container scroll limit while only painting blocks inside the clip rect.
 */
#include "egui_internal.h"
#include <string.h>

#define DV_DOC_GAP     (EGUI_DESKTOP ? 8 : 6)
#define DV_MIN_COL_W   24
#define DV_MAX_INT32   2147483000
#define DV_CODE_PAD    3
#define DV_MD_MAX_DEPTH 4u
#define DV_MD_MAX_SPAN  1024u

#define DV_RUN_BOLD   0x01u
#define DV_RUN_ITALIC 0x02u
#define DV_RUN_CODE   0x04u
#define DV_RUN_STRIKE 0x08u
#define DV_RUN_LINK   0x10u

typedef struct {
    uint32_t link_s;
    uint32_t url_off;
    uint32_t url_len;
    uint32_t lbl_off;
    uint32_t lbl_len;
} DvLinkInfo;

typedef struct {
    uint32_t off;
    uint32_t len;
    DvLinkInfo link;
    uint8_t style;
} DvInlineRun;

typedef enum {
    DV_WALK_MEASURE = 0,
    DV_WALK_PAINT   = 1,
    DV_WALK_HIT     = 2
} DvWalkMode;

typedef struct {
    int32_t total_h;
    int16_t text_x_rel;
    int32_t text_y_rel;
    int16_t text_w;
    int32_t text_h;
    uint8_t text_fs;
    bool text_bold;
    bool has_text;
    bool collapsed;
    int32_t hdr_h;
    int16_t copy_x1_rel;
    int32_t copy_y1_rel;
    int16_t copy_x2_rel;
    int32_t copy_y2_rel;
    bool has_copy;
} DvBlockMetrics;

static GuiColor dv_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static int16_t dv_clamp_i16(int64_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

static uint32_t dv_slice_len(const char *p, uint32_t len)
{
    if (!p) return 0u;
    if (len > 0u) return len;
    return (uint32_t)strlen(p);
}

static uint16_t dv_title_len(const char *p, uint16_t len)
{
    if (!p) return 0u;
    if (len > 0u) return len;
    size_t n = strlen(p);
    return (n > 65535u) ? 65535u : (uint16_t)n;
}

static uint8_t dv_utf8_char_len(uint8_t b)
{
    if (b < 0x80u) return 1u;
    if ((b & 0xE0u) == 0xC0u) return 2u;
    if ((b & 0xF0u) == 0xE0u) return 3u;
    if ((b & 0xF8u) == 0xF0u) return 4u;
    return 1u;
}

/* Measure one codepoint inside a length-bounded (possibly non-NUL-terminated)
 * string slice without reading past text_len. */
static int16_t dv_cp_width_bounded(const GuiCtx *ctx, const char *text, uint32_t text_len,
                                   uint32_t off, uint16_t *out_clen, uint8_t fs)
{
    if (!text || off >= text_len) {
        if (out_clen) *out_clen = 0u;
        return 0;
    }
    uint32_t avail = text_len - off;
    uint32_t copy_n = (avail < 4u) ? avail : 4u;
    char tmp[8];
    for (uint32_t i = 0u; i < copy_n; i++) tmp[i] = text[off + i];
    tmp[copy_n] = '\0';
    uint16_t clen = 0u;
    int16_t cw = egui__cp_width(ctx, tmp, &clen, fs);
    if (clen == 0u) clen = 1u;
    if (clen > avail) clen = (uint16_t)avail;
    if (out_clen) *out_clen = clen;
    return cw;
}

static int32_t dv_slice_width(const GuiCtx *ctx, const char *text, uint32_t start,
                              uint32_t end, uint8_t fs)
{
    if (!text || end <= start) return 0;
    int32_t w = 0;
    uint32_t off = start;
    while (off < end) {
        uint16_t clen = 0u;
        w += dv_cp_width_bounded(ctx, text, end, off, &clen, fs);
        if (clen == 0u) break;
        off += clen;
    }
    return w;
}

/* Paint a bounded string slice (not necessarily NUL-terminated) in safe chunks. */
static void dv_paint_slice(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip,
                           int16_t pen_x, int16_t pen_y,
                           const char *text, uint32_t len, uint8_t fs,
                           GuiColor color, bool bold)
{
    if (!text || len == 0u || !tile || !clip) return;
    char tmp[128];
    uint32_t off = 0u;
    int32_t cur_x = pen_x;
    while (off < len) {
        uint32_t chunk = 0u;
        int32_t chunk_w = 0;
        while (off + chunk < len) {
            uint16_t clen = 0u;
            int16_t cw = dv_cp_width_bounded(ctx, text, len, off + chunk, &clen, fs);
            if (clen == 0u) break;
            if (chunk + clen >= (uint32_t)sizeof(tmp)) {
                if (chunk == 0u) {
                    /* Single oversized sequence: copy up to buffer cap. */
                    clen = (uint16_t)(sizeof(tmp) - 1u);
                    for (uint32_t i = 0u; i < clen; i++) tmp[i] = text[off + i];
                    chunk = clen;
                    chunk_w += cw;
                }
                break;
            }
            for (uint32_t i = 0u; i < clen; i++) tmp[chunk + i] = text[off + chunk + i];
            chunk += clen;
            chunk_w += cw;
        }
        if (chunk == 0u) break;
        tmp[chunk] = '\0';
        if (cur_x <= clip->x2 && cur_x + chunk_w >= clip->x1) {
            int16_t px = dv_clamp_i16(cur_x);
            egui__paint_str_at(ctx, buf, stride, tile, clip, px, pen_y, tmp, fs, color);
            if (bold) {
                egui__paint_str_at(ctx, buf, stride, tile, clip, (int16_t)(px + 1), pen_y,
                                   tmp, fs, color);
            }
        }
        cur_x += chunk_w;
        off += chunk;
    }
}

static void dv_reset(GuiDocViewSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->blocks = (const GuiDocBlock *)0;
    s->count = 0u;
    s->flags = (uint8_t)(EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_FOLLOW_BOTTOM);
    s->sticky_bottom = true;
    s->layout_dirty = true;
    s->cached_font_size = 0u;
    s->cached_w = 0;
    s->scroll_y = 0;
    s->total_h_cache = 0;
    s->cp_stride = 1u;
    s->cp_count = 0u;
    for (uint16_t i = 0u; i < EGUI_DOCVIEW_CHECKPOINTS; i++) s->cp_y[i] = 0;
    for (uint16_t i = 0u; i < EGUI_DOCVIEW_TOGGLE_WORDS; i++) s->toggle_xor[i] = 0u;
    s->hover_copy_block = -1;
    s->hover_tool_block = -1;
    s->hover_link_block = -1;
    s->hover_link_s = 0u;
    s->dragging_sel = false;
    s->sel_anchor_block = 0u;
    s->sel_anchor_off = 0u;
    s->sel_caret_block = 0u;
    s->sel_caret_off = 0u;
    s->on_copy_code = (void (*)(GuiIdx, uint32_t, const char *, uint32_t, void *))0;
    s->on_toggle_block = (void (*)(GuiIdx, uint32_t, bool, void *))0;
    s->on_link_click = (void (*)(GuiIdx, uint32_t, const char *, uint32_t, const char *,
                                 uint32_t, void *))0;
}

static GuiDocViewSlot *find_dv(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DOCVIEW) {
        return (GuiDocViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        if (ctx->docviews[i].node == idx) return &ctx->docviews[i];
    }
    return (GuiDocViewSlot *)0;
}

static const GuiDocViewSlot *find_dv_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DOCVIEW) {
        return (const GuiDocViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        if (ctx->docviews[i].node == idx) return &ctx->docviews[i];
    }
    return (const GuiDocViewSlot *)0;
}

static GuiDocViewSlot *ensure_dv(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DOCVIEW) {
        return (GuiDocViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        if (ctx->docviews[i].node == EGUI_NULL_IDX) {
            dv_reset(&ctx->docviews[i]);
            ctx->docviews[i].node = idx;
            return &ctx->docviews[i];
        }
    }
    return (GuiDocViewSlot *)0;
}

static bool dv_block_collapsed_raw(const GuiDocViewSlot *s, uint32_t bi)
{
    if (!s || !s->blocks || bi >= s->count) return false;
    if (s->blocks[bi].kind != EGUI_DOC_TOOL_CALL) return false;
    bool base = (s->blocks[bi].flags & EGUI_DOC_COLLAPSED) != 0u;
    if (bi < (uint32_t)(EGUI_DOCVIEW_TOGGLE_WORDS * 32u)) {
        uint32_t w = s->toggle_xor[bi >> 5];
        if ((w >> (bi & 31u)) & 1u) base = !base;
    }
    return base;
}

static void dv_set_block_collapsed_raw(GuiDocViewSlot *s, uint32_t bi, bool collapsed)
{
    if (!s || !s->blocks || bi >= s->count) return;
    if (s->blocks[bi].kind != EGUI_DOC_TOOL_CALL) return;
    if (bi >= (uint32_t)(EGUI_DOCVIEW_TOGGLE_WORDS * 32u)) return;
    bool base = (s->blocks[bi].flags & EGUI_DOC_COLLAPSED) != 0u;
    uint32_t mask = 1u << (bi & 31u);
    if (collapsed != base) s->toggle_xor[bi >> 5] |= mask;
    else s->toggle_xor[bi >> 5] &= ~mask;
}

static bool dv_geometry(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                        int16_t *out_cx1, int16_t *out_cw, int16_t *out_pad_y,
                        uint8_t *out_base_fs, CssComputed *out_st)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DOCVIEW) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    GuiRect body = {
        (int16_t)(n->x + inset),
        (int16_t)(n->y + inset),
        (int16_t)(n->x + n->w - 1 - inset),
        (int16_t)(n->y + n->h - 1 - inset)
    };
    if (body.x2 < body.x1 || body.y2 < body.y1) return false;
    int16_t pad_x = EGUI_DESKTOP ? 10 : 6;
    int16_t pad_y = EGUI_DESKTOP ? 8 : 4;
    int16_t sb_gutter = 8;
    int16_t cx1 = (int16_t)(body.x1 + pad_x);
    int16_t cx2 = (int16_t)(body.x2 - pad_x - sb_gutter);
    int32_t cw = (int32_t)cx2 - cx1 + 1;
    if (cw < DV_MIN_COL_W) cw = DV_MIN_COL_W;
    if (cw > 32767) cw = 32767;
    if (out_body) *out_body = body;
    if (out_cx1) *out_cx1 = cx1;
    if (out_cw) *out_cw = (int16_t)cw;
    if (out_pad_y) *out_pad_y = pad_y;
    if (out_base_fs) {
        uint8_t fs = (uint8_t)(st.font_size & EGUI_FONT_SIZE_MASK);
        if (fs == 0u) fs = ctx->font ? ctx->font->height : 14u;
        *out_base_fs = fs;
    }
    if (out_st) *out_st = st;
    return true;
}

/* Word-wrapping walker shared across measure, paint, and hit-test. */
typedef struct {
    int32_t total_h;
    uint32_t hit_off;
    bool hit_is_link;
    DvLinkInfo hit_link;
} DvWalkRes;

static DvWalkRes dv_text_walk(const GuiCtx *ctx, DvWalkMode mode,
                              const char *text, uint32_t text_len,
                              uint8_t fs, int16_t max_w, bool bold,
                              GuiColor fg, bool has_sel,
                              uint32_t sel_a, uint32_t sel_b, GuiColor sel_bg,
                              GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t x0, int64_t y0_64,
                              int16_t hit_x, int64_t hit_y64)
{
    DvWalkRes res;
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    res.total_h = lh;
    res.hit_off = 0u;
    res.hit_is_link = false;
    memset(&res.hit_link, 0, sizeof(res.hit_link));

    if (max_w <= 4) max_w = 4;
    if (!text || text_len == 0u) {
        if (mode == DV_WALK_PAINT && has_sel && sel_a == 0u && sel_b > 0u &&
            y0_64 + lh - 1 >= clip->y1 && y0_64 <= clip->y2) {
            GuiRect sr = { x0, dv_clamp_i16(y0_64), (int16_t)(x0 + 3),
                           dv_clamp_i16(y0_64 + lh - 1) };
            GuiRect sc;
            if (egui__rect_intersect(sr, *clip, &sc)) {
                egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
            }
        }
        return res;
    }

    int32_t line_idx = 0;
    uint32_t off = 0u;
    int32_t target_line = -1;
    if (mode == DV_WALK_HIT) {
        if (hit_y64 < y0_64) target_line = 0;
        else target_line = (int32_t)((hit_y64 - y0_64) / lh);
    }
    bool hit_found = false;

    while (off <= text_len) {
        uint32_t line_start = off;
        uint32_t line_end = off;
        uint32_t next_off = text_len + 1u; /* sentinel for loop exit */
        int32_t line_w = 0;
        uint32_t last_space_end = 0u;
        bool has_space = false;
        int32_t w_at_space = 0;
        bool forced_nl = false;

        while (line_end < text_len) {
            char ch = text[line_end];
            if (ch == '\r') {
                forced_nl = true;
                next_off = line_end + 1u;
                if (next_off < text_len && text[next_off] == '\n') next_off++;
                break;
            }
            if (ch == '\n') {
                forced_nl = true;
                next_off = line_end + 1u;
                break;
            }
            uint16_t clen = 0u;
            int16_t cw = dv_cp_width_bounded(ctx, text, text_len, line_end, &clen, fs);
            if (clen == 0u) break;

            if (line_end > line_start && line_w + cw > max_w) {
                if (has_space && last_space_end > line_start) {
                    /* Trim trailing spaces from wrapped line. */
                    uint32_t vis_end = last_space_end;
                    while (vis_end > line_start && text[vis_end - 1u] == ' ') vis_end--;
                    next_off = last_space_end;
                    line_end = vis_end;
                    line_w = w_at_space;
                } else {
                    next_off = line_end;
                }
                break;
            }

            line_w += cw;
            line_end += clen;
            if (ch == ' ') {
                last_space_end = line_end;
                w_at_space = line_w;
                has_space = true;
            }
        }

        if (line_end == text_len && !forced_nl) {
            next_off = text_len + 1u;
        }

        int64_t ly64 = y0_64 + (int64_t)line_idx * lh;
        if (mode == DV_WALK_PAINT &&
            ly64 + lh - 1 >= (int64_t)clip->y1 && ly64 <= (int64_t)clip->y2) {
            int16_t ly = dv_clamp_i16(ly64);
            int16_t ly2 = dv_clamp_i16(ly64 + lh - 1);
            if (has_sel) {
                bool covers_nl = (next_off <= text_len && sel_a < next_off && sel_b >= next_off);
                uint32_t sa = (sel_a > line_start) ? sel_a : line_start;
                uint32_t sb = (sel_b < line_end) ? sel_b : line_end;
                if (sa < sb) {
                    int32_t x1_off = dv_slice_width(ctx, text, line_start, sa, fs);
                    int32_t x2_off = x1_off + dv_slice_width(ctx, text, sa, sb, fs);
                    if (covers_nl) x2_off += 4;
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x2_off - 1), ly2 };
                    GuiRect sc;
                    if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                } else if (covers_nl) {
                    int32_t x1_off = dv_slice_width(ctx, text, line_start, line_end, fs);
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x1_off + 3), ly2 };
                    GuiRect sc;
                    if (egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                }
            }
            if (line_end > line_start) {
                dv_paint_slice(ctx, buf, stride, tile, clip, x0, ly,
                               text + line_start, line_end - line_start, fs, fg, bold);
            }
        } else if (mode == DV_WALK_HIT && !hit_found && line_idx == target_line) {
            int32_t rel_x = (int32_t)hit_x - x0;
            uint32_t cur = line_start;
            int32_t acc = 0;
            if (rel_x <= 0) {
                res.hit_off = line_start;
            } else {
                while (cur < line_end) {
                    uint16_t clen = 0u;
                    int16_t cw = dv_cp_width_bounded(ctx, text, line_end, cur, &clen, fs);
                    if (clen == 0u) break;
                    if (acc + cw / 2 >= rel_x) break;
                    acc += cw;
                    cur += clen;
                }
                res.hit_off = cur;
            }
            hit_found = true;
            break;
        }

        line_idx++;
        if (next_off > text_len) {
            if (forced_nl && next_off == text_len + 1u) {
                /* trailing empty line already accounted when off reaches text_len; done */
            }
            break;
        }
        /* Avoid hanging if non-progress ever occurred. */
        if (next_off <= off) off = line_end + 1u;
        else off = next_off;
        if (off == text_len && forced_nl) {
            /* Trailing newline creates one final empty line. */
            if (mode == DV_WALK_HIT && !hit_found && line_idx == target_line) {
                res.hit_off = text_len;
                hit_found = true;
            }
            line_idx++;
            break;
        }
    }

    if (mode == DV_WALK_HIT && !hit_found) {
        res.hit_off = text_len;
    }
    if (line_idx < 1) line_idx = 1;
    res.total_h = (int32_t)line_idx * lh;
    return res;
}

/* ================================================================ Inline MD */

static bool dv_use_inline_md(const GuiDocViewSlot *s, const GuiDocBlock *b)
{
    if (!b || (b->flags & EGUI_DOC_PLAIN_TEXT) != 0u) return false;
    if (s && (s->flags & EGUI_DOCVIEW_PLAIN_TEXT) != 0u) return false;
    return b->kind == EGUI_DOC_PARAGRAPH || b->kind == EGUI_DOC_HEADING ||
           b->kind == EGUI_DOC_QUOTE || b->kind == EGUI_DOC_LIST_ITEM;
}

static bool dv_has_md_special(const char *text, uint32_t len)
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

static bool dv_is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool dv_is_alnum(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           ((uint8_t)c >= 0x80u);
}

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
    while (pos + bt < limit && text[pos + bt] == '`' && bt < 9u) bt++;
    if (bt == 0u || bt > 8u) return 0u;
    uint32_t p = pos + bt;
    while (p < limit) {
        if (text[p] == '`') {
            uint32_t rc = 0u;
            while (p + rc < limit && text[p + rc] == '`' && rc <= bt + 1u) rc++;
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

typedef void (*DvRunEmitFn)(const DvInlineRun *run, void *user);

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

static void dv_md_scan_range(const char *text, uint32_t start, uint32_t end,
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
            while (pos + bt < end && text[pos + bt] == '`' && bt < 9u) bt++;
            if (bt > 8u) {
                pos += bt;
                continue;
            }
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
                        dv_md_scan_range(text, pos + 1u, close_br,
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
                dv_md_scan_range(text, pos + 2u, close_pos, (uint8_t)(style | DV_RUN_STRIKE),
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
                        }
                        if (text[p] == c) {
                            uint32_t rc = 0u;
                            while (p + rc < limit && text[p + rc] == c) rc++;
                            uint32_t cand = 0u;
                            if (dc == 1u && rc == 1u) {
                                cand = p;
                            } else if (dc == 2u && (rc == 2u || rc == 3u)) {
                                cand = (rc == 3u) ? (p + 1u) : p;
                            } else if (dc == 3u && rc == 3u) {
                                cand = p;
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
                        dv_md_scan_range(text, pos + dc, close_pos, (uint8_t)(style | add),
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

static bool dv_is_dark_color(GuiColor c)
{
#if EGUI_COLOR_DEPTH == 32
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    return (r + g + b) < 384u;
#else
    uint32_t r = ((c >> 11) & 0x1Fu) * 8u;
    uint32_t g = ((c >> 5) & 0x3Fu) * 4u;
    uint32_t b = (c & 0x1Fu) * 8u;
    return (r + g + b) < 384u;
#endif
}

static GuiColor dv_code_pill_bg(void)
{
    return dv_col(0x2E64748Bu, 0xE73Cu);
}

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
        dv_paint_slice(ctx, buf, stride, tile, clip, pen_x, pen_y, text, len, fs, color, bold);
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
                dv_paint_slice(ctx, buf, stride, tile, &sc,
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
                dv_paint_slice(ctx, buf, stride, tile, &sc,
                               (int16_t)(pen_x + dx[i]), pen_y, text, len, fs, color, bold);
            }
        }
    }
}

typedef struct {
    const GuiCtx *ctx;
    DvWalkMode mode;
    const char *text;
    uint32_t text_len;
    uint8_t base_fs;
    int16_t max_w;
    GuiColor fg;
    bool has_sel;
    uint32_t sel_a;
    uint32_t sel_b;
    GuiColor sel_bg;
    bool is_dark_bg;
    bool hover_link_active;
    uint32_t hover_link_s;
    GuiColor *buf;
    int16_t stride;
    const GuiRect *tile;
    const GuiRect *clip;
    int16_t x0;
    int64_t y0_64;
    int16_t hit_x;
    int64_t hit_y64;
    int16_t lh;
    int32_t cur_x;
    int32_t cur_line;
    bool code_in_line;
    uint8_t prev_style;
    int32_t target_line;
    bool line_hit_started;
    bool hit_off_locked;
    uint32_t hit_off;
    bool hit_is_link;
    DvLinkInfo hit_link;
} DvMdWalkCtx;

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

    if (w->has_sel && w->sel_a < w->sel_b &&
        chunk_off + chunk_len > w->sel_a && chunk_off < w->sel_b) {
        uint32_t oa = (w->sel_a > chunk_off) ? w->sel_a : chunk_off;
        uint32_t ob = (w->sel_b < chunk_off + chunk_len) ? w->sel_b : (chunk_off + chunk_len);
        if (oa < ob) {
            int32_t sx1_off = dv_slice_width(w->ctx, w->text, chunk_off, oa, rfs);
            int32_t sx2_off = sx1_off + dv_slice_width(w->ctx, w->text, oa, ob, rfs);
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
            fg = is_hov_link ? dv_col(0xFF93C5FDu, 0x231Du) : dv_col(0xFF60A5FAu, 0x231Du);
        } else {
            fg = is_hov_link ? dv_col(0xFF1D4ED8u, 0x1A7Bu) : dv_col(0xFF2563EBu, 0x231Du);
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
        int16_t cw = dv_cp_width_bounded(w->ctx, w->text, chunk_off + chunk_len,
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
    w->cur_x = 0;
    w->cur_line++;
    w->prev_style = 0u;
}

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

    uint8_t rfs = is_code ? (uint8_t)(w->base_fs | EGUI_FONT_MONO) : w->base_fs;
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
            int16_t sw = dv_cp_width_bounded(w->ctx, w->text, end, pos, &clen, rfs);
            if (clen == 0u) clen = 1u;
            int32_t open_pad = (is_code && !w->code_in_line) ? DV_CODE_PAD : 0;
            if (w->cur_x > 0 && w->cur_x + open_pad + sw > w->max_w) {
                if (w->code_in_line) {
                    dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                       w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                       w->lh, &w->code_in_line);
                }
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
            int16_t cw = dv_cp_width_bounded(w->ctx, w->text, end, pos, &clen, rfs);
            if (clen == 0u) break;
            ww += cw;
            pos += clen;
        }
        uint32_t w_bytes = pos - w_start;
        if (w_bytes == 0u) break;
        int32_t adv_w = ww + ((run->style & DV_RUN_BOLD) ? 1 : 0);
        int32_t open_pad = (is_code && !w->code_in_line) ? DV_CODE_PAD : 0;
        int32_t close_pad = is_code ? DV_CODE_PAD : 0;

        if (w->cur_x > 0 && w->cur_x + open_pad + adv_w + close_pad + italic_pad > w->max_w) {
            if (w->code_in_line) {
                dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                   w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                   w->lh, &w->code_in_line);
            }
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
                int16_t cw = dv_cp_width_bounded(w->ctx, w->text, w_start + w_bytes,
                                                 cp_pos, &clen, rfs);
                if (clen == 0u) break;
                int32_t cp_open = (is_code && !w->code_in_line) ? DV_CODE_PAD : 0;
                if (w->cur_x > 0 && w->cur_x + cp_open + cw + italic_pad > w->max_w) {
                    if (w->code_in_line) {
                        dv_code_close_line(w->mode, w->buf, w->stride, w->tile, w->clip,
                                           w->x0, w->y0_64, &w->cur_x, w->cur_line,
                                           w->lh, &w->code_in_line);
                    }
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

static DvWalkRes dv_md_walk(const GuiCtx *ctx, DvWalkMode mode,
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
        return dv_text_walk(ctx, mode, text, text_len, fs, max_w, bold, fg,
                            has_sel, sel_a, sel_b, sel_bg, buf, stride, tile, clip,
                            x0, y0_64, hit_x, hit_y64);
    }

    DvMdWalkCtx w;
    memset(&w, 0, sizeof(w));
    w.ctx = ctx;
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
    dv_md_scan_range(text, 0u, text_len, base_style, (const DvLinkInfo *)0, 0u,
                     dv_md_emit_run, &w);
    if (w.code_in_line) {
        dv_code_close_line(mode, buf, stride, tile, clip, x0, y0_64,
                           &w.cur_x, w.cur_line, lh, &w.code_in_line);
    }

    if (mode == DV_WALK_HIT) {
        res.hit_off = w.line_hit_started ? w.hit_off : text_len;
        res.hit_is_link = w.hit_is_link;
        res.hit_link = w.hit_link;
    }
    res.total_h = (w.cur_line + 1) * lh;
    return res;
}

static DvWalkRes dv_walk_block_text(const GuiCtx *ctx, const GuiDocViewSlot *s,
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
    if (dv_use_inline_md(s, b) && dv_has_md_special(text, text_len)) {
        return dv_md_walk(ctx, mode, text, text_len, fs, max_w, bold, fg, is_dark_bg,
                          hover_link_active, hover_link_s, has_sel, sel_a, sel_b, sel_bg,
                          buf, stride, tile, clip, x0, y0_64, hit_x, hit_y64);
    }
    return dv_text_walk(ctx, mode, text, text_len, fs, max_w, bold, fg,
                        has_sel, sel_a, sel_b, sel_bg, buf, stride, tile, clip,
                        x0, y0_64, hit_x, hit_y64);
}

static void dv_block_metrics(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                             int16_t cw, uint8_t base_fs, DvBlockMetrics *out)
{
    memset(out, 0, sizeof(*out));
    if (!s || !s->blocks || bi >= s->count) return;
    const GuiDocBlock *b = &s->blocks[bi];
    uint32_t tlen = dv_slice_len(b->text, b->text_len);
    uint16_t ttl_len = dv_title_len(b->title, b->title_len);
    uint8_t fs = (uint8_t)(base_fs & EGUI_FONT_SIZE_MASK);
    if (fs == 0u) fs = 14u;

    switch (b->kind) {
    case EGUI_DOC_HEADING: {
        uint8_t lvl = (uint8_t)(b->flags & EGUI_DOC_HEADING_MASK);
        uint8_t boost = EGUI_DESKTOP ? ((lvl <= 1u) ? 6u : (lvl == 2u ? 3u : 1u))
                                     : ((lvl <= 1u) ? 4u : (lvl == 2u ? 2u : 0u));
        uint8_t h_fs = (uint8_t)((fs + boost > 64u) ? 64u : (fs + boost));
        DvWalkRes wr = dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, h_fs,
                                          cw, true, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                          (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                          0, 0, 0, 0);
        out->text_x_rel = 0;
        out->text_y_rel = 2;
        out->text_w = cw;
        out->text_h = wr.total_h;
        out->text_fs = h_fs;
        out->text_bold = true;
        out->has_text = true;
        out->total_h = 2 + wr.total_h + ((lvl <= 1u) ? 6 : 2);
        break;
    }
    case EGUI_DOC_CODE: {
        int16_t pad = EGUI_DESKTOP ? 8 : 6;
        uint8_t hdr_fs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
        int16_t hdr_lh = egui_font_line_height(ctx, hdr_fs);
        if (hdr_lh <= 0) hdr_lh = 12;
        int32_t hdr_h = (int32_t)hdr_lh + 8;
        int16_t copy_w = EGUI_DESKTOP ? 52 : 44;
        if (copy_w > cw / 2) copy_w = (int16_t)(cw / 2);
        uint8_t code_fs = (uint8_t)(fs | EGUI_FONT_MONO);
        int16_t tw = (int16_t)(cw - pad * 2);
        if (tw < 8) tw = 8;
        DvWalkRes wr = dv_text_walk(ctx, DV_WALK_MEASURE, b->text, tlen, code_fs, tw, false,
                                    0u, false, 0u, 0u, 0u,
                                    (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                    0, 0, 0, 0);
        out->hdr_h = hdr_h;
        out->has_copy = true;
        out->copy_x2_rel = (int16_t)(cw - 7);
        out->copy_x1_rel = (int16_t)(out->copy_x2_rel - copy_w + 1);
        out->copy_y1_rel = 3;
        out->copy_y2_rel = hdr_h - 4;
        if (out->copy_y2_rel < out->copy_y1_rel + 8) out->copy_y2_rel = out->copy_y1_rel + 8;
        out->text_x_rel = pad;
        out->text_y_rel = hdr_h + 1 + pad;
        out->text_w = tw;
        out->text_h = wr.total_h;
        out->text_fs = code_fs;
        out->has_text = true;
        out->total_h = hdr_h + 1 + pad * 2 + wr.total_h;
        break;
    }
    case EGUI_DOC_QUOTE: {
        int16_t indent = EGUI_DESKTOP ? 12 : 8;
        int16_t pad_v = 4;
        int16_t tw = (int16_t)(cw - indent - 6);
        if (tw < 8) tw = 8;
        DvWalkRes wr = dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
                                          tw, false, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                          (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                          0, 0, 0, 0);
        out->text_x_rel = indent;
        out->text_y_rel = pad_v;
        out->text_w = tw;
        out->text_h = wr.total_h;
        out->text_fs = fs;
        out->has_text = true;
        out->total_h = pad_v * 2 + wr.total_h;
        break;
    }
    case EGUI_DOC_LIST_ITEM: {
        int16_t indent = EGUI_DESKTOP ? 20 : 14;
        int16_t tw = (int16_t)(cw - indent);
        if (tw < 8) tw = 8;
        DvWalkRes wr = dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
                                          tw, false, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                          (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                          0, 0, 0, 0);
        out->text_x_rel = indent;
        out->text_y_rel = 0;
        out->text_w = tw;
        out->text_h = wr.total_h;
        out->text_fs = fs;
        out->has_text = true;
        out->total_h = wr.total_h;
        break;
    }
    case EGUI_DOC_TOOL_CALL: {
        int16_t pad = EGUI_DESKTOP ? 8 : 6;
        int16_t hdr_lh = egui_font_line_height(ctx, fs);
        if (hdr_lh <= 0) hdr_lh = 14;
        int32_t hdr_h = (int32_t)hdr_lh + 10;
        bool collapsed = dv_block_collapsed_raw(s, bi);
        out->hdr_h = hdr_h;
        out->collapsed = collapsed;
        if (collapsed) {
            out->has_text = false;
            out->total_h = hdr_h;
        } else {
            uint8_t body_fs = (uint8_t)(fs | EGUI_FONT_MONO);
            int16_t tw = (int16_t)(cw - pad * 2);
            if (tw < 8) tw = 8;
            DvWalkRes wr = dv_text_walk(ctx, DV_WALK_MEASURE, b->text, tlen, body_fs, tw, false,
                                        0u, false, 0u, 0u, 0u,
                                        (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                        0, 0, 0, 0);
            out->text_x_rel = pad;
            out->text_y_rel = hdr_h + 1 + pad;
            out->text_w = tw;
            out->text_h = wr.total_h;
            out->text_fs = body_fs;
            out->has_text = true;
            out->total_h = hdr_h + 1 + pad * 2 + wr.total_h;
        }
        break;
    }
    case EGUI_DOC_DIVIDER: {
        out->has_text = false;
        out->total_h = 12;
        break;
    }
    case EGUI_DOC_PARAGRAPH:
    default: {
        bool is_user = (b->flags & EGUI_DOC_ROLE_USER) != 0u;
        int16_t pad = is_user ? (EGUI_DESKTOP ? 8 : 6) : 0;
        int32_t title_h = 0;
        if (ttl_len > 0u) {
            uint8_t tfs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
            int16_t tlh = egui_font_line_height(ctx, tfs);
            if (tlh <= 0) tlh = 12;
            title_h = (int32_t)tlh + 3;
        }
        int16_t tw = (int16_t)(cw - pad * 2);
        if (tw < 8) tw = 8;
        DvWalkRes wr = dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
                                          tw, false, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                          (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                          0, 0, 0, 0);
        out->hdr_h = title_h;
        out->text_x_rel = pad;
        out->text_y_rel = pad + title_h;
        out->text_w = tw;
        out->text_h = wr.total_h;
        out->text_fs = fs;
        out->has_text = true;
        out->total_h = pad * 2 + title_h + wr.total_h;
        break;
    }
    }
}

static bool dv_cache_valid(const GuiDocViewSlot *s, int16_t cw, uint8_t base_fs)
{
    return s && !s->layout_dirty && s->cached_w == cw && s->cached_font_size == base_fs;
}

static void dv_rebuild_cache(const GuiCtx *ctx, GuiDocViewSlot *s, int16_t cw,
                             int16_t pad_y, uint8_t base_fs)
{
    if (!s) return;
    s->cached_w = cw;
    s->cached_font_size = base_fs;
    s->layout_dirty = false;
    s->cp_count = 0u;
    s->cp_stride = 1u;

    if (!s->blocks || s->count == 0u) {
        s->total_h_cache = (int32_t)pad_y * 2;
        return;
    }

    uint32_t stride = (s->count + (uint32_t)EGUI_DOCVIEW_CHECKPOINTS - 1u) /
                      (uint32_t)EGUI_DOCVIEW_CHECKPOINTS;
    if (stride == 0u) stride = 1u;
    s->cp_stride = stride;

    int64_t y = pad_y;
    for (uint32_t i = 0u; i < s->count; i++) {
        if ((i % stride) == 0u && s->cp_count < EGUI_DOCVIEW_CHECKPOINTS) {
            s->cp_y[s->cp_count++] = (y > DV_MAX_INT32) ? DV_MAX_INT32 : (int32_t)y;
        }
        DvBlockMetrics bm;
        dv_block_metrics(ctx, s, i, cw, base_fs, &bm);
        y += bm.total_h;
        if (i + 1u < s->count) y += DV_DOC_GAP;
        if (y > DV_MAX_INT32) y = DV_MAX_INT32;
    }
    y += pad_y;
    if (y > DV_MAX_INT32) y = DV_MAX_INT32;
    s->total_h_cache = (int32_t)y;
}

static int32_t dv_compute_total_h_c(const GuiCtx *ctx, const GuiDocViewSlot *s,
                                    int16_t cw, int16_t pad_y, uint8_t base_fs)
{
    if (!s || !s->blocks || s->count == 0u) return (int32_t)pad_y * 2;
    if (dv_cache_valid(s, cw, base_fs)) return s->total_h_cache;
    int64_t y = pad_y;
    for (uint32_t i = 0u; i < s->count; i++) {
        DvBlockMetrics bm;
        dv_block_metrics(ctx, s, i, cw, base_fs, &bm);
        y += bm.total_h;
        if (i + 1u < s->count) y += DV_DOC_GAP;
        if (y > DV_MAX_INT32) return DV_MAX_INT32;
    }
    y += pad_y;
    if (y > DV_MAX_INT32) y = DV_MAX_INT32;
    return (int32_t)y;
}

static void dv_find_start_block(const GuiDocViewSlot *s, int16_t cw, int16_t pad_y,
                                uint8_t base_fs, int32_t target_y,
                                uint32_t *out_bi, int64_t *out_y)
{
    if (!dv_cache_valid(s, cw, base_fs) || s->cp_count == 0u || target_y <= pad_y) {
        *out_bi = 0u;
        *out_y = pad_y;
        return;
    }
    uint16_t lo = 0u;
    uint16_t hi = (uint16_t)(s->cp_count - 1u);
    uint16_t best = 0u;
    while (lo <= hi) {
        uint16_t mid = (uint16_t)(lo + (hi - lo) / 2u);
        if (s->cp_y[mid] <= target_y) {
            best = mid;
            lo = (uint16_t)(mid + 1u);
        } else {
            if (mid == 0u) break;
            hi = (uint16_t)(mid - 1u);
        }
    }
    uint32_t bi = (uint32_t)best * s->cp_stride;
    if (bi >= s->count) {
        *out_bi = 0u;
        *out_y = pad_y;
        return;
    }
    *out_bi = bi;
    *out_y = s->cp_y[best];
}

static bool dv_block_y_c(const GuiCtx *ctx, const GuiDocViewSlot *s,
                         int16_t cw, int16_t pad_y, uint8_t base_fs,
                         uint32_t target_bi, int64_t *out_y, DvBlockMetrics *out_bm)
{
    if (!s || !s->blocks || target_bi >= s->count) return false;
    uint32_t bi = 0u;
    int64_t y = pad_y;
    if (dv_cache_valid(s, cw, base_fs) && s->cp_count > 0u && s->cp_stride > 0u) {
        uint32_t cp_idx = target_bi / s->cp_stride;
        if (cp_idx >= s->cp_count) cp_idx = s->cp_count - 1u;
        bi = cp_idx * s->cp_stride;
        y = s->cp_y[cp_idx];
    }
    for (; bi < target_bi; bi++) {
        DvBlockMetrics bm;
        dv_block_metrics(ctx, s, bi, cw, base_fs, &bm);
        y += bm.total_h + DV_DOC_GAP;
        if (y > DV_MAX_INT32) y = DV_MAX_INT32;
    }
    DvBlockMetrics bm;
    dv_block_metrics(ctx, s, target_bi, cw, base_fs, &bm);
    if (out_y) *out_y = y;
    if (out_bm) *out_bm = bm;
    return true;
}

static int32_t dv_max_scroll_c(const GuiCtx *ctx, GuiIdx idx, const GuiDocViewSlot *s,
                               GuiRect *out_body, int32_t *out_total_h)
{
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        if (out_total_h) *out_total_h = 0;
        return 0;
    }
    (void)cx1;
    int32_t total_h = dv_compute_total_h_c(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    if (out_body) *out_body = body;
    if (out_total_h) *out_total_h = total_h;
    return max_s;
}

static void dv_sync_scroll(GuiCtx *ctx, GuiIdx idx, GuiDocViewSlot *s, bool pin_if_sticky)
{
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        s->layout_dirty = true;
        return;
    }
    (void)cx1;
    dv_rebuild_cache(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (s->total_h_cache > view_h) ? (s->total_h_cache - view_h) : 0;
    if (pin_if_sticky && (s->flags & EGUI_DOCVIEW_FOLLOW_BOTTOM) != 0u && s->sticky_bottom) {
        s->scroll_y = max_s;
        s->sticky_bottom = true;
    } else {
        if (s->scroll_y < 0) s->scroll_y = 0;
        if (s->scroll_y > max_s) s->scroll_y = max_s;
        s->sticky_bottom = (max_s <= 0 || s->scroll_y >= max_s - 4);
    }
}

static bool dv_has_nonempty_sel_c(const GuiDocViewSlot *s,
                                  uint32_t *out_sb, uint32_t *out_so,
                                  uint32_t *out_eb, uint32_t *out_eo)
{
    if (!s || !s->blocks || s->count == 0u) return false;
    uint32_t sb = s->sel_anchor_block;
    uint32_t so = s->sel_anchor_off;
    uint32_t eb = s->sel_caret_block;
    uint32_t eo = s->sel_caret_off;
    if (sb >= s->count) {
        sb = s->count - 1u;
        so = dv_slice_len(s->blocks[sb].text, s->blocks[sb].text_len);
    } else {
        uint32_t sl = dv_slice_len(s->blocks[sb].text, s->blocks[sb].text_len);
        if (so > sl) so = sl;
    }
    if (eb >= s->count) {
        eb = s->count - 1u;
        eo = dv_slice_len(s->blocks[eb].text, s->blocks[eb].text_len);
    } else {
        uint32_t el = dv_slice_len(s->blocks[eb].text, s->blocks[eb].text_len);
        if (eo > el) eo = el;
    }
    if (sb > eb || (sb == eb && so > eo)) {
        uint32_t tb = sb, to = so;
        sb = eb; so = eo;
        eb = tb; eo = to;
    }
    if (sb == eb && so == eo) return false;
    if (out_sb) *out_sb = sb;
    if (out_so) *out_so = so;
    if (out_eb) *out_eb = eb;
    if (out_eo) *out_eo = eo;
    return true;
}

typedef enum {
    DV_HIT_NONE = 0,
    DV_HIT_COPY_BTN = 1,
    DV_HIT_TOOL_HEADER = 2,
    DV_HIT_TEXT = 3
} DvHitPart;

static DvHitPart dv_hit_test_point(const GuiCtx *ctx, GuiIdx idx, const GuiDocViewSlot *s,
                                   int16_t x, int16_t y,
                                   uint32_t *out_bi, uint32_t *out_off,
                                   bool *out_is_link, DvLinkInfo *out_link)
{
    if (out_is_link) *out_is_link = false;
    if (out_link) memset(out_link, 0, sizeof(*out_link));
    if (!s || !s->blocks || s->count == 0u) return DV_HIT_NONE;
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        return DV_HIT_NONE;
    }
    if (x < body.x1 || x > body.x2 || y < body.y1 || y > body.y2) return DV_HIT_NONE;

    int32_t total_h = dv_compute_total_h_c(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int32_t doc_y = (int32_t)(y - body.y1) + sy;
    uint32_t bi = 0u;
    int64_t cur_y = pad_y;
    dv_find_start_block(s, cw, pad_y, base_fs, doc_y, &bi, &cur_y);

    uint32_t closest_text_bi = s->count;
    uint32_t closest_text_off = 0u;
    int64_t best_dist = 0x7FFFFFFF;

    for (; bi < s->count; bi++) {
        DvBlockMetrics bm;
        dv_block_metrics(ctx, s, bi, cw, base_fs, &bm);
        int64_t btop = cur_y;
        int64_t bbot = cur_y + bm.total_h - 1;
        int64_t sy1 = (int64_t)body.y1 + btop - sy;
        int64_t sy2 = (int64_t)body.y1 + bbot - sy;

        if (bm.has_copy && x >= cx1 + bm.copy_x1_rel && x <= cx1 + bm.copy_x2_rel &&
            (int64_t)y >= sy1 + bm.copy_y1_rel && (int64_t)y <= sy1 + bm.copy_y2_rel) {
            if (out_bi) *out_bi = bi;
            if (out_off) *out_off = 0u;
            return DV_HIT_COPY_BTN;
        }
        if (s->blocks[bi].kind == EGUI_DOC_TOOL_CALL &&
            x >= cx1 && x <= cx1 + cw - 1 &&
            (int64_t)y >= sy1 && (int64_t)y < sy1 + bm.hdr_h) {
            if (out_bi) *out_bi = bi;
            if (out_off) *out_off = 0u;
            return DV_HIT_TOOL_HEADER;
        }
        if (bm.has_text) {
            int64_t dist = 0;
            if ((int64_t)y < sy1) dist = sy1 - (int64_t)y;
            else if ((int64_t)y > sy2) dist = (int64_t)y - sy2;
            if (dist < best_dist) {
                best_dist = dist;
                closest_text_bi = bi;
                const GuiDocBlock *b = &s->blocks[bi];
                uint32_t tlen = dv_slice_len(b->text, b->text_len);
                DvWalkRes wr = dv_walk_block_text(
                    ctx, s, b, DV_WALK_HIT, b->text, tlen, bm.text_fs, bm.text_w,
                    bm.text_bold, 0u, false, false, 0u, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                    (const GuiRect *)0, (const GuiRect *)0,
                    (int16_t)(cx1 + bm.text_x_rel), sy1 + bm.text_y_rel, x, (int64_t)y);
                closest_text_off = wr.hit_off;
                if (dist == 0 && wr.hit_is_link) {
                    if (out_is_link) *out_is_link = true;
                    if (out_link) *out_link = wr.hit_link;
                } else if (dist == 0) {
                    if (out_is_link) *out_is_link = false;
                }
            }
        }
        if (btop > doc_y && closest_text_bi < s->count) break;
        cur_y += bm.total_h + DV_DOC_GAP;
    }

    if (closest_text_bi < s->count) {
        if (out_bi) *out_bi = closest_text_bi;
        if (out_off) *out_off = closest_text_off;
        return DV_HIT_TEXT;
    }
    return DV_HIT_NONE;
}

/* ================================================================ Internal */

void egui__docview_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        dv_reset(&ctx->docviews[i]);
    }
}

void egui__docview_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        if (ctx->docviews[i].node == idx) {
            dv_reset(&ctx->docviews[i]);
        }
    }
}

void egui__docview_on_layout(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    dv_sync_scroll(ctx, idx, s, true);
}

bool egui__docview_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                  int32_t *out_max_scroll, int64_t *out_total_h,
                                  int32_t *out_scroll_y)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    if (body.x2 < body.x1 || body.y2 < body.y1) return false;
    if (out_body) *out_body = body;
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = (int64_t)total_h;
    if (out_scroll_y) {
        int32_t sy = s ? s->scroll_y : 0;
        if (sy < 0) sy = 0;
        if (sy > max_s) sy = max_s;
        *out_scroll_y = sy;
    }
    return true;
}

void egui__docview_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    uint32_t bi = 0u, off = 0u;
    bool is_link = false;
    DvLinkInfo li;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off, &is_link, &li);
    int32_t new_copy = (part == DV_HIT_COPY_BTN) ? (int32_t)bi : -1;
    int32_t new_tool = (part == DV_HIT_TOOL_HEADER) ? (int32_t)bi : -1;
    int32_t new_link_blk = (part == DV_HIT_TEXT && is_link) ? (int32_t)bi : -1;
    uint32_t new_link_s = (new_link_blk >= 0) ? li.link_s : 0u;
    if (s->hover_copy_block != new_copy || s->hover_tool_block != new_tool ||
        s->hover_link_block != new_link_blk || s->hover_link_s != new_link_s) {
        s->hover_copy_block = new_copy;
        s->hover_tool_block = new_tool;
        s->hover_link_block = new_link_blk;
        s->hover_link_s = new_link_s;
        egui_invalidate_node(ctx, idx);
    }
}

void egui__docview_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    if (s->hover_copy_block != -1 || s->hover_tool_block != -1 ||
        s->hover_link_block != -1 || s->hover_link_s != 0u) {
        s->hover_copy_block = -1;
        s->hover_tool_block = -1;
        s->hover_link_block = -1;
        s->hover_link_s = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

GuiCursor egui__docview_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s) return EGUI_CURSOR_DEFAULT;
    if (s->hover_copy_block >= 0 || s->hover_tool_block >= 0 || s->hover_link_block >= 0) {
        return EGUI_CURSOR_POINTER;
    }
    return (s->flags & EGUI_DOCVIEW_SELECTABLE) ? EGUI_CURSOR_TEXT : EGUI_CURSOR_DEFAULT;
}

void egui__docview_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s || (s->flags & EGUI_DOCVIEW_SELECTABLE) == 0u) return;
    uint32_t bi = 0u, off = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off,
                                       (bool *)0, (DvLinkInfo *)0);
    if (part == DV_HIT_COPY_BTN || part == DV_HIT_TOOL_HEADER) {
        s->dragging_sel = false;
        return;
    }
    if (part == DV_HIT_TEXT) {
        s->dragging_sel = true;
        s->sel_anchor_block = bi;
        s->sel_anchor_off = off;
        s->sel_caret_block = bi;
        s->sel_caret_off = off;
        egui_invalidate_node(ctx, idx);
    } else if (dv_has_nonempty_sel_c(s, (uint32_t *)0, (uint32_t *)0,
                                     (uint32_t *)0, (uint32_t *)0)) {
        s->dragging_sel = false;
        s->sel_anchor_block = 0u;
        s->sel_anchor_off = 0u;
        s->sel_caret_block = 0u;
        s->sel_caret_off = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

bool egui__docview_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s || !s->dragging_sel || (s->flags & EGUI_DOCVIEW_SELECTABLE) == 0u) return false;
    uint32_t bi = 0u, off = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off,
                                       (bool *)0, (DvLinkInfo *)0);
    if (part == DV_HIT_NONE) return true;
    if (s->sel_caret_block != bi || s->sel_caret_off != off) {
        s->sel_caret_block = bi;
        s->sel_caret_off = off;
        egui_invalidate_node(ctx, idx);
    }
    return true;
}

void egui__docview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    bool was_drag_sel = s->dragging_sel &&
                        dv_has_nonempty_sel_c(s, (uint32_t *)0, (uint32_t *)0,
                                              (uint32_t *)0, (uint32_t *)0);
    s->dragging_sel = false;
    if (was_drag_sel) return;

    uint32_t bi = 0u, off = 0u;
    bool is_link = false;
    DvLinkInfo li;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off, &is_link, &li);
    if (part == DV_HIT_COPY_BTN && s->blocks && bi < s->count &&
        s->blocks[bi].kind == EGUI_DOC_CODE) {
        if (s->on_copy_code) {
            uint32_t clen = dv_slice_len(s->blocks[bi].text, s->blocks[bi].text_len);
            s->on_copy_code(idx, bi, s->blocks[bi].text, clen, ctx->user_data);
        }
    } else if (part == DV_HIT_TOOL_HEADER && s->blocks && bi < s->count &&
               s->blocks[bi].kind == EGUI_DOC_TOOL_CALL) {
        bool next_col = !dv_block_collapsed_raw(s, bi);
        dv_set_block_collapsed_raw(s, bi, next_col);
        dv_sync_scroll(ctx, idx, s, false);
        egui_invalidate_node(ctx, idx);
        if (s->on_toggle_block) {
            s->on_toggle_block(idx, bi, next_col, ctx->user_data);
        }
    } else if (part == DV_HIT_TEXT && is_link && s->blocks && bi < s->count && s->on_link_click) {
        const char *txt = s->blocks[bi].text;
        s->on_link_click(idx, bi, txt + li.url_off, li.url_len,
                         txt + li.lbl_off, li.lbl_len, ctx->user_data);
    }
}

bool egui__docview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return false;
    if (key == EGUI_KEY_SELECT_ALL) {
        if ((s->flags & EGUI_DOCVIEW_SELECTABLE) == 0u || !s->blocks || s->count == 0u) {
            return false;
        }
        uint32_t last = s->count - 1u;
        s->sel_anchor_block = 0u;
        s->sel_anchor_off = 0u;
        s->sel_caret_block = last;
        s->sel_caret_off = dv_slice_len(s->blocks[last].text, s->blocks[last].text_len);
        egui_invalidate_node(ctx, idx);
        return true;
    }
    if (key == EGUI_KEY_ESCAPE) {
        if (!dv_has_nonempty_sel_c(s, (uint32_t *)0, (uint32_t *)0,
                                   (uint32_t *)0, (uint32_t *)0)) {
            return false;
        }
        egui_docview_clear_selection(ctx, idx);
        return true;
    }
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    (void)total_h;
    int32_t view_h = (body.y2 >= body.y1) ? ((int32_t)body.y2 - body.y1 + 1) : 120;
    int32_t step = EGUI_DESKTOP ? 40 : 28;
    int32_t page = (view_h > 32) ? (view_h - 24) : view_h;
    if (key == EGUI_KEY_UP) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y - step);
        return true;
    }
    if (key == EGUI_KEY_DOWN) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y + step);
        return true;
    }
    if (key == EGUI_KEY_PAGE_UP) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y - page);
        return true;
    }
    if (key == EGUI_KEY_PAGE_DOWN) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y + page);
        return true;
    }
    if (key == EGUI_KEY_HOME) {
        egui_docview_set_scroll(ctx, idx, 0);
        return true;
    }
    if (key == EGUI_KEY_END) {
        egui_docview_set_scroll(ctx, idx, max_s);
        return true;
    }
    return false;
}

void egui__docview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip,
                         const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 8u : 6u);
    GuiColor bg = st->has_bg ? st->bg_color : dv_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor bd = st->border_w ? st->border_color : dv_col(0xFFCBD5E1u, 0xCE79u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, bd);
    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, 1u, dv_col(0xFF2563EBu, 0x231Du));
    }

    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s || !s->blocks || s->count == 0u) return;

    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) return;
    GuiRect bclip;
    if (!egui__rect_intersect(body, *clip, &bclip)) return;

    int32_t total_h = dv_compute_total_h_c(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int32_t vis_top = (int32_t)(bclip.y1 - body.y1) + sy;
    int32_t vis_bot = (int32_t)(bclip.y2 - body.y1) + sy;
    if (vis_bot < 0) return;

    uint32_t bi = 0u;
    int64_t cur_y = pad_y;
    dv_find_start_block(s, cw, pad_y, base_fs, vis_top, &bi, &cur_y);

    GuiColor fg_main = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : dv_col(0xFF0F172Au, 0x0841u);
    GuiColor fg_muted = dv_col(0xFF64748Bu, 0x632Cu);
    GuiColor sel_bg = (n->state & ST_FOCUSED)
                          ? dv_col(0x442563EBu, 0xBDFEu)
                          : dv_col(0x2864748Bu, 0xD69Au);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    bool has_sel = ((s->flags & EGUI_DOCVIEW_SELECTABLE) != 0u) &&
                   dv_has_nonempty_sel_c(s, &sb, &so, &eb, &eo);

    int16_t cx2 = (int16_t)(cx1 + cw - 1);
    uint8_t card_rad = EGUI_DESKTOP ? 6u : 4u;

    for (; bi < s->count; bi++) {
        DvBlockMetrics bm;
        dv_block_metrics(ctx, s, bi, cw, base_fs, &bm);
        int64_t btop = cur_y;
        int64_t bbot = cur_y + bm.total_h - 1;
        if (btop > (int64_t)vis_bot) break;

        if (bbot >= (int64_t)vis_top) {
            const GuiDocBlock *b = &s->blocks[bi];
            int64_t sy1_64 = (int64_t)body.y1 + btop - sy;
            int64_t sy2_64 = (int64_t)body.y1 + bbot - sy;
            int64_t cy1_64 = sy1_64;
            int64_t cy2_64 = sy2_64;
            if (cy1_64 < (int64_t)bclip.y1 - 32) cy1_64 = (int64_t)bclip.y1 - 32;
            if (cy2_64 > (int64_t)bclip.y2 + 32) cy2_64 = (int64_t)bclip.y2 + 32;
            GuiRect cr = { cx1, dv_clamp_i16(cy1_64), cx2, dv_clamp_i16(cy2_64) };
            GuiColor text_col = fg_main;

            if (b->kind == EGUI_DOC_PARAGRAPH && (b->flags & EGUI_DOC_ROLE_USER) != 0u) {
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad,
                                dv_col(0xFFEFF6FFu, 0xEF7Fu));
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u,
                                       dv_col(0xFFBFDBFEu, 0xBEDFu));
            }
            if (b->kind == EGUI_DOC_PARAGRAPH && bm.hdr_h > 0 && b->title) {
                uint8_t tfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                uint16_t ttl_len = dv_title_len(b->title, b->title_len);
                int64_t ty64 = sy1_64 + ((b->flags & EGUI_DOC_ROLE_USER) ? (EGUI_DESKTOP ? 8 : 6) : 0);
                if (ty64 + 16 >= bclip.y1 && ty64 <= bclip.y2) {
                    dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + bm.text_x_rel), dv_clamp_i16(ty64),
                                   b->title, ttl_len, tfs, fg_muted, true);
                }
            } else if (b->kind == EGUI_DOC_HEADING) {
                uint8_t lvl = (uint8_t)(b->flags & EGUI_DOC_HEADING_MASK);
                if (lvl <= 1u && sy2_64 - 2 >= bclip.y1 && sy2_64 - 2 <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(sy2_64 - 2), cx2, dv_clamp_i16(sy2_64 - 2) };
                    egui_draw_rect(buf, stride, tile, &bclip, hr, dv_col(0xFFE2E8F0u, 0xE73Cu));
                }
            } else if (b->kind == EGUI_DOC_CODE) {
                GuiColor code_bg = dv_col(0xFF0F172Au, 0x0841u);
                GuiColor code_hdr = dv_col(0xFF1E293Bu, 0x1947u);
                GuiColor code_bd = dv_col(0xFF334155u, 0x320Au);
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad, code_bg);
                int64_t hdr_y2 = sy1_64 + bm.hdr_h - 1;
                if (hdr_y2 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(sy1_64), cx2, dv_clamp_i16(hdr_y2) };
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad, code_hdr);
                    uint8_t hdr_fs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    const char *lang = b->title ? b->title : "code";
                    uint16_t lang_len = b->title ? dv_title_len(b->title, b->title_len) : 4u;
                    dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + 8), dv_clamp_i16(sy1_64 + 4),
                                   lang, lang_len, hdr_fs, dv_col(0xFF94A3B8u, 0x9517u), false);
                    bool hov_copy = (s->hover_copy_block == (int32_t)bi);
                    GuiRect br = {
                        (int16_t)(cx1 + bm.copy_x1_rel),
                        dv_clamp_i16(sy1_64 + bm.copy_y1_rel),
                        (int16_t)(cx1 + bm.copy_x2_rel),
                        dv_clamp_i16(sy1_64 + bm.copy_y2_rel)
                    };
                    egui_draw_rrect(buf, stride, tile, &bclip, br, 3u,
                                    hov_copy ? dv_col(0xFF334155u, 0x320Au)
                                             : dv_col(0xFF475569u, 0x4AABu));
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, br, "Copy", hdr_fs,
                                           dv_col(0xFFF8FAFCu, 0xF7DFu), TEXT_ALIGN_CENTER);
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u, code_bd);
                text_col = dv_col(0xFFE2E8F0u, 0xE73Cu);
                sel_bg = dv_col(0x6638BDF8u, 0x35FFu);
            } else if (b->kind == EGUI_DOC_QUOTE) {
                egui_draw_rect(buf, stride, tile, &bclip, cr, dv_col(0xFFF8FAFCu, 0xF7DFu));
                GuiRect bar = { cx1, cr.y1, (int16_t)(cx1 + 2), cr.y2 };
                egui_draw_rect(buf, stride, tile, &bclip, bar, dv_col(0xFF94A3B8u, 0x9517u));
                text_col = dv_col(0xFF475569u, 0x4AABu);
            } else if (b->kind == EGUI_DOC_LIST_ITEM) {
                if (sy1_64 + 16 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    if (b->title && dv_title_len(b->title, b->title_len) > 0u) {
                        uint16_t ml = dv_title_len(b->title, b->title_len);
                        dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                       (int16_t)(cx1 + 2), dv_clamp_i16(sy1_64),
                                       b->title, ml, base_fs, fg_muted, true);
                    } else {
                        int16_t by = dv_clamp_i16(sy1_64 + 6);
                        GuiRect dot = { (int16_t)(cx1 + 5), by, (int16_t)(cx1 + 9), (int16_t)(by + 4) };
                        egui_draw_rrect(buf, stride, tile, &bclip, dot, 2u, fg_muted);
                    }
                }
            } else if (b->kind == EGUI_DOC_TOOL_CALL) {
                bool hov_tool = (s->hover_tool_block == (int32_t)bi);
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad,
                                dv_col(0xFFF8FAFCu, 0xF7DFu));
                int64_t hdr_y2 = sy1_64 + bm.hdr_h - 1;
                if (hdr_y2 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(sy1_64), cx2, dv_clamp_i16(hdr_y2) };
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad,
                                    hov_tool ? dv_col(0xFFE2E8F0u, 0xE73Cu)
                                             : dv_col(0xFFF1F5F9u, 0xF79Eu));
                    const char *chev = bm.collapsed ? ">" : "v";
                    dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + 8), dv_clamp_i16(sy1_64 + 5),
                                   chev, 1u, base_fs, fg_muted, true);
                    const char *tname = b->title ? b->title : "Tool Call";
                    uint16_t tnl = b->title ? dv_title_len(b->title, b->title_len) : 9u;
                    dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + 22), dv_clamp_i16(sy1_64 + 5),
                                   tname, tnl, base_fs, fg_main, true);
                    const char *badge = (const char *)0;
                    GuiColor badge_c = fg_muted;
                    if (b->flags & EGUI_DOC_STATUS_ERR) {
                        badge = "ERR";
                        badge_c = dv_col(0xFFDC2626u, 0xD924u);
                    } else if (b->flags & EGUI_DOC_STATUS_OK) {
                        badge = "OK";
                        badge_c = dv_col(0xFF16A34Au, 0x1509u);
                    } else if (b->flags & EGUI_DOC_STATUS_RUNNING) {
                        badge = "RUN";
                        badge_c = dv_col(0xFF2563EBu, 0x231Du);
                    }
                    if (badge) {
                        uint8_t bfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                        GuiRect bdg = { (int16_t)(cx2 - 44), dv_clamp_i16(sy1_64 + 4),
                                        (int16_t)(cx2 - 8), dv_clamp_i16(hdr_y2 - 4) };
                        egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, bdg, badge, bfs,
                                               badge_c, TEXT_ALIGN_RIGHT);
                    }
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u,
                                       dv_col(0xFFCBD5E1u, 0xCE79u));
                text_col = dv_col(0xFF334155u, 0x320Au);
            } else if (b->kind == EGUI_DOC_DIVIDER) {
                int64_t midy = sy1_64 + bm.total_h / 2;
                if (midy >= bclip.y1 && midy <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(midy), cx2, dv_clamp_i16(midy) };
                    egui_draw_rect(buf, stride, tile, &bclip, hr, dv_col(0xFFE2E8F0u, 0xE73Cu));
                }
            }

            if (bm.has_text) {
                uint32_t tlen = dv_slice_len(b->text, b->text_len);
                bool blk_sel = has_sel && bi >= sb && bi <= eb;
                uint32_t sa = 0u, se = 0u;
                if (blk_sel) {
                    sa = (bi == sb) ? so : 0u;
                    se = (bi == eb) ? eo : tlen;
                    if (sa >= se) blk_sel = false;
                }
                GuiColor line_sel_bg = (b->kind == EGUI_DOC_CODE)
                                           ? sel_bg
                                           : ((n->state & ST_FOCUSED)
                                                  ? dv_col(0x442563EBu, 0xBDFEu)
                                                  : dv_col(0x2864748Bu, 0xD69Au));
                bool is_dark = dv_is_dark_color(bg);
                bool hov_link_blk = (s->hover_link_block == (int32_t)bi);
                dv_walk_block_text(ctx, s, b, DV_WALK_PAINT, b->text, tlen, bm.text_fs,
                                   bm.text_w, bm.text_bold, text_col, is_dark,
                                   hov_link_blk, s->hover_link_s, blk_sel, sa, se, line_sel_bg,
                                   buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + bm.text_x_rel), sy1_64 + bm.text_y_rel, 0, 0);
            }
        }
        cur_y += bm.total_h + DV_DOC_GAP;
    }

    if (!EGUI_DESKTOP || st->overflow == OVERFLOW_VISIBLE) {
        GuiRect sb_tr, sb_th;
        int32_t sb_ms = 0;
        if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
            GuiRect tclip;
            if (egui__rect_intersect(sb_tr, *clip, &tclip)) {
                GuiColor tr_c = dv_col(0x2664748Bu, 0xDEFBu);
                bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
                GuiColor th_c = hot ? dv_col(0xCC2563EBu, 0x1A7Bu) : dv_col(0x9964748Bu, 0x7BEFu);
                egui_draw_rrect(buf, stride, tile, &tclip, sb_tr, 2u, tr_c);
                GuiRect hclip;
                if (egui__rect_intersect(sb_th, *clip, &hclip)) {
                    egui_draw_rrect(buf, stride, tile, &hclip, sb_th, 2u, th_c);
                }
            }
        }
    }
}

/* ================================================================ Public API */

bool egui_docview_set_blocks(GuiCtx *ctx, GuiIdx idx, const GuiDocBlock *blocks, uint32_t count)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return false;
    if (s->blocks != blocks || count == 0u) {
        for (uint16_t i = 0u; i < EGUI_DOCVIEW_TOGGLE_WORDS; i++) s->toggle_xor[i] = 0u;
    }
    s->blocks = blocks;
    s->count = blocks ? count : 0u;
    s->hover_copy_block = -1;
    s->hover_tool_block = -1;
    s->hover_link_block = -1;
    s->hover_link_s = 0u;
    s->dragging_sel = false;
    s->sel_anchor_block = 0u;
    s->sel_anchor_off = 0u;
    s->sel_caret_block = 0u;
    s->sel_caret_off = 0u;
    s->layout_dirty = true;
    dv_sync_scroll(ctx, idx, s, true);
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_docview_notify_changed(GuiCtx *ctx, GuiIdx idx, bool follow_bottom)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    bool was_sticky = s->sticky_bottom || egui_docview_is_at_bottom(ctx, idx);
    s->layout_dirty = true;
    s->sticky_bottom = was_sticky;
    if (follow_bottom && was_sticky && (s->flags & EGUI_DOCVIEW_FOLLOW_BOTTOM) != 0u) {
        dv_sync_scroll(ctx, idx, s, true);
    } else {
        dv_sync_scroll(ctx, idx, s, false);
    }
    egui_invalidate_node(ctx, idx);
}

void egui_docview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return;
    s->flags = flags;
    if ((flags & EGUI_DOCVIEW_SELECTABLE) == 0u) {
        s->sel_anchor_block = 0u;
        s->sel_anchor_off = 0u;
        s->sel_caret_block = 0u;
        s->sel_caret_off = 0u;
        s->dragging_sel = false;
    }
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_docview_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    return s ? s->flags : 0u;
}

void egui_docview_set_on_copy_code(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_copy_code)(GuiIdx node, uint32_t block_idx,
                                                        const char *code, uint32_t len,
                                                        void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_copy_code = on_copy_code;
}

void egui_docview_set_on_toggle_block(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_toggle_block)(GuiIdx node, uint32_t block_idx,
                                                              bool collapsed, void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_toggle_block = on_toggle_block;
}

void egui_docview_set_on_link_click(GuiCtx *ctx, GuiIdx idx,
                                    void (*on_link_click)(GuiIdx node, uint32_t block_idx,
                                                          const char *url, uint32_t url_len,
                                                          const char *label, uint32_t label_len,
                                                          void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_link_click = on_link_click;
}

void egui_docview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return;
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    (void)body;
    (void)total_h;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > max_s) scroll_y = max_s;
    s->scroll_y = scroll_y;
    s->sticky_bottom = (max_s <= 0 || scroll_y >= max_s - 4);
    egui_invalidate_node(ctx, idx);
}

int32_t egui_docview_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s) return 0;
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    (void)body;
    (void)total_h;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;
    return sy;
}

void egui_docview_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return;
    s->sticky_bottom = true;
    dv_sync_scroll(ctx, idx, s, true);
    egui_invalidate_node(ctx, idx);
}

bool egui_docview_is_at_bottom(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s) return true;
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    (void)body;
    (void)total_h;
    if (max_s <= 0) return true;
    return s->scroll_y >= max_s - 4;
}

bool egui_docview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                           int32_t *out_max_scroll, int32_t *out_total_h)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    if (body.x2 < body.x1 || body.y2 < body.y1) return false;
    if (out_body) *out_body = body;
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = total_h;
    return true;
}

bool egui_docview_block_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx, GuiRect *out_rect)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!s || !dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        return false;
    }
    int64_t doc_y = 0;
    DvBlockMetrics bm;
    if (!dv_block_y_c(ctx, s, cw, pad_y, base_fs, block_idx, &doc_y, &bm)) return false;

    int32_t total_h = dv_compute_total_h_c(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int64_t sy1 = (int64_t)body.y1 + doc_y - sy;
    int64_t sy2 = sy1 + bm.total_h - 1;
    if (sy1 < -32768 || sy2 > 32767) return false;
    if (out_rect) {
        *out_rect = (GuiRect) { cx1, (int16_t)sy1, (int16_t)(cx1 + cw - 1), (int16_t)sy2 };
    }
    return true;
}

bool egui_docview_copy_btn_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                GuiRect *out_rect)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!s || !dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        return false;
    }
    int64_t doc_y = 0;
    DvBlockMetrics bm;
    if (!dv_block_y_c(ctx, s, cw, pad_y, base_fs, block_idx, &doc_y, &bm) || !bm.has_copy) {
        return false;
    }
    int32_t total_h = dv_compute_total_h_c(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int64_t sy1 = (int64_t)body.y1 + doc_y - sy;
    int64_t ry1 = sy1 + bm.copy_y1_rel;
    int64_t ry2 = sy1 + bm.copy_y2_rel;
    if (ry1 < -32768 || ry2 > 32767) return false;
    if (out_rect) {
        *out_rect = (GuiRect) {
            (int16_t)(cx1 + bm.copy_x1_rel),
            (int16_t)ry1,
            (int16_t)(cx1 + bm.copy_x2_rel),
            (int16_t)ry2
        };
    }
    return true;
}

bool egui_docview_is_block_collapsed(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx)
{
    return dv_block_collapsed_raw(find_dv_c(ctx, idx), block_idx);
}

void egui_docview_set_block_collapsed(GuiCtx *ctx, GuiIdx idx, uint32_t block_idx, bool collapsed)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s || !s->blocks || block_idx >= s->count) return;
    if (s->blocks[block_idx].kind != EGUI_DOC_TOOL_CALL) return;
    if (dv_block_collapsed_raw(s, block_idx) == collapsed) return;
    dv_set_block_collapsed_raw(s, block_idx, collapsed);
    dv_sync_scroll(ctx, idx, s, false);
    egui_invalidate_node(ctx, idx);
}

bool egui_docview_get_selection(const GuiCtx *ctx, GuiIdx idx, uint32_t *out_start_block,
                                uint32_t *out_start_off, uint32_t *out_end_block,
                                uint32_t *out_end_off)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    return dv_has_nonempty_sel_c(s, out_start_block, out_start_off, out_end_block, out_end_off);
}

void egui_docview_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start_block, uint32_t start_off,
                                uint32_t end_block, uint32_t end_off)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s || !s->blocks || s->count == 0u) return;
    if (start_block >= s->count) start_block = s->count - 1u;
    if (end_block >= s->count) end_block = s->count - 1u;
    uint32_t sl = dv_slice_len(s->blocks[start_block].text, s->blocks[start_block].text_len);
    uint32_t el = dv_slice_len(s->blocks[end_block].text, s->blocks[end_block].text_len);
    if (start_off > sl) start_off = sl;
    if (end_off > el) end_off = el;
    s->sel_anchor_block = start_block;
    s->sel_anchor_off = start_off;
    s->sel_caret_block = end_block;
    s->sel_caret_off = end_off;
    s->dragging_sel = false;
    egui_invalidate_node(ctx, idx);
}

void egui_docview_clear_selection(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    s->sel_anchor_block = 0u;
    s->sel_anchor_off = 0u;
    s->sel_caret_block = 0u;
    s->sel_caret_off = 0u;
    s->dragging_sel = false;
    egui_invalidate_node(ctx, idx);
}

typedef struct {
    const char *text;
    uint32_t sel_a;
    uint32_t sel_b;
    char *out;
    uint32_t written;
    uint32_t avail;
    bool full;
} DvCopyEmitCtx;

static void dv_copy_emit_run(const DvInlineRun *run, void *user)
{
    DvCopyEmitCtx *c = (DvCopyEmitCtx *)user;
    if (!run || c->full || run->len == 0u) return;
    uint32_t r_end = run->off + run->len;
    if (r_end <= c->sel_a || run->off >= c->sel_b) return;
    uint32_t a = (c->sel_a > run->off) ? c->sel_a : run->off;
    uint32_t z = (c->sel_b < r_end) ? c->sel_b : r_end;
    uint32_t pos = a;
    while (pos < z && c->written < c->avail) {
        uint8_t clen = dv_utf8_char_len((uint8_t)c->text[pos]);
        if (pos + clen > z) clen = (uint8_t)(z - pos);
        if (c->written + clen > c->avail) {
            c->full = true;
            break;
        }
        for (uint8_t k = 0u; k < clen; k++) c->out[c->written++] = c->text[pos + k];
        pos += clen;
    }
    if (pos < z) c->full = true;
}

uint32_t egui_docview_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out, uint32_t cap)
{
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (cap <= 1u) return 0u;

    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    if (!dv_has_nonempty_sel_c(s, &sb, &so, &eb, &eo)) return 0u;

    uint32_t written = 0u;
    uint32_t avail = cap - 1u;
    bool first_emitted = false;

    for (uint32_t bi = sb; bi <= eb && written < avail; bi++) {
        const GuiDocBlock *b = &s->blocks[bi];
        if (b->kind == EGUI_DOC_DIVIDER) continue;
        if (b->kind == EGUI_DOC_TOOL_CALL && dv_block_collapsed_raw(s, bi)) continue;
        uint32_t tlen = dv_slice_len(b->text, b->text_len);
        uint32_t a = (bi == sb) ? so : 0u;
        uint32_t z = (bi == eb) ? eo : tlen;
        if (a > tlen) a = tlen;
        if (z > tlen) z = tlen;
        if (z <= a && b->kind == EGUI_DOC_TOOL_CALL && tlen == 0u) continue;

        if (first_emitted) {
            if (written < avail) out[written++] = '\n';
            else break;
        }
        first_emitted = true;

        if (dv_use_inline_md(s, b) && dv_has_md_special(b->text, tlen)) {
            DvCopyEmitCtx cc;
            cc.text = b->text;
            cc.sel_a = a;
            cc.sel_b = z;
            cc.out = out;
            cc.written = written;
            cc.avail = avail;
            cc.full = false;
            dv_md_scan_range(b->text, 0u, tlen, 0u, (const DvLinkInfo *)0, 0u,
                             dv_copy_emit_run, &cc);
            written = cc.written;
            if (cc.full) break;
        } else {
            uint32_t pos = a;
            while (pos < z && written < avail) {
                uint8_t clen = dv_utf8_char_len((uint8_t)b->text[pos]);
                if (pos + clen > z) clen = (uint8_t)(z - pos);
                if (written + clen > avail) break;
                for (uint8_t k = 0u; k < clen; k++) out[written++] = b->text[pos + k];
                pos += clen;
            }
            if (pos < z) break;
        }
    }

    out[written] = '\0';
    return written;
}

/* ================================================================ Markdown */

static uint32_t md_line_end(const char *src, uint32_t len, uint32_t pos, uint32_t *out_next)
{
    uint32_t p = pos;
    while (p < len && src[p] != '\n' && src[p] != '\r') p++;
    uint32_t next = p;
    if (next < len && src[next] == '\r') next++;
    if (next < len && src[next] == '\n') next++;
    *out_next = next;
    return p;
}

static uint32_t md_skip_hs(const char *src, uint32_t pos, uint32_t end)
{
    while (pos < end && (src[pos] == ' ' || src[pos] == '\t')) pos++;
    return pos;
}

static uint32_t md_trim_right(const char *src, uint32_t start, uint32_t end)
{
    while (end > start && (src[end - 1u] == ' ' || src[end - 1u] == '\t')) end--;
    return end;
}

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
    if (out_ch) *out_ch = fc;
    if (out_count) *out_count = cnt;
    uint32_t ls = md_skip_hs(src, p + cnt, e);
    uint32_t le = md_trim_right(src, ls, e);
    if (out_lang_s) *out_lang_s = ls;
    if (out_lang_e) *out_lang_e = le;
    return true;
}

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

static bool md_line_starts_block(const char *src, uint32_t s, uint32_t e)
{
    return md_parse_fence(src, s, e, (char *)0, (uint32_t *)0, (uint32_t *)0, (uint32_t *)0) ||
           md_is_divider(src, s, e) ||
           md_is_heading(src, s, e, (uint16_t *)0, (uint32_t *)0, (uint32_t *)0) ||
           md_is_quote(src, s, e, (uint32_t *)0, (uint32_t *)0) ||
           md_is_list_item(src, s, e, (uint32_t *)0, (uint32_t *)0, (uint32_t *)0, (uint32_t *)0);
}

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
            blk.kind = EGUI_DOC_CODE;
            if (lang_e > lang_s) {
                uint32_t ll = lang_e - lang_s;
                blk.title = src + lang_s;
                blk.title_len = (ll > 65535u) ? 65535u : (uint16_t)ll;
            }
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

        /* Merge consecutive plain lines into one paragraph block. */
        uint32_t para_s = ls;
        uint32_t para_e = md_trim_right(src, para_s, le);
        pos = next;
        while (pos < len) {
            uint32_t nnext = 0u;
            uint32_t nle = md_line_end(src, len, pos, &nnext);
            uint32_t nls = md_skip_hs(src, pos, nle);
            if (nls >= nle || md_line_starts_block(src, pos, nle)) break;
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
