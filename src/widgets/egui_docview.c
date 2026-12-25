/*
 * egui_docview.c - virtualized variable-height streaming AI document widget
 *                  (TAG_DOCVIEW): layout cache, scrolling, hit-test & API.
 */
#include "widgets/egui_docview_internal.h"

#if EGUI_USE_DOCVIEW

EGUI_STATIC_ASSERT(EGUI_DOCVIEW_CHECKPOINTS <= (EGUI_DESKTOP ? 64u : 16u),
                   "docview checkpoints budget exceeded");
EGUI_STATIC_ASSERT(sizeof(((GuiDocViewSlot *)0)->cp_y) <= (EGUI_DESKTOP ? 256u : 64u),
                   "docview cp_y array budget exceeded");
EGUI_STATIC_ASSERT(sizeof(GuiDocBlock) <= 64u, "GuiDocBlock exceeds 64B budget");

/* Measure one codepoint inside a length-bounded (possibly non-NUL-terminated)
 * string slice without reading past text_len. */
int16_t egui__dv_cp_width_bounded(const GuiCtx *ctx, const char *text, uint32_t text_len,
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

/** Measure total horizontal pixel advance of bounded UTF-8 slice `text[start..end)`. */
int32_t egui__dv_slice_width(const GuiCtx *ctx, const char *text, uint32_t start,
                              uint32_t end, uint8_t fs)
{
    if (!text || end <= start) return 0;
    int32_t w = 0;
    uint32_t off = start;
    while (off < end) {
        uint16_t clen = 0u;
        w += egui__dv_cp_width_bounded(ctx, text, end, off, &clen, fs);
        if (clen == 0u) break;
        off += clen;
    }
    return w;
}

/* Paint a bounded string slice (not necessarily NUL-terminated) in safe chunks. */
void egui__dv_paint_slice(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip,
                           int16_t pen_x, int16_t pen_y,
                           const char *text, uint32_t len, uint8_t fs,
                           GuiColor color, bool bold)
{
    if (!text || len == 0u || !tile || !clip) return;
    bool has_fb = false;
#if EGUI_DESKTOP
    has_fb = (ctx && ctx->font_backend != 0);
#endif
    uint8_t pfs = (bold && has_fb) ? (uint8_t)(fs | EGUI_FONT_BOLD) : fs;
    char tmp[128];
    uint32_t off = 0u;
    int32_t cur_x = pen_x;
    while (off < len) {
        uint32_t chunk = 0u;
        int32_t chunk_w = 0;
        while (off + chunk < len) {
            uint16_t clen = 0u;
            int16_t cw = egui__dv_cp_width_bounded(ctx, text, len, off + chunk, &clen, pfs);
            if (clen == 0u) break;
            if (chunk + clen >= (uint32_t)sizeof(tmp)) {
                if (chunk == 0u) {
                    /* Single oversized sequence: copy up to buffer cap. */
                    uint32_t rem = len - off;
                    clen = (uint16_t)(rem < (uint32_t)(sizeof(tmp) - 1u)
                                          ? rem
                                          : (uint32_t)(sizeof(tmp) - 1u));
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
            egui__paint_str_at(ctx, buf, stride, tile, clip, px, pen_y, tmp, pfs, color);
            if (bold && !has_fb) {
                egui__paint_str_at(ctx, buf, stride, tile, clip, (int16_t)(px + 1), pen_y,
                                   tmp, fs, color);
            }
        }
        cur_x += chunk_w;
        off += chunk;
    }
}

/** Initialize/reset a `GuiDocViewSlot` to default flags, empty blocks, and cleared search/sel. */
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
    s->hover_action_block = -1;
    s->hover_action_idx = -1;
    s->hover_link_s = 0u;
    s->dragging_sel = false;
    s->sel_anchor_block = 0u;
    s->sel_anchor_off = 0u;
    s->sel_caret_block = 0u;
    s->sel_caret_off = 0u;
#if EGUI_DESKTOP
    s->target_scroll_y = 0;
#endif
    s->search_query[0] = '\0';
    s->search_len = 0u;
    s->search_total = 0u;
    s->search_current = -1;
    s->search_match_block = -1;
    s->search_match_off = 0u;
    s->on_copy_code = (void (*)(GuiIdx, uint32_t, const char *, uint32_t, void *))0;
    s->on_toggle_block = (void (*)(GuiIdx, uint32_t, bool, void *))0;
    s->on_link_click = (void (*)(GuiIdx, uint32_t, const char *, uint32_t, const char *,
                                 uint32_t, void *))0;
    s->on_block_action = (void (*)(GuiIdx, uint32_t, uint32_t, uint32_t, void *))0;
}

EGUI_DECLARE_SLOT(dv, GuiDocViewSlot, docviews, TAG_DOCVIEW, EGUI_MAX_DOCVIEWS, dv_reset)

/** Find mutable `GuiDocViewSlot` bound to `idx`, or NULL. */
GuiDocViewSlot *egui__dv_find_slot(GuiCtx *ctx, GuiIdx idx)
{
    return find_dv(ctx, idx);
}

/** Find read-only `GuiDocViewSlot` bound to `idx`, or NULL. */
const GuiDocViewSlot *egui__dv_find_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    return find_dv_c(ctx, idx);
}

/** Find or allocate a `GuiDocViewSlot` for `TAG_DOCVIEW` node `idx`. */
GuiDocViewSlot *egui__dv_ensure_slot(GuiCtx *ctx, GuiIdx idx)
{
    return ensure_dv(ctx, idx);
}

/**
 * Query effective collapsed state of tool-call block `bi`, XORing caller-owned
 * `EGUI_DOC_COLLAPSED` bit with widget-local `toggle_xor[]` user toggle overrides.
 */
bool egui__dv_block_collapsed_raw(const GuiDocViewSlot *s, uint32_t bi)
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

/**
 * Store user collapse override in `toggle_xor[]` relative to `blocks[bi].flags` baseline
 * so caller-owned `const GuiDocBlock[]` arrays remain immutable.
 */
void egui__dv_set_block_collapsed_raw(GuiDocViewSlot *s, uint32_t bi, bool collapsed)
{
    if (!s || !s->blocks || bi >= s->count) return;
    if (s->blocks[bi].kind != EGUI_DOC_TOOL_CALL) return;
    if (bi >= (uint32_t)(EGUI_DOCVIEW_TOGGLE_WORDS * 32u)) return;
    bool base = (s->blocks[bi].flags & EGUI_DOC_COLLAPSED) != 0u;
    uint32_t mask = 1u << (bi & 31u);
    if (collapsed != base) s->toggle_xor[bi >> 5] |= mask;
    else s->toggle_xor[bi >> 5] &= ~mask;
}

#define dv_block_collapsed_raw     egui__dv_block_collapsed_raw
#define dv_set_block_collapsed_raw egui__dv_set_block_collapsed_raw

/**
 * Compute docview inner viewport box, usable text column (`cx1`, `cw`), vertical padding,
 * base font size, and resolved `CssComputed`; returns false if hidden or zero-sized.
 */
bool egui__dv_geometry(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                       int16_t *out_cx1, int16_t *out_cw, int16_t *out_pad_y,
                       uint8_t *out_base_fs, CssComputed *out_st)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DOCVIEW) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden_in_overlay(ctx, idx)) return false;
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
/** Fold ASCII uppercase `'A'..'Z'` to lowercase for docview case-insensitive search. */
static char dv_ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

/** Case-insensitive ASCII prefix match at `hay[pos..pos + nlen)` within bounded `hay_len`. */
bool egui__dv_ci_match_at(const char *hay, uint32_t hay_len, uint32_t pos,
                          const char *needle, uint16_t nlen)
{
    if (!hay || !needle || nlen == 0u || pos + nlen > hay_len) return false;
    for (uint16_t i = 0u; i < nlen; i++) {
        if (dv_ascii_lower(hay[pos + i]) != dv_ascii_lower(needle[i])) return false;
    }
    return true;
}

void egui__dv_paint_search_range(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                                 const char *text, uint32_t text_len,
                                 uint32_t range_start, uint32_t range_end,
                                 uint8_t fs, int16_t x0, int16_t ly, int16_t ly2,
                                 GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip)
{
    if (!ctx || !s || !text || !buf || !tile || !clip ||
        s->search_len == 0u || range_start >= range_end) {
        return;
    }
    GuiColor norm_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x66FACC15u : 0xFFE0u);
    GuiColor act_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xCCEA580Cu : 0xFCA0u);
    uint16_t qlen = s->search_len;
    uint32_t p = (range_start > (uint32_t)(qlen - 1u))
                     ? (range_start - (uint32_t)(qlen - 1u))
                     : 0u;
    while (p + qlen <= text_len && p < range_end) {
        if (egui__dv_ci_match_at(text, text_len, p, s->search_query, qlen)) {
            uint32_t ms = p;
            uint32_t me = p + qlen;
            if (me > range_start) {
                uint32_t oa = (ms > range_start) ? ms : range_start;
                uint32_t ob = (me < range_end) ? me : range_end;
                if (oa < ob) {
                    int32_t x1_off = egui__dv_slice_width(ctx, text, range_start, oa, fs);
                    int32_t x2_off = x1_off + egui__dv_slice_width(ctx, text, oa, ob, fs);
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x2_off - 1), ly2 };
                    GuiRect sc;
                    if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *clip, &sc)) {
                        bool is_act = (s->search_match_block == (int32_t)bi &&
                                       s->search_match_off == ms);
                        egui_draw_rect(buf, stride, tile, &sc, sr, is_act ? act_bg : norm_bg);
                    }
                }
            }
            p = me;
        } else {
            p++;
        }
    }
}

DvWalkRes egui__dv_text_walk_ex(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                                DvWalkMode mode, const char *text, uint32_t text_len,
                                uint8_t fs, int16_t max_w, bool bold,
                                GuiColor fg, bool has_sel,
                                uint32_t sel_a, uint32_t sel_b, GuiColor sel_bg,
                                GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip,
                                int16_t x0, int64_t y0_64,
                                int16_t hit_x, int64_t hit_y64)
{
    DvWalkRes res;
    uint8_t mfs = fs;
#if EGUI_DESKTOP
    if (bold && ctx && ctx->font_backend) mfs = (uint8_t)(fs | EGUI_FONT_BOLD);
#endif
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    res.total_h = lh;
    res.max_line_w = 0;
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
            int16_t cw = egui__dv_cp_width_bounded(ctx, text, text_len, line_end, &clen, mfs);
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
        int16_t lw_clamped = (line_w > max_w) ? max_w : (int16_t)line_w;
        if (lw_clamped > res.max_line_w) res.max_line_w = lw_clamped;

        int64_t ly64 = y0_64 + (int64_t)line_idx * lh;
        if (mode == DV_WALK_PAINT &&
            ly64 + lh - 1 >= (int64_t)clip->y1 && ly64 <= (int64_t)clip->y2) {
            int16_t ly = dv_clamp_i16(ly64);
            int16_t ly2 = dv_clamp_i16(ly64 + lh - 1);
            if (s && s->search_len > 0u && line_end > line_start) {
                egui__dv_paint_search_range(ctx, s, bi, text, text_len, line_start, line_end,
                                            mfs, x0, ly, ly2, buf, stride, tile, clip);
            }
            if (has_sel) {
                bool covers_nl = (next_off <= text_len && sel_a < next_off && sel_b >= next_off);
                uint32_t sa = (sel_a > line_start) ? sel_a : line_start;
                uint32_t sb = (sel_b < line_end) ? sel_b : line_end;
                if (sa < sb) {
                    int32_t x1_off = egui__dv_slice_width(ctx, text, line_start, sa, mfs);
                    int32_t x2_off = x1_off + egui__dv_slice_width(ctx, text, sa, sb, mfs);
                    if (covers_nl) x2_off += 4;
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x2_off - 1), ly2 };
                    GuiRect sc;
                    if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                } else if (covers_nl) {
                    int32_t x1_off = egui__dv_slice_width(ctx, text, line_start, line_end, mfs);
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x1_off + 3), ly2 };
                    GuiRect sc;
                    if (egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                }
            }
            if (line_end > line_start) {
                egui__dv_paint_slice(ctx, buf, stride, tile, clip, x0, ly,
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
                    int16_t cw = egui__dv_cp_width_bounded(ctx, text, line_end, cur, &clen, mfs);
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

DvWalkRes egui__dv_text_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t text_len,
                             uint8_t fs, int16_t max_w, bool bold,
                             GuiColor fg, bool has_sel,
                             uint32_t sel_a, uint32_t sel_b, GuiColor sel_bg,
                             GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t x0, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64)
{
    return egui__dv_text_walk_ex(ctx, (const GuiDocViewSlot *)0, 0u, mode, text, text_len,
                                 fs, max_w, bold, fg, has_sel, sel_a, sel_b, sel_bg,
                                 buf, stride, tile, clip, x0, y0_64, hit_x, hit_y64);
}

#define dv_geometry egui__dv_geometry

/**
 * Measure a single document block `bi` within column width `cw`, populating outer box bounds,
 * text metrics, code/diff Copy button rect, tool-call header rect, action buttons, and image box.
 */
void egui__dv_block_metrics(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                            int16_t cw, uint8_t base_fs, DvBlockMetrics *out)
{
    memset(out, 0, sizeof(*out));
    if (!s || !s->blocks || bi >= s->count) return;
    const GuiDocBlock *b = &s->blocks[bi];
    uint32_t tlen = dv_slice_len(b->text, b->text_len);
    uint16_t ttl_len = dv_title_len(b->title, b->title_len);
    uint8_t fs = (uint8_t)(base_fs & EGUI_FONT_SIZE_MASK);
    if (fs == 0u) fs = 14u;

    int16_t eff_cw = cw;
    if ((b->flags & EGUI_DOC_ROLE_ASSISTANT) != 0u && cw >= 480) {
        eff_cw = (int16_t)(((int32_t)cw * 86) / 100);
    }
    out->box_x1_rel = 0;
    out->box_x2_rel = (eff_cw > 0) ? (int16_t)(eff_cw - 1) : 0;

    switch (b->kind) {
    case EGUI_DOC_HEADING: {
        uint8_t lvl = (uint8_t)(b->flags & EGUI_DOC_HEADING_MASK);
        uint8_t boost = EGUI_DESKTOP ? ((lvl <= 1u) ? 6u : (lvl == 2u ? 3u : 1u))
                                     : ((lvl <= 1u) ? 4u : (lvl == 2u ? 2u : 0u));
        uint8_t h_fs = (uint8_t)((fs + boost > EGUI_FONT_SIZE_MASK)
                                     ? EGUI_FONT_SIZE_MASK
                                     : (fs + boost));
#if EGUI_DESKTOP
        if (ctx && ctx->font_backend) h_fs = (uint8_t)(h_fs | EGUI_FONT_BOLD);
#endif
        DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, h_fs,
                                          eff_cw, true, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                          (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                          0, 0, 0, 0);
        out->text_x_rel = 0;
        out->text_y_rel = 2;
        out->text_w = eff_cw;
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
        if (copy_w > eff_cw / 2) copy_w = (int16_t)(eff_cw / 2);
        uint8_t code_fs = (uint8_t)(fs | EGUI_FONT_MONO);
        int16_t tw = (int16_t)(eff_cw - pad * 2);
        if (tw < 8) tw = 8;
        DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, code_fs,
                                                tw, false, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                                (GuiColor *)0, 0, (const GuiRect *)0,
                                                (const GuiRect *)0, 0, 0, 0, 0);
        out->hdr_h = hdr_h;
        out->has_copy = true;
        out->copy_x2_rel = (int16_t)(eff_cw - 7);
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
    case EGUI_DOC_DIFF: {
        int16_t pad_v = EGUI_DESKTOP ? 4 : 3;
        uint8_t hdr_fs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
        int16_t hdr_lh = egui_font_line_height(ctx, hdr_fs);
        if (hdr_lh <= 0) hdr_lh = 12;
        int32_t hdr_h = (int32_t)hdr_lh + 8;
        int16_t copy_w = EGUI_DESKTOP ? 52 : 44;
        if (copy_w > eff_cw / 2) copy_w = (int16_t)(eff_cw / 2);
        uint8_t code_fs = (uint8_t)(fs | EGUI_FONT_MONO);
        int16_t gutter_w = egui__dv_diff_gutter_w(ctx, eff_cw, hdr_fs);
        int16_t pad_x = EGUI_DESKTOP ? 8 : 5;
        int32_t tw_i = (int32_t)eff_cw - 1 - (int32_t)gutter_w - (int32_t)pad_x * 2;
        if (tw_i < 8) tw_i = 8;
        DvWalkRes wr = egui__dv_diff_walk(ctx, DV_WALK_MEASURE, b->text, tlen, code_fs, hdr_fs,
                                          eff_cw, false, 0u, 0u, (GuiColor *)0, 0,
                                          (const GuiRect *)0, (const GuiRect *)0, 0, 0, 0, 0);
        out->hdr_h = hdr_h;
        out->has_copy = true;
        out->copy_x2_rel = (int16_t)(eff_cw - 7);
        out->copy_x1_rel = (int16_t)(out->copy_x2_rel - copy_w + 1);
        out->copy_y1_rel = 3;
        out->copy_y2_rel = hdr_h - 4;
        if (out->copy_y2_rel < out->copy_y1_rel + 8) out->copy_y2_rel = out->copy_y1_rel + 8;
        out->text_x_rel = dv_clamp_i16((int32_t)gutter_w + pad_x);
        out->text_y_rel = hdr_h + 1 + pad_v;
        out->text_w = dv_clamp_i16(tw_i);
        out->text_h = wr.total_h;
        out->text_fs = code_fs;
        out->has_text = true;
        out->total_h = hdr_h + 1 + (int32_t)pad_v * 2 + wr.total_h;
        break;
    }
    case EGUI_DOC_TABLE: {
        int16_t tw = (eff_cw > 2) ? dv_clamp_i16((int32_t)eff_cw - 2) : 4;
        DvWalkRes wr = egui__dv_table_walk(ctx, DV_WALK_MEASURE, b->text, tlen, fs, eff_cw, 0u,
                                           false, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                           (const GuiRect *)0, (const GuiRect *)0, 0, 0, 0, 0);
        out->text_x_rel = 1;
        out->text_y_rel = 1;
        out->text_w = tw;
        out->text_h = wr.total_h;
        out->text_fs = fs;
        out->has_text = true;
        out->total_h = wr.total_h + 2;
        break;
    }
    case EGUI_DOC_QUOTE: {
        int16_t indent = EGUI_DESKTOP ? 12 : 8;
        int16_t pad_v = 4;
        int16_t tw = (int16_t)(eff_cw - indent - 6);
        if (tw < 8) tw = 8;
        DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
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
        int16_t tw = (int16_t)(eff_cw - indent);
        if (tw < 8) tw = 8;
        DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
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
            int16_t tw = (int16_t)(eff_cw - pad * 2);
            if (tw < 8) tw = 8;
            DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen,
                                                     body_fs, tw, false, 0u, false, false, 0u,
                                                     false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                                     (const GuiRect *)0, (const GuiRect *)0,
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
        out->box_x1_rel = 0;
        out->box_x2_rel = (cw > 0) ? (int16_t)(cw - 1) : 0;
        out->has_text = false;
        out->total_h = 12;
        break;
    }
    case EGUI_DOC_IMAGE: {
        int16_t pad = EGUI_DESKTOP ? 8 : 6;
        int16_t iw = (int16_t)(eff_cw - pad * 2);
        if (iw < 16) iw = 16;
        int16_t disp_w = 0, disp_h = 0;
        if (b->image && b->image->pixels && b->image->w > 0 && b->image->h > 0) {
            if ((int32_t)b->image->w <= (int32_t)iw) {
                disp_w = (int16_t)b->image->w;
                disp_h = dv_clamp_i16(b->image->h);
            } else {
                disp_w = iw;
                disp_h = dv_clamp_i16(((int32_t)b->image->h * (int32_t)iw) / (int32_t)b->image->w);
                if (disp_h < 1) disp_h = 1;
            }
        }
        out->img_x_rel = pad;
        out->img_y_rel = pad;
        out->img_w = disp_w;
        out->img_h = disp_h;
        int32_t y_cur = (int32_t)pad + (int32_t)disp_h;
        if (tlen > 0u) {
            uint8_t cfs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
            DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, cfs,
                                                     iw, false, 0u, false, false, 0u,
                                                     false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                                     (const GuiRect *)0, (const GuiRect *)0,
                                                     0, 0, 0, 0);
            if (disp_h > 0) y_cur += 6;
            out->text_x_rel = pad;
            out->text_y_rel = y_cur;
            out->text_w = iw;
            out->text_h = wr.total_h;
            out->text_fs = cfs;
            out->has_text = true;
            y_cur += wr.total_h;
        } else if (ttl_len > 0u) {
            uint8_t cfs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
            int16_t clh = egui_font_line_height(ctx, cfs);
            if (clh <= 0) clh = 12;
            if (disp_h > 0) y_cur += 4;
            y_cur += clh;
        }
        out->total_h = y_cur + pad;
        break;
    }
    case EGUI_DOC_PARAGRAPH:
    default: {
        bool is_user = (b->flags & EGUI_DOC_ROLE_USER) != 0u;
        bool is_asst = (b->flags & EGUI_DOC_ROLE_ASSISTANT) != 0u;
        int32_t title_h = 0;
        if (ttl_len > 0u) {
            uint8_t tfs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
            int16_t tlh = egui_font_line_height(ctx, tfs);
            if (tlh <= 0) tlh = 12;
            title_h = (int32_t)tlh + (is_user ? 4 : 3);
        }
        if (is_user) {
            int16_t pad_x = EGUI_DESKTOP ? 14 : 8;
            int16_t pad_y = EGUI_DESKTOP ? 9 : 6;
            int16_t max_bw = cw;
            if (cw >= 220) max_bw = (int16_t)(((int32_t)cw * 72) / 100);
            int16_t max_tw = (int16_t)(max_bw - pad_x * 2);
            if (max_tw < 8) max_tw = 8;
            DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
                                              max_tw, false, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                              (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                              0, 0, 0, 0);
            int16_t inner_tw = (int16_t)(wr.max_line_w + 2);
            if (inner_tw < 24) inner_tw = 24;
            if (inner_tw > max_tw) inner_tw = max_tw;
            int16_t bw = (int16_t)(inner_tw + pad_x * 2);
            if (bw > max_bw) bw = max_bw;
            if (bw > cw) bw = cw;
            out->box_x1_rel = (int16_t)(cw - bw);
            out->box_x2_rel = (cw > 0) ? (int16_t)(cw - 1) : 0;
            out->hdr_h = title_h;
            out->text_x_rel = (int16_t)(out->box_x1_rel + pad_x);
            out->text_y_rel = title_h + pad_y;
            out->text_w = inner_tw;
            out->text_h = wr.total_h;
            out->text_fs = fs;
            out->has_text = true;
            out->total_h = title_h + pad_y * 2 + wr.total_h;
        } else if (is_asst && tlen == 0u && ttl_len > 0u) {
            out->hdr_h = title_h;
            out->has_text = false;
            out->total_h = title_h;
        } else {
            int16_t tw = eff_cw;
            if (tw < 8) tw = 8;
            DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
                                              tw, false, 0u, false, false, 0u, false, 0u, 0u, 0u,
                                              (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
                                              0, 0, 0, 0);
            out->hdr_h = title_h;
            out->text_x_rel = 0;
            out->text_y_rel = title_h;
            out->text_w = tw;
            out->text_h = wr.total_h;
            out->text_fs = fs;
            out->has_text = true;
            out->total_h = title_h + wr.total_h;
        }
        break;
    }
    }

    if (b->actions && b->action_count > 0u && !(b->kind == EGUI_DOC_TOOL_CALL && out->collapsed)) {
        uint8_t n_act = (b->action_count > (uint8_t)EGUI_DOC_MAX_ACTIONS)
                            ? (uint8_t)EGUI_DOC_MAX_ACTIONS
                            : b->action_count;
        uint8_t afs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
        int16_t alh = egui_font_line_height(ctx, afs);
        if (alh <= 0) alh = 12;
        int32_t btn_h = (int32_t)alh + (EGUI_DESKTOP ? 8 : 6);
        int16_t pad = EGUI_DESKTOP ? 8 : 6;
        int16_t gap = 6;
        bool is_card = (b->kind == EGUI_DOC_CODE || b->kind == EGUI_DOC_DIFF ||
                        b->kind == EGUI_DOC_TOOL_CALL || b->kind == EGUI_DOC_IMAGE);
        int32_t y_top = is_card ? out->total_h : (out->total_h + 4);
        int16_t min_x = is_card ? pad : 0;
        int16_t rx2 = (int16_t)(eff_cw - min_x);
        uint8_t kept = 0u;
        for (int16_t ai = (int16_t)n_act - 1; ai >= 0; ai--) {
            if (rx2 < min_x) {
                out->action_x1_rel[ai] = 0;
                out->action_x2_rel[ai] = -1;
                continue;
            }
            const GuiDocAction *act = &b->actions[ai];
            const char *lbl = act->label ? act->label : "";
            uint32_t llen = (uint32_t)strlen(lbl);
            int32_t tw = egui__dv_slice_width(ctx, lbl, 0u, llen, afs);
            int32_t bw = tw + (EGUI_DESKTOP ? 18 : 14);
            if (bw < 44) bw = 44;
            if (bw > eff_cw - pad * 2) bw = (eff_cw > pad * 2) ? (eff_cw - pad * 2) : eff_cw;
            int16_t bx2 = rx2;
            int16_t bx1 = dv_clamp_i16((int32_t)bx2 - bw + 1);
            if (bx1 < min_x) bx1 = min_x;
            out->action_x1_rel[ai] = bx1;
            out->action_x2_rel[ai] = bx2;
            kept++;
            rx2 = dv_clamp_i16((int32_t)bx1 - gap - 1);
        }
        (void)kept;
        out->action_count = n_act;
        out->action_y1_rel = y_top;
        out->action_y2_rel = y_top + btn_h - 1;
        out->total_h = y_top + btn_h + (is_card ? pad : 2);
    }
}

#define dv_block_metrics egui__dv_block_metrics

/** Return true when cached checkpoint heights match current width `cw` and `base_fs`. */
static bool dv_cache_valid(const GuiDocViewSlot *s, int16_t cw, uint8_t base_fs)
{
    return s && !s->layout_dirty && s->cached_w == cw && s->cached_font_size == base_fs;
}

/**
 * Rebuild total document height and evenly spaced Y checkpoints (`cp_y[]`) for O(N/C)
 * virtualized visible-block lookup during scrolling, painting, and hit-testing.
 */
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

/** Return total pixel height of all blocks (using cached value when valid). */
int32_t egui__dv_compute_total_h(const GuiCtx *ctx, const GuiDocViewSlot *s,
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

#define dv_compute_total_h_c egui__dv_compute_total_h

/**
 * Binary-search cached checkpoints `s->cp_y[]` to jump directly near vertical document
 * position `target_y` in O(log CHECKPOINTS) time before linearly scanning remaining blocks.
 */
void egui__dv_find_start_block(const GuiDocViewSlot *s, int16_t cw, int16_t pad_y,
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

/** Compute document-space Y coordinate and `DvBlockMetrics` for block `target_bi`. */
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

#define dv_find_start_block egui__dv_find_start_block

/** Compute maximum scroll offset `max(0, total_h - view_h)` and optionally output body/total_h. */
int32_t egui__dv_max_scroll(const GuiCtx *ctx, GuiIdx idx, const GuiDocViewSlot *s,
                            GuiRect *out_body, int32_t *out_total_h)
{
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        if (out_body) *out_body = (GuiRect){ 0, 0, -1, -1 };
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

#define dv_max_scroll_c egui__dv_max_scroll

/**
 * Rebuild checkpoint cache after block/layout updates and clamp or auto-scroll `scroll_y`
 * to the bottom when `pin_if_sticky` and sticky-bottom tracking are active.
 */
void egui__dv_sync_scroll(GuiCtx *ctx, GuiIdx idx, GuiDocViewSlot *s, bool pin_if_sticky)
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
#if EGUI_DESKTOP
        s->target_scroll_y = max_s;
        egui_anim_stop(ctx, idx, 0xD001u);
#endif
    } else {
        int32_t orig_y = s->scroll_y;
        if (s->scroll_y < 0) s->scroll_y = 0;
        if (s->scroll_y > max_s) s->scroll_y = max_s;
        s->sticky_bottom = (max_s <= 0 || s->scroll_y >= max_s - 4);
#if EGUI_DESKTOP
        if (s->scroll_y != orig_y) {
            s->target_scroll_y = s->scroll_y;
            egui_anim_stop(ctx, idx, 0xD001u);
        }
#else
        (void)orig_y;
#endif
    }
}

#define dv_sync_scroll egui__dv_sync_scroll

/* ================================================================ Internal */

void egui__docview_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        dv_reset(&ctx->docviews[i]);
    }
}

/** Release the docview slot owned by destroyed node `idx`. */
void egui__docview_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_DOCVIEWS; i++) {
        if (ctx->docviews[i].node == idx) {
            dv_reset(&ctx->docviews[i]);
        }
    }
}

/** Re-synchronize height cache and sticky-bottom scroll position after layout changes. */
void egui__docview_on_layout(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    dv_sync_scroll(ctx, idx, s, true);
}

/** Query docview body rect, max scroll, total height, and current `scroll_y` for scrollbars. */
bool egui__docview_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                  int32_t *out_max_scroll, int64_t *out_total_h,
                                  int32_t *out_scroll_y)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    GuiRect body = { 0, 0, -1, -1 };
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

/**
 * Virtualized painter for `TAG_DOCVIEW`: renders frame, skips off-screen blocks above the
 * viewport via checkpoint binary search, paints visible blocks + scrollbar, and stops below
 * `body.y2`.
 */
void egui__docview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip,
                         const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 8u : 6u);
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COL(0xFFu, 0xFFu, 0xFFu);
    GuiColor bd = st->border_w ? st->border_color : EGUI_COL(0xCBu, 0xD5u, 0xE1u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, bd);
    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, 1u, EGUI_COL(0x25u, 0x63u, 0xEBu));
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
                           : EGUI_COL(0x0Fu, 0x17u, 0x2Au);
    GuiColor fg_muted = EGUI_COL(0x64u, 0x74u, 0x8Bu);
    GuiColor sel_bg = (n->state & ST_FOCUSED)
                          ? EGUI_COL(0x25u, 0x63u, 0xEBu, 0x44u)
                          : EGUI_COL(0x64u, 0x74u, 0x8Bu, 0x28u);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    bool has_sel = ((s->flags & EGUI_DOCVIEW_SELECTABLE) != 0u) &&
                   egui__dv_has_nonempty_sel(s, &sb, &so, &eb, &eo);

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
            int16_t blk_x1 = (int16_t)(cx1 + bm.box_x1_rel);
            int16_t blk_x2 = (int16_t)(cx1 + bm.box_x2_rel);
            int16_t blk_w = (int16_t)(blk_x2 - blk_x1 + 1);
            GuiRect cr = { blk_x1, dv_clamp_i16(cy1_64), blk_x2, dv_clamp_i16(cy2_64) };
            GuiColor text_col = fg_main;

            bool is_dark = dv_is_dark_color(bg);
            if (b->kind == EGUI_DOC_PARAGRAPH && (b->flags & EGUI_DOC_ROLE_USER) != 0u) {
                uint8_t bub_rad = EGUI_DESKTOP ? 12u : 8u;
                if (bm.hdr_h > 0 && b->title) {
                    uint8_t tfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    uint8_t ufs = EGUI_DESKTOP ? (uint8_t)(tfs | EGUI_FONT_BOLD) : tfs;
                    uint16_t ttl_len = dv_title_len(b->title, b->title_len);
                    int32_t tw_hdr = egui__dv_slice_width(ctx, b->title, 0u, ttl_len, ufs);
                    int16_t tx = dv_clamp_i16((int64_t)blk_x2 - tw_hdr - 4);
                    if (tx < blk_x1) tx = blk_x1;
                    if (sy1_64 + bm.hdr_h >= bclip.y1 && sy1_64 <= bclip.y2) {
                        GuiColor uc = is_dark ? EGUI_COL(0x93u, 0xC5u, 0xFDu)
                                              : EGUI_COL(0x25u, 0x63u, 0xEBu);
                        egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                             tx, dv_clamp_i16(sy1_64),
                                             b->title, ttl_len, ufs, uc, true);
                    }
                }
                int64_t by1_64 = sy1_64 + bm.hdr_h;
                if (by1_64 < (int64_t)bclip.y1 - 32) by1_64 = (int64_t)bclip.y1 - 32;
                if (by1_64 <= cy2_64) {
                    GuiRect br = { blk_x1, dv_clamp_i16(by1_64), blk_x2, dv_clamp_i16(cy2_64) };
                    egui_draw_rrect(buf, stride, tile, &bclip, br, bub_rad,
                                    is_dark ? EGUI_COL(0x1Bu, 0x3Bu, 0x6Fu)
                                            : EGUI_COL(0xDBu, 0xEAu, 0xFEu));
                    egui_draw_rrect_border(buf, stride, tile, &bclip, br, bub_rad, 1u,
                                           is_dark ? EGUI_COL(0x2Eu, 0x5Eu, 0xA8u)
                                                   : EGUI_COL(0x93u, 0xC5u, 0xFDu));
                }
                text_col = is_dark ? EGUI_COL(0xF8u, 0xFAu, 0xFCu)
                                   : EGUI_COL(0x0Fu, 0x17u, 0x2Au);
            } else if (b->kind == EGUI_DOC_PARAGRAPH && (b->flags & EGUI_DOC_ROLE_ASSISTANT) != 0u &&
                       bm.hdr_h > 0 && b->title) {
                uint8_t tfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                uint8_t afs = EGUI_DESKTOP ? (uint8_t)(tfs | EGUI_FONT_BOLD) : tfs;
                uint16_t ttl_len = dv_title_len(b->title, b->title_len);
                int16_t tlh = egui_font_line_height(ctx, tfs);
                if (tlh <= 0) tlh = 12;
                if (sy1_64 + bm.hdr_h >= bclip.y1 && sy1_64 <= bclip.y2) {
                    int16_t dy = dv_clamp_i16(sy1_64 + (tlh > 8 ? (tlh - 8) / 2 : 0));
                    GuiRect dot = { blk_x1, dy, (int16_t)(blk_x1 + 7), (int16_t)(dy + 7) };
                    GuiColor dot_c = is_dark ? EGUI_COL(0x38u, 0xBDu, 0xF8u)
                                             : EGUI_COL(0x25u, 0x63u, 0xEBu);
                    egui_draw_rrect(buf, stride, tile, &bclip, dot, 4u, dot_c);
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                         (int16_t)(blk_x1 + 12), dv_clamp_i16(sy1_64),
                                         b->title, ttl_len, afs, fg_main, true);
                }
            } else if (b->kind == EGUI_DOC_PARAGRAPH && bm.hdr_h > 0 && b->title) {
                uint8_t tfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                uint16_t ttl_len = dv_title_len(b->title, b->title_len);
                if (sy1_64 + 16 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + bm.text_x_rel), dv_clamp_i16(sy1_64),
                                   b->title, ttl_len, tfs, fg_muted, true);
                }
            } else if (b->kind == EGUI_DOC_HEADING) {
                uint8_t lvl = (uint8_t)(b->flags & EGUI_DOC_HEADING_MASK);
                if (lvl <= 1u && sy2_64 - 2 >= bclip.y1 && sy2_64 - 2 <= bclip.y2) {
                    GuiRect hr = { blk_x1, dv_clamp_i16(sy2_64 - 2), blk_x2, dv_clamp_i16(sy2_64 - 2) };
                    egui_draw_rect(buf, stride, tile, &bclip, hr,
                                   is_dark ? EGUI_COL(0x1Eu, 0x29u, 0x3Bu)
                                           : EGUI_COL(0xE2u, 0xE8u, 0xF0u));
                }
            } else if (b->kind == EGUI_DOC_CODE) {
                GuiColor code_bg = EGUI_COL(0x0Fu, 0x17u, 0x2Au);
                GuiColor code_hdr = EGUI_COL(0x1Eu, 0x29u, 0x3Bu);
                GuiColor code_bd = EGUI_COL(0x33u, 0x41u, 0x55u);
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad, code_bg);
                int64_t hdr_y2 = sy1_64 + bm.hdr_h - 1;
                if (hdr_y2 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    GuiRect hr = { blk_x1, dv_clamp_i16(sy1_64), blk_x2, dv_clamp_i16(hdr_y2) };
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad, code_hdr);
                    uint8_t hdr_fs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    const char *lang = b->title ? b->title : "code";
                    uint16_t lang_len = b->title ? dv_title_len(b->title, b->title_len) : 4u;
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(blk_x1 + 8), dv_clamp_i16(sy1_64 + 4),
                                   lang, lang_len, hdr_fs, EGUI_COL(0x94u, 0xA3u, 0xB8u), false);
                    bool hov_copy = (s->hover_copy_block == (int32_t)bi);
                    GuiRect br = {
                        (int16_t)(cx1 + bm.copy_x1_rel),
                        dv_clamp_i16(sy1_64 + bm.copy_y1_rel),
                        (int16_t)(cx1 + bm.copy_x2_rel),
                        dv_clamp_i16(sy1_64 + bm.copy_y2_rel)
                    };
                    egui_draw_rrect(buf, stride, tile, &bclip, br, 3u,
                                    hov_copy ? EGUI_COL(0x33u, 0x41u, 0x55u)
                                             : EGUI_COL(0x47u, 0x55u, 0x69u));
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, br, "Copy", hdr_fs,
                                           EGUI_COL(0xF8u, 0xFAu, 0xFCu), TEXT_ALIGN_CENTER);
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u, code_bd);
                text_col = EGUI_COL(0xE2u, 0xE8u, 0xF0u);
                sel_bg = EGUI_COL(0x38u, 0xBDu, 0xF8u, 0x66u);
            } else if (b->kind == EGUI_DOC_DIFF) {
                GuiColor diff_bg = EGUI_COL(0x0Fu, 0x17u, 0x2Au);
                GuiColor diff_hdr = EGUI_COL(0x1Eu, 0x29u, 0x3Bu);
                GuiColor diff_bd = EGUI_COL(0x33u, 0x41u, 0x55u);
                uint32_t tlen = dv_slice_len(b->text, b->text_len);
                uint8_t hdr_fs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad, diff_bg);
                int64_t hdr_y2 = sy1_64 + bm.hdr_h - 1;
                if (hdr_y2 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    GuiRect hr = { blk_x1, dv_clamp_i16(sy1_64), blk_x2, dv_clamp_i16(hdr_y2) };
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad, diff_hdr);
                    const char *ttl = b->title ? b->title : "diff";
                    uint16_t ttl_len = b->title ? dv_title_len(b->title, b->title_len) : 4u;
                    int16_t copy_x1 = (int16_t)(cx1 + bm.copy_x1_rel);
                    uint32_t add_c = 0u, del_c = 0u;
                    egui__dv_diff_stats(b->text, tlen, &add_c, &del_c);
                    char abuf[16], dbuf[16];
                    abuf[0] = '+';
                    uint32_t al = 1u + dv_fmt_u32(add_c, abuf + 1, (uint32_t)(sizeof(abuf) - 1u));
                    dbuf[0] = '-';
                    uint32_t dl = 1u + dv_fmt_u32(del_c, dbuf + 1, (uint32_t)(sizeof(dbuf) - 1u));
                    int32_t aw = egui__dv_slice_width(ctx, abuf, 0u, al, hdr_fs);
                    int32_t dw = egui__dv_slice_width(ctx, dbuf, 0u, dl, hdr_fs);
                    int32_t stat_w = aw + 6 + dw;
                    int32_t ttl_max = (int32_t)copy_x1 - ((int32_t)blk_x1 + 8) - stat_w - 10;
                    int32_t ttl_w = egui__dv_slice_width(ctx, ttl, 0u, ttl_len, hdr_fs);
                    bool show_stats = (ttl_max >= 20 && ttl_w <= ttl_max);
                    int16_t ttl_lim = show_stats ? dv_clamp_i16((int64_t)copy_x1 - stat_w - 10)
                                                 : dv_clamp_i16((int64_t)copy_x1 - 6);
                    if (ttl_lim > blk_x1 + 8) {
                        GuiRect tclip = { (int16_t)(blk_x1 + 8), dv_clamp_i16(sy1_64),
                                          ttl_lim, dv_clamp_i16(hdr_y2) };
                        GuiRect tclip_i;
                        if (egui__rect_intersect(bclip, tclip, &tclip_i)) {
                            egui__dv_paint_slice(ctx, buf, stride, tile, &tclip_i,
                                           (int16_t)(blk_x1 + 8), dv_clamp_i16(sy1_64 + 4),
                                           ttl, ttl_len, hdr_fs,
                                           EGUI_COL(0xCBu, 0xD5u, 0xE1u), false);
                        }
                    }
                    if (show_stats) {
                        int16_t ax = dv_clamp_i16((int64_t)copy_x1 - stat_w - 6);
                        int16_t dx = dv_clamp_i16((int64_t)ax + aw + 6);
                        egui__dv_paint_slice(ctx, buf, stride, tile, &bclip, ax, dv_clamp_i16(sy1_64 + 4),
                                       abuf, al, hdr_fs, EGUI_COL(0x4Au, 0xDEu, 0x80u), true);
                        egui__dv_paint_slice(ctx, buf, stride, tile, &bclip, dx, dv_clamp_i16(sy1_64 + 4),
                                       dbuf, dl, hdr_fs, EGUI_COL(0xF8u, 0x71u, 0x71u), true);
                    }
                    bool hov_copy = (s->hover_copy_block == (int32_t)bi);
                    GuiRect br = {
                        copy_x1,
                        dv_clamp_i16(sy1_64 + bm.copy_y1_rel),
                        (int16_t)(cx1 + bm.copy_x2_rel),
                        dv_clamp_i16(sy1_64 + bm.copy_y2_rel)
                    };
                    egui_draw_rrect(buf, stride, tile, &bclip, br, 3u,
                                    hov_copy ? EGUI_COL(0x33u, 0x41u, 0x55u)
                                             : EGUI_COL(0x47u, 0x55u, 0x69u));
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, br, "Copy", hdr_fs,
                                           EGUI_COL(0xF8u, 0xFAu, 0xFCu), TEXT_ALIGN_CENTER);
                }
                bool blk_sel = has_sel && bi >= sb && bi <= eb;
                uint32_t sa = 0u, se = 0u;
                if (blk_sel) {
                    sa = (bi == sb) ? so : 0u;
                    se = (bi == eb) ? eo : tlen;
                    if (sa >= se) blk_sel = false;
                }
                GuiRect dbox = { dv_clamp_i16((int64_t)blk_x1 + 1),
                                 dv_clamp_i16(hdr_y2 + 1),
                                 dv_clamp_i16((int64_t)blk_x2 - 1),
                                 dv_clamp_i16(sy2_64 - 1) };
                GuiRect dclip;
                if (dbox.x2 >= dbox.x1 && dbox.y2 >= dbox.y1 &&
                    egui__rect_intersect(bclip, dbox, &dclip)) {
                    (void)egui__dv_diff_walk(ctx, DV_WALK_PAINT, b->text, tlen, bm.text_fs, hdr_fs,
                                       blk_w, blk_sel, sa, se, buf, stride, tile, &dclip,
                                       blk_x1, sy1_64 + bm.text_y_rel, 0, 0);
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u, diff_bd);
            } else if (b->kind == EGUI_DOC_TABLE) {
                GuiColor tbl_bg = is_dark ? EGUI_COL(0x0Fu, 0x17u, 0x2Au) : EGUI_COL(0xFFu, 0xFFu, 0xFFu);
                GuiColor tbl_bd = is_dark ? EGUI_COL(0x33u, 0x41u, 0x55u) : EGUI_COL(0xCBu, 0xD5u, 0xE1u);
                uint32_t tlen = dv_slice_len(b->text, b->text_len);
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad, tbl_bg);
                bool blk_sel = has_sel && bi >= sb && bi <= eb;
                uint32_t sa = 0u, se = 0u;
                if (blk_sel) {
                    sa = (bi == sb) ? so : 0u;
                    se = (bi == eb) ? eo : tlen;
                    if (sa >= se) blk_sel = false;
                }
                GuiColor tbl_sel_bg = (n->state & ST_FOCUSED)
                                          ? EGUI_COL(0x25u, 0x63u, 0xEBu, 0x44u)
                                          : EGUI_COL(0x64u, 0x74u, 0x8Bu, 0x28u);
                GuiRect tbox = { dv_clamp_i16((int64_t)blk_x1 + 1),
                                 dv_clamp_i16(sy1_64 + 1),
                                 dv_clamp_i16((int64_t)blk_x2 - 1),
                                 dv_clamp_i16(sy2_64 - 1) };
                GuiRect tclip_i;
                if (tbox.x2 >= tbox.x1 && tbox.y2 >= tbox.y1 &&
                    egui__rect_intersect(bclip, tbox, &tclip_i)) {
                    (void)egui__dv_table_walk(ctx, DV_WALK_PAINT, b->text, tlen, bm.text_fs, blk_w,
                                        fg_main, is_dark, blk_sel, sa, se, tbl_sel_bg,
                                        buf, stride, tile, &tclip_i, blk_x1, sy1_64 + bm.text_y_rel,
                                        0, 0);
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u, tbl_bd);
            } else if (b->kind == EGUI_DOC_QUOTE) {
                egui_draw_rect(buf, stride, tile, &bclip, cr,
                               is_dark ? EGUI_COL(0x14u, 0x1Cu, 0x2Bu)
                                       : EGUI_COL(0xF8u, 0xFAu, 0xFCu));
                GuiRect bar = { blk_x1, cr.y1, (int16_t)(blk_x1 + 2), cr.y2 };
                egui_draw_rect(buf, stride, tile, &bclip, bar,
                               is_dark ? EGUI_COL(0x38u, 0xBDu, 0xF8u)
                                       : EGUI_COL(0x94u, 0xA3u, 0xB8u));
                text_col = is_dark ? EGUI_COL(0xCBu, 0xD5u, 0xE1u)
                                   : EGUI_COL(0x47u, 0x55u, 0x69u);
            } else if (b->kind == EGUI_DOC_LIST_ITEM) {
                if (sy1_64 + 16 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    if (b->title && dv_title_len(b->title, b->title_len) > 0u) {
                        uint16_t ml = dv_title_len(b->title, b->title_len);
                        egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                       (int16_t)(blk_x1 + 2), dv_clamp_i16(sy1_64),
                                       b->title, ml, base_fs, fg_muted, true);
                    } else {
                        int16_t by = dv_clamp_i16(sy1_64 + 6);
                        GuiRect dot = { (int16_t)(blk_x1 + 5), by, (int16_t)(blk_x1 + 9), (int16_t)(by + 4) };
                        egui_draw_rrect(buf, stride, tile, &bclip, dot, 2u, fg_muted);
                    }
                }
            } else if (b->kind == EGUI_DOC_TOOL_CALL) {
                bool hov_tool = (s->hover_tool_block == (int32_t)bi);
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad,
                                is_dark ? EGUI_COL(0x11u, 0x18u, 0x26u)
                                        : EGUI_COL(0xF8u, 0xFAu, 0xFCu));
                int64_t hdr_y2 = sy1_64 + bm.hdr_h - 1;
                if (hdr_y2 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    GuiRect hr = { blk_x1, dv_clamp_i16(sy1_64), blk_x2, dv_clamp_i16(hdr_y2) };
                    GuiColor hdr_bg = is_dark
                        ? (hov_tool ? EGUI_COL(0x22u, 0x30u, 0x49u) : EGUI_COL(0x18u, 0x22u, 0x34u))
                        : (hov_tool ? EGUI_COL(0xE2u, 0xE8u, 0xF0u) : EGUI_COL(0xF1u, 0xF5u, 0xF9u));
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad, hdr_bg);
                    const char *chev = bm.collapsed ? ">" : "v";
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(blk_x1 + 8), dv_clamp_i16(sy1_64 + 5),
                                   chev, 1u, base_fs, fg_muted, true);
                    const char *tname = b->title ? b->title : "Tool Call";
                    uint16_t tnl = b->title ? dv_title_len(b->title, b->title_len) : 9u;
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(blk_x1 + 22), dv_clamp_i16(sy1_64 + 5),
                                   tname, tnl, base_fs, fg_main, true);
                    const char *badge = (const char *)0;
                    GuiColor badge_c = fg_muted;
                    if (b->flags & EGUI_DOC_STATUS_ERR) {
                        badge = "ERR";
                        badge_c = EGUI_COL(0xDCu, 0x26u, 0x26u);
                    } else if (b->flags & EGUI_DOC_STATUS_OK) {
                        badge = "OK";
                        badge_c = EGUI_COL(0x16u, 0xA3u, 0x4Au);
                    } else if (b->flags & EGUI_DOC_STATUS_RUNNING) {
                        badge = "RUN";
                        badge_c = EGUI_COL(0x25u, 0x63u, 0xEBu);
                    }
                    if (badge) {
                        uint8_t bfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                        GuiRect bdg = { (int16_t)(blk_x2 - 44), dv_clamp_i16(sy1_64 + 4),
                                        (int16_t)(blk_x2 - 8), dv_clamp_i16(hdr_y2 - 4) };
                        egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, bdg, badge, bfs,
                                               badge_c, TEXT_ALIGN_RIGHT);
                    }
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u,
                                       is_dark ? EGUI_COL(0x27u, 0x35u, 0x4Du)
                                               : EGUI_COL(0xCBu, 0xD5u, 0xE1u));
                text_col = is_dark ? EGUI_COL(0xCBu, 0xD5u, 0xE1u)
                                   : EGUI_COL(0x33u, 0x41u, 0x55u);
            } else if (b->kind == EGUI_DOC_DIVIDER) {
                int64_t midy = sy1_64 + bm.total_h / 2;
                if (midy >= bclip.y1 && midy <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(midy), cx2, dv_clamp_i16(midy) };
                    egui_draw_rect(buf, stride, tile, &bclip, hr,
                                   is_dark ? EGUI_COL(0x1Eu, 0x29u, 0x3Bu)
                                           : EGUI_COL(0xE2u, 0xE8u, 0xF0u));
                }
            } else if (b->kind == EGUI_DOC_IMAGE) {
                GuiColor img_bg = is_dark ? EGUI_COL(0x0Fu, 0x17u, 0x2Au) : EGUI_COL(0xF8u, 0xFAu, 0xFCu);
                GuiColor img_bd = is_dark ? EGUI_COL(0x33u, 0x41u, 0x55u) : EGUI_COL(0xCBu, 0xD5u, 0xE1u);
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad, img_bg);
                if (b->image && b->image->pixels && bm.img_w > 0 && bm.img_h > 0) {
                    int16_t ix = (int16_t)(blk_x1 + bm.img_x_rel);
                    int16_t iy = dv_clamp_i16(sy1_64 + bm.img_y_rel);
                    bool gpu_active = false;
#if EGUI_DESKTOP
                    gpu_active = (egui__gpu_backend() != (const GuiRenderBackend *)0);
#endif
                    if (gpu_active) {
                        GuiRect img_r = { ix, iy,
                                          dv_clamp_i16((int32_t)ix + bm.img_w - 1),
                                          dv_clamp_i16((int32_t)iy + bm.img_h - 1) };
                        GuiRect iclip;
                        if (egui__rect_intersect(img_r, bclip, &iclip)) {
                            egui_draw_image(buf, stride, tile, &iclip, ix, iy, b->image, fg_main);
                        }
                    } else if (bm.img_w == (int16_t)b->image->w &&
                               bm.img_h == (int16_t)b->image->h) {
                        egui_draw_image(buf, stride, tile, &bclip, ix, iy, b->image, fg_main);
                    } else {
                        /* Nearest-neighbor downscale when image exceeds card width. */
                        GuiRect img_r = { ix, iy,
                                          dv_clamp_i16((int32_t)ix + bm.img_w - 1),
                                          dv_clamp_i16((int32_t)iy + bm.img_h - 1) };
                        GuiRect ic;
                        if (egui__rect_intersect(img_r, bclip, &ic) &&
                            egui__rect_intersect(ic, *tile, &ic)) {
                            bool dpi_on = false;
#if EGUI_DESKTOP
                            dpi_on = egui__dpi_active();
#endif
                            for (int16_t py = ic.y1; py <= ic.y2; py++) {
                                uint32_t sy_src = (uint32_t)(((int32_t)(py - iy) * (int32_t)b->image->h) /
                                                             (int32_t)bm.img_h);
                                if (sy_src >= b->image->h) sy_src = b->image->h - 1u;
                                GuiColor *drow = dpi_on ? (GuiColor *)0
                                                        : (buf + (py - tile->y1) * (int32_t)stride + (ic.x1 - tile->x1));
                                for (int16_t px = ic.x1; px <= ic.x2; px++) {
                                    uint32_t sx_src = (uint32_t)(((int32_t)(px - ix) * (int32_t)b->image->w) /
                                                                 (int32_t)bm.img_w);
                                    if (sx_src >= b->image->w) sx_src = b->image->w - 1u;
                                    uint32_t soff = sy_src * b->image->w + sx_src;
                                    if (b->image->format == EGUI_IMG_ARGB8888) {
                                        uint32_t argb = ((const uint32_t *)b->image->pixels)[soff];
                                        if ((argb >> 24) >= 128u) {
#if EGUI_COLOR_DEPTH == 32
                                            GuiColor col = (GuiColor)argb;
#else
                                            GuiColor col = (GuiColor)(((argb >> 8) & 0xF800u) |
                                                                      ((argb >> 5) & 0x07E0u) |
                                                                      ((argb >> 3) & 0x001Fu));
#endif
                                            if (dpi_on) egui__put_px_clipped(buf, stride, tile, &bclip, px, py, col);
                                            else drow[px - ic.x1] = col;
                                        }
                                    } else if (b->image->format == EGUI_IMG_RGB565) {
                                        uint16_t p16 = ((const uint16_t *)b->image->pixels)[soff];
#if EGUI_COLOR_DEPTH == 32
                                        uint32_t r = ((uint32_t)(p16 >> 11) * 255u) / 31u;
                                        uint32_t g = ((uint32_t)((p16 >> 5) & 0x3Fu) * 255u) / 63u;
                                        uint32_t bl = ((uint32_t)(p16 & 0x1Fu) * 255u) / 31u;
                                        GuiColor col = (GuiColor)(0xFF000000u | (r << 16) | (g << 8) | bl);
#else
                                        GuiColor col = (GuiColor)p16;
#endif
                                        if (dpi_on) egui__put_px_clipped(buf, stride, tile, &bclip, px, py, col);
                                        else drow[px - ic.x1] = col;
                                    }
                                }
                            }
                        }
                    }
                }
                if (!bm.has_text && b->title && dv_title_len(b->title, b->title_len) > 0u) {
                    uint8_t cfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    uint16_t tl = dv_title_len(b->title, b->title_len);
                    int64_t cy = sy1_64 + bm.img_y_rel + bm.img_h + ((bm.img_h > 0) ? 4 : 0);
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                         (int16_t)(blk_x1 + bm.img_x_rel), dv_clamp_i16(cy),
                                         b->title, tl, cfs, fg_muted, false);
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u, img_bd);
                text_col = fg_muted;
            }

            if (bm.has_text && b->kind != EGUI_DOC_DIFF && b->kind != EGUI_DOC_TABLE) {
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
                                                  ? EGUI_COL(0x25u, 0x63u, 0xEBu, 0x44u)
                                                  : EGUI_COL(0x64u, 0x74u, 0x8Bu, 0x28u));
                bool hov_link_blk = (s->hover_link_block == (int32_t)bi);
                egui__dv_walk_block_text(ctx, s, b, DV_WALK_PAINT, b->text, tlen, bm.text_fs,
                                   bm.text_w, bm.text_bold, text_col, is_dark,
                                   hov_link_blk, s->hover_link_s, blk_sel, sa, se, line_sel_bg,
                                   buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + bm.text_x_rel), sy1_64 + bm.text_y_rel, 0, 0);
            }

            if (bm.action_count > 0u && b->actions) {
                int64_t ay1 = sy1_64 + bm.action_y1_rel;
                int64_t ay2 = sy1_64 + bm.action_y2_rel;
                if (ay2 >= bclip.y1 && ay1 <= bclip.y2) {
                    uint8_t afs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    for (uint8_t ai = 0u; ai < bm.action_count; ai++) {
                        const GuiDocAction *act = &b->actions[ai];
                        bool hov_act = (!act->disabled &&
                                        s->hover_action_block == (int32_t)bi &&
                                        s->hover_action_idx == (int8_t)ai);
                        GuiRect abr = {
                            (int16_t)(cx1 + bm.action_x1_rel[ai]),
                            dv_clamp_i16(ay1),
                            (int16_t)(cx1 + bm.action_x2_rel[ai]),
                            dv_clamp_i16(ay2)
                        };
                        GuiColor abg, afg, abd;
                        if (act->disabled) {
                            abg = EGUI_COL(0xE2u, 0xE8u, 0xF0u);
                            afg = EGUI_COL(0x94u, 0xA3u, 0xB8u);
                            abd = EGUI_COL(0xCBu, 0xD5u, 0xE1u);
                        } else if (act->style == EGUI_DOC_ACT_PRIMARY) {
                            abg = hov_act ? EGUI_COL(0x1Du, 0x4Eu, 0xD8u) : EGUI_COL(0x25u, 0x63u, 0xEBu);
                            afg = EGUI_COL(0xFFu, 0xFFu, 0xFFu);
                            abd = abg;
                        } else if (act->style == EGUI_DOC_ACT_DANGER) {
                            abg = hov_act ? EGUI_COL(0xB9u, 0x1Cu, 0x1Cu) : EGUI_COL(0xDCu, 0x26u, 0x26u);
                            afg = EGUI_COL(0xFFu, 0xFFu, 0xFFu);
                            abd = abg;
                        } else {
                            abg = hov_act ? EGUI_COL(0xE2u, 0xE8u, 0xF0u) : EGUI_COL(0xF1u, 0xF5u, 0xF9u);
                            afg = EGUI_COL(0x0Fu, 0x17u, 0x2Au);
                            abd = EGUI_COL(0xCBu, 0xD5u, 0xE1u);
                        }
                        egui_draw_rrect(buf, stride, tile, &bclip, abr, 4u, abg);
                        if (act->style == EGUI_DOC_ACT_DEFAULT || act->disabled) {
                            egui_draw_rrect_border(buf, stride, tile, &bclip, abr, 4u, 1u, abd);
                        }
                        egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, abr,
                                               act->label ? act->label : "", afs,
                                               afg, TEXT_ALIGN_CENTER);
                    }
                }
            }
        }
        cur_y += bm.total_h + DV_DOC_GAP;
    }

    if (!EGUI_DESKTOP || st->overflow == OVERFLOW_VISIBLE) {
        GuiRect sb_tr, sb_th;
        int32_t sb_ms = 0;
        if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
            egui__paint_scrollbar_box(ctx, idx, buf, stride, tile, clip, sb_tr, sb_th, 0u);
        }
    }
}

/* ================================================================ Public API */

static void dv_search_recompute(GuiDocViewSlot *s, int32_t target_idx)
{
    if (!s) return;
    s->search_total = 0u;
    s->search_current = -1;
    s->search_match_block = -1;
    s->search_match_off = 0u;
    if (!s->blocks || s->count == 0u || s->search_len == 0u) return;

    uint32_t total = 0u;
    for (uint32_t bi = 0u; bi < s->count; bi++) {
        const GuiDocBlock *b = &s->blocks[bi];
        if (b->kind == EGUI_DOC_DIVIDER || !b->text) continue;
        uint32_t tlen = dv_slice_len(b->text, b->text_len);
        uint32_t p = 0u;
        while (p + s->search_len <= tlen) {
            if (egui__dv_ci_match_at(b->text, tlen, p, s->search_query, s->search_len)) {
                total++;
                p += s->search_len;
            } else {
                p++;
            }
        }
    }
    s->search_total = total;
    if (total == 0u) return;

    int32_t want = target_idx;
    if (want < 0) want = 0;
    uint32_t want_u = (uint32_t)want % total;
    s->search_current = (int32_t)want_u;

    uint32_t seen = 0u;
    for (uint32_t bi = 0u; bi < s->count; bi++) {
        const GuiDocBlock *b = &s->blocks[bi];
        if (b->kind == EGUI_DOC_DIVIDER || !b->text) continue;
        uint32_t tlen = dv_slice_len(b->text, b->text_len);
        uint32_t p = 0u;
        while (p + s->search_len <= tlen) {
            if (egui__dv_ci_match_at(b->text, tlen, p, s->search_query, s->search_len)) {
                if (seen == want_u) {
                    s->search_match_block = (int32_t)bi;
                    s->search_match_off = p;
                    return;
                }
                seen++;
                p += s->search_len;
            } else {
                p++;
            }
        }
    }
}

/**
 * Bind caller-owned `blocks[0..count)` array to docview `idx`, resetting selection/hover state
 * (and preserving `toggle_xor[]` collapse overrides if `blocks` pointer did not change).
 */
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
    s->hover_action_block = -1;
    s->hover_action_idx = -1;
    s->hover_link_s = 0u;
    s->dragging_sel = false;
    s->sel_anchor_block = 0u;
    s->sel_anchor_off = 0u;
    s->sel_caret_block = 0u;
    s->sel_caret_off = 0u;
#if EGUI_DESKTOP
    egui_anim_stop(ctx, idx, 0xD001u);
#endif
    s->layout_dirty = true;
    dv_search_recompute(s, s->search_current);
    dv_sync_scroll(ctx, idx, s, true);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Notify `TAG_DOCVIEW` that caller mutated block contents in-place (e.g. streaming LLM tokens)
 * so cached block heights, search matches, and bottom-follow scrolling update.
 */
void egui_docview_notify_changed(GuiCtx *ctx, GuiIdx idx, bool follow_bottom)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    bool was_sticky = s->sticky_bottom || egui_docview_is_at_bottom(ctx, idx);
    s->layout_dirty = true;
    s->sticky_bottom = was_sticky;
    if (s->search_len > 0u) dv_search_recompute(s, s->search_current);
    if (follow_bottom && was_sticky && (s->flags & EGUI_DOCVIEW_FOLLOW_BOTTOM) != 0u) {
        dv_sync_scroll(ctx, idx, s, true);
    } else {
        dv_sync_scroll(ctx, idx, s, false);
    }
    egui_invalidate_node(ctx, idx);
}

/** Configure `EGUI_DOCVIEW_*` behavior flags (`SELECTABLE`, `FOLLOW_BOTTOM`, `PLAIN_TEXT`, etc.). */
void egui_docview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return;
    bool plain_changed = (((s->flags ^ flags) & EGUI_DOCVIEW_PLAIN_TEXT) != 0u);
    s->flags = flags;
    if ((flags & EGUI_DOCVIEW_SELECTABLE) == 0u) {
        s->sel_anchor_block = 0u;
        s->sel_anchor_off = 0u;
        s->sel_caret_block = 0u;
        s->sel_caret_off = 0u;
        s->dragging_sel = false;
    }
    if (plain_changed) {
        s->layout_dirty = true;
        dv_sync_scroll(ctx, idx, s, false);
    }
    egui_invalidate_node(ctx, idx);
}

/** Return active `EGUI_DOCVIEW_*` flag bitmask for node `idx`. */
uint8_t egui_docview_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    return s ? s->flags : 0u;
}

/** Register callback invoked when a code/diff block's Copy button is clicked. */
void egui_docview_set_on_copy_code(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_copy_code)(GuiIdx node, uint32_t block_idx,
                                                        const char *code, uint32_t len,
                                                        void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_copy_code = on_copy_code;
}

/** Register callback invoked when a tool-call block is collapsed or expanded by the user. */
void egui_docview_set_on_toggle_block(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_toggle_block)(GuiIdx node, uint32_t block_idx,
                                                              bool collapsed, void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_toggle_block = on_toggle_block;
}

/** Register callback invoked when an inline Markdown `[label](url)` link is clicked. */
void egui_docview_set_on_link_click(GuiCtx *ctx, GuiIdx idx,
                                    void (*on_link_click)(GuiIdx node, uint32_t block_idx,
                                                          const char *url, uint32_t url_len,
                                                          const char *label, uint32_t label_len,
                                                          void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_link_click = on_link_click;
}

/** Register callback invoked when an inline block action button (e.g. Approve/Reject) is clicked. */
void egui_docview_set_on_block_action(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_block_action)(GuiIdx node, uint32_t block_idx,
                                                              uint32_t block_id, uint32_t action_id,
                                                              void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_block_action = on_block_action;
}

/** Compute screen-space bounding rectangle of action button `action_idx` on `block_idx`. */
bool egui_docview_action_btn_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                  uint8_t action_idx, GuiRect *out_rect)
{
    if (out_rect) *out_rect = (GuiRect){ 0, 0, 0, 0 };
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s || !s->blocks || block_idx >= s->count) return false;
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) return false;

    int32_t total_h = dv_compute_total_h_c(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int64_t cur_y = pad_y;
    for (uint32_t bi = 0u; bi < block_idx; bi++) {
        DvBlockMetrics bm;
        dv_block_metrics(ctx, s, bi, cw, base_fs, &bm);
        cur_y += bm.total_h + DV_DOC_GAP;
    }
    DvBlockMetrics bm;
    dv_block_metrics(ctx, s, block_idx, cw, base_fs, &bm);
    if (action_idx >= bm.action_count) return false;
    int64_t sy1 = (int64_t)body.y1 + cur_y - sy;
    if (out_rect) {
        out_rect->x1 = (int16_t)(cx1 + bm.action_x1_rel[action_idx]);
        out_rect->y1 = dv_clamp_i16(sy1 + bm.action_y1_rel);
        out_rect->x2 = (int16_t)(cx1 + bm.action_x2_rel[action_idx]);
        out_rect->y2 = dv_clamp_i16(sy1 + bm.action_y2_rel);
    }
    return true;
}

/** Immediately set docview `scroll_y`, updating `sticky_bottom` state and invalidating. */
void egui_docview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return;
#if EGUI_DESKTOP
    egui_anim_stop(ctx, idx, 0xD001u);
#endif
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    (void)body;
    (void)total_h;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > max_s) scroll_y = max_s;
    s->scroll_y = scroll_y;
#if EGUI_DESKTOP
    s->target_scroll_y = scroll_y;
#endif
    s->sticky_bottom = (max_s <= 0 || scroll_y >= max_s - 4);
    egui_invalidate_node(ctx, idx);
}

#if EGUI_DESKTOP
/** Animation step callback driving smooth scroll interpolation on Desktop. */
static void dv_smooth_step(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)user;
    GuiDocViewSlot *s = find_dv(ctx, node);
    if (!s) return;
    GuiRect body;
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, node, s, &body, &total_h);
    (void)body;
    (void)total_h;
    if (val < 0) val = 0;
    if (val > max_s) val = max_s;
    s->scroll_y = val;
    s->sticky_bottom = (max_s <= 0 || val >= max_s - 4);
    egui_invalidate_node(ctx, node);
}
#endif

/** Scroll docview to `scroll_y`, using animated ease-out when `EGUI_DOCVIEW_SMOOTH_SCROLL` is set. */
void egui_docview_scroll_to(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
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
#if EGUI_DESKTOP
    s->target_scroll_y = scroll_y;
    if ((s->flags & EGUI_DOCVIEW_SMOOTH_SCROLL) != 0u && s->scroll_y != scroll_y) {
        if (egui_anim_start(ctx, idx, 0xD001u, s->scroll_y, scroll_y, 140u,
                            EGUI_EASE_OUT_QUAD, dv_smooth_step, NULL)) {
            return;
        }
    }
    egui_anim_stop(ctx, idx, 0xD001u);
#endif
    s->scroll_y = scroll_y;
    s->sticky_bottom = (max_s <= 0 || scroll_y >= max_s - 4);
    egui_invalidate_node(ctx, idx);
}

/** Scroll docview so the top edge of `block_idx` aligns with the viewport top padding. */
void egui_docview_scroll_to_block(GuiCtx *ctx, GuiIdx idx, uint32_t block_idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s || !s->blocks || block_idx >= s->count) return;
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) return;
    int64_t doc_y = 0;
    DvBlockMetrics bm;
    if (!dv_block_y_c(ctx, s, cw, pad_y, base_fs, block_idx, &doc_y, &bm)) return;
    int32_t target_y = (int32_t)(doc_y > pad_y ? doc_y - pad_y : 0);
    egui_docview_scroll_to(ctx, idx, target_y);
}

/** Read current vertical scroll offset clamped to valid bounds. */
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

/** Pin `sticky_bottom` and scroll immediately to the bottom of the document. */
void egui_docview_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return;
#if EGUI_DESKTOP
    egui_anim_stop(ctx, idx, 0xD001u);
#endif
    s->sticky_bottom = true;
    dv_sync_scroll(ctx, idx, s, true);
    egui_invalidate_node(ctx, idx);
}

/** Return true if viewport scroll is within 4px of the bottom edge. */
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

/** Query docview body rect, max scroll offset, and total content height. */
bool egui_docview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                           int32_t *out_max_scroll, int32_t *out_total_h)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    GuiRect body = { 0, 0, -1, -1 };
    int32_t total_h = 0;
    int32_t max_s = dv_max_scroll_c(ctx, idx, s, &body, &total_h);
    if (body.x2 < body.x1 || body.y2 < body.y1) return false;
    if (out_body) *out_body = body;
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = total_h;
    return true;
}

/** Compute screen-space bounding rectangle of `block_idx` relative to current `scroll_y`. */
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
        *out_rect = (GuiRect) { (int16_t)(cx1 + bm.box_x1_rel), (int16_t)sy1,
                                (int16_t)(cx1 + bm.box_x2_rel), (int16_t)sy2 };
    }
    return true;
}

/** Compute screen-space rect of the code/diff block Copy button (`false` if block has none). */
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

/** Return effective collapsed state of tool-call `block_idx`. */
bool egui_docview_is_block_collapsed(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx)
{
    return dv_block_collapsed_raw(find_dv_c(ctx, idx), block_idx);
}

/** Expand or collapse tool-call `block_idx`, resync checkpoint heights, and repaint. */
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

/**
 * Perform case-insensitive substring search across all blocks, scroll to the first match,
 * and return total match count (`0` clears search highlights). Truncates at UTF-8 boundary.
 */
uint32_t egui_docview_set_search(GuiCtx *ctx, GuiIdx idx, const char *query)
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (!s) return 0u;
    if (!query || !query[0]) {
        egui_docview_clear_search(ctx, idx);
        return 0u;
    }
    uint16_t max_len = (uint16_t)(EGUI_DOCVIEW_SEARCH_CAP - 1u);
    uint16_t n = 0u;
    while (n < max_len && query[n] != '\0') n++;
    if (query[n] != '\0') {
        while (n > 0u && (((uint8_t)query[n] & 0xC0u) == 0x80u)) n--;
    }
    for (uint16_t i = 0u; i < n; i++) s->search_query[i] = query[i];
    s->search_query[n] = '\0';
    s->search_len = n;
    dv_search_recompute(s, 0);
    if (s->search_total > 0u && s->search_match_block >= 0) {
        egui_docview_scroll_to_block(ctx, idx, (uint32_t)s->search_match_block);
    }
    egui_invalidate_node(ctx, idx);
    return s->search_total;
}

/** Clear active docview search query and match highlights. */
void egui_docview_clear_search(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    if (s->search_len == 0u && s->search_total == 0u) return;
    s->search_query[0] = '\0';
    s->search_len = 0u;
    s->search_total = 0u;
    s->search_current = -1;
    s->search_match_block = -1;
    s->search_match_off = 0u;
    egui_invalidate_node(ctx, idx);
}

/** Return total number of active search matches across all docview blocks. */
uint32_t egui_docview_search_count(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    return s ? s->search_total : 0u;
}

/** Return 0-based index of the currently focused search match, or `-1`. */
int32_t egui_docview_search_current(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    return s ? s->search_current : -1;
}

/** Advance to the next search match (wrapping to 0) and scroll its block into view. */
bool egui_docview_search_next(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s || s->search_len == 0u) return false;
    dv_search_recompute(s, s->search_current + 1);
    if (s->search_total == 0u || s->search_match_block < 0) return false;
    egui_docview_scroll_to_block(ctx, idx, (uint32_t)s->search_match_block);
    egui_invalidate_node(ctx, idx);
    return true;
}

/** Step backward to the previous search match (wrapping to last) and scroll it into view. */
bool egui_docview_search_prev(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s || s->search_len == 0u) return false;
    dv_search_recompute(s, s->search_current);
    if (s->search_total == 0u) return false;
    int32_t prev_idx = (s->search_current > 0)
                           ? (s->search_current - 1)
                           : ((int32_t)s->search_total - 1);
    dv_search_recompute(s, prev_idx);
    if (s->search_match_block >= 0) {
        egui_docview_scroll_to_block(ctx, idx, (uint32_t)s->search_match_block);
    }
    egui_invalidate_node(ctx, idx);
    return true;
}

#else
typedef int egui_disabled_tu_docview_t;
#endif /* EGUI_USE_DOCVIEW */
