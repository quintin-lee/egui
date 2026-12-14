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
    char tmp[128];
    uint32_t off = 0u;
    int32_t cur_x = pen_x;
    while (off < len) {
        uint32_t chunk = 0u;
        int32_t chunk_w = 0;
        while (off + chunk < len) {
            uint16_t clen = 0u;
            int16_t cw = egui__dv_cp_width_bounded(ctx, text, len, off + chunk, &clen, fs);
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
    s->hover_action_block = -1;
    s->hover_action_idx = -1;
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
    s->on_block_action = (void (*)(GuiIdx, uint32_t, uint32_t, uint32_t, void *))0;
}

EGUI_DECLARE_SLOT(dv, GuiDocViewSlot, docviews, TAG_DOCVIEW, EGUI_MAX_DOCVIEWS, dv_reset)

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
            int16_t cw = egui__dv_cp_width_bounded(ctx, text, text_len, line_end, &clen, fs);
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
                    int32_t x1_off = egui__dv_slice_width(ctx, text, line_start, sa, fs);
                    int32_t x2_off = x1_off + egui__dv_slice_width(ctx, text, sa, sb, fs);
                    if (covers_nl) x2_off += 4;
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x2_off - 1), ly2 };
                    GuiRect sc;
                    if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                } else if (covers_nl) {
                    int32_t x1_off = egui__dv_slice_width(ctx, text, line_start, line_end, fs);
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
                    int16_t cw = egui__dv_cp_width_bounded(ctx, text, line_end, cur, &clen, fs);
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
        DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, h_fs,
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
        DvWalkRes wr = egui__dv_text_walk(ctx, DV_WALK_MEASURE, b->text, tlen, code_fs, tw, false,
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
    case EGUI_DOC_DIFF: {
        int16_t pad_v = EGUI_DESKTOP ? 4 : 3;
        uint8_t hdr_fs = (fs > 2u) ? (uint8_t)(fs - 2u) : fs;
        int16_t hdr_lh = egui_font_line_height(ctx, hdr_fs);
        if (hdr_lh <= 0) hdr_lh = 12;
        int32_t hdr_h = (int32_t)hdr_lh + 8;
        int16_t copy_w = EGUI_DESKTOP ? 52 : 44;
        if (copy_w > cw / 2) copy_w = (int16_t)(cw / 2);
        uint8_t code_fs = (uint8_t)(fs | EGUI_FONT_MONO);
        int16_t gutter_w = egui__dv_diff_gutter_w(ctx, cw, hdr_fs);
        int16_t pad_x = EGUI_DESKTOP ? 8 : 5;
        int32_t tw_i = (int32_t)cw - 1 - (int32_t)gutter_w - (int32_t)pad_x * 2;
        if (tw_i < 8) tw_i = 8;
        DvWalkRes wr = egui__dv_diff_walk(ctx, DV_WALK_MEASURE, b->text, tlen, code_fs, hdr_fs, cw,
                                    false, 0u, 0u, (GuiColor *)0, 0, (const GuiRect *)0,
                                    (const GuiRect *)0, 0, 0, 0, 0);
        out->hdr_h = hdr_h;
        out->has_copy = true;
        out->copy_x2_rel = (int16_t)(cw - 7);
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
        int16_t tw = (cw > 2) ? dv_clamp_i16((int32_t)cw - 2) : 4;
        DvWalkRes wr = egui__dv_table_walk(ctx, DV_WALK_MEASURE, b->text, tlen, fs, cw, 0u, false,
                                     false, 0u, 0u, 0u, (GuiColor *)0, 0,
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
        int16_t tw = (int16_t)(cw - indent - 6);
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
        int16_t tw = (int16_t)(cw - indent);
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
            int16_t tw = (int16_t)(cw - pad * 2);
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
        out->has_text = false;
        out->total_h = 12;
        break;
    }
    case EGUI_DOC_IMAGE: {
        int16_t pad = EGUI_DESKTOP ? 8 : 6;
        int16_t iw = (int16_t)(cw - pad * 2);
        if (iw < 16) iw = 16;
        int16_t disp_w = 0, disp_h = 0;
        if (b->image && b->image->pixels && b->image->w > 0 && b->image->h > 0) {
            if ((int32_t)b->image->w <= (int32_t)iw) {
                disp_w = (int16_t)b->image->w;
                disp_h = (int16_t)b->image->h;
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
        DvWalkRes wr = egui__dv_walk_block_text(ctx, s, b, DV_WALK_MEASURE, b->text, tlen, fs,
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
        int16_t rx2 = (int16_t)(cw - (is_card ? pad : 0));
        for (int16_t ai = (int16_t)n_act - 1; ai >= 0; ai--) {
            const GuiDocAction *act = &b->actions[ai];
            const char *lbl = act->label ? act->label : "";
            uint32_t llen = (uint32_t)strlen(lbl);
            int32_t tw = egui__dv_slice_width(ctx, lbl, 0u, llen, afs);
            int32_t bw = tw + (EGUI_DESKTOP ? 18 : 14);
            if (bw < 44) bw = 44;
            if (bw > cw - pad * 2) bw = (cw > pad * 2) ? (cw - pad * 2) : cw;
            int16_t bx2 = rx2;
            int16_t bx1 = dv_clamp_i16((int32_t)bx2 - bw + 1);
            if (bx1 < (is_card ? pad : 0)) bx1 = is_card ? pad : 0;
            out->action_x1_rel[ai] = bx1;
            out->action_x2_rel[ai] = bx2;
            rx2 = dv_clamp_i16((int32_t)bx1 - gap - 1);
        }
        out->action_count = n_act;
        out->action_y1_rel = y_top;
        out->action_y2_rel = y_top + btn_h - 1;
        out->total_h = y_top + btn_h + (is_card ? pad : 2);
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
    DV_HIT_TEXT = 3,
    DV_HIT_ACTION_BTN = 4
} DvHitPart;

static DvHitPart dv_hit_test_point(const GuiCtx *ctx, GuiIdx idx, const GuiDocViewSlot *s,
                                   int16_t x, int16_t y,
                                   uint32_t *out_bi, uint32_t *out_off,
                                   bool *out_is_link, DvLinkInfo *out_link,
                                   uint8_t *out_act_idx)
{
    if (out_is_link) *out_is_link = false;
    if (out_link) memset(out_link, 0, sizeof(*out_link));
    if (out_act_idx) *out_act_idx = 0u;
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
        if (bm.action_count > 0u &&
            (int64_t)y >= sy1 + bm.action_y1_rel && (int64_t)y <= sy1 + bm.action_y2_rel) {
            for (uint8_t ai = 0u; ai < bm.action_count; ai++) {
                if (x >= cx1 + bm.action_x1_rel[ai] && x <= cx1 + bm.action_x2_rel[ai]) {
                    if (out_bi) *out_bi = bi;
                    if (out_off) *out_off = 0u;
                    if (out_act_idx) *out_act_idx = ai;
                    return DV_HIT_ACTION_BTN;
                }
            }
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
                DvWalkRes wr;
                if (b->kind == EGUI_DOC_DIFF) {
                    uint8_t hdr_fs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    wr = egui__dv_diff_walk(ctx, DV_WALK_HIT, b->text, tlen, bm.text_fs, hdr_fs, cw,
                                      false, 0u, 0u, (GuiColor *)0, 0, (const GuiRect *)0,
                                      (const GuiRect *)0, cx1, sy1 + bm.text_y_rel, x, (int64_t)y);
                } else if (b->kind == EGUI_DOC_TABLE) {
                    wr = egui__dv_table_walk(ctx, DV_WALK_HIT, b->text, tlen, bm.text_fs, cw, 0u, false,
                                       false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                       (const GuiRect *)0, (const GuiRect *)0,
                                       cx1, sy1 + bm.text_y_rel, x, (int64_t)y);
                } else {
                    wr = egui__dv_walk_block_text(
                        ctx, s, b, DV_WALK_HIT, b->text, tlen, bm.text_fs, bm.text_w,
                        bm.text_bold, 0u, false, false, 0u, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                        (const GuiRect *)0, (const GuiRect *)0,
                        (int16_t)(cx1 + bm.text_x_rel), sy1 + bm.text_y_rel, x, (int64_t)y);
                }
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
    uint8_t act_idx = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off, &is_link, &li, &act_idx);
    int32_t new_copy = (part == DV_HIT_COPY_BTN) ? (int32_t)bi : -1;
    int32_t new_tool = (part == DV_HIT_TOOL_HEADER) ? (int32_t)bi : -1;
    int32_t new_link_blk = (part == DV_HIT_TEXT && is_link) ? (int32_t)bi : -1;
    uint32_t new_link_s = (new_link_blk >= 0) ? li.link_s : 0u;
    int32_t new_act_blk = (part == DV_HIT_ACTION_BTN) ? (int32_t)bi : -1;
    int8_t new_act_idx = (part == DV_HIT_ACTION_BTN) ? (int8_t)act_idx : -1;
    if (s->hover_copy_block != new_copy || s->hover_tool_block != new_tool ||
        s->hover_link_block != new_link_blk || s->hover_link_s != new_link_s ||
        s->hover_action_block != new_act_blk || s->hover_action_idx != new_act_idx) {
        s->hover_copy_block = new_copy;
        s->hover_tool_block = new_tool;
        s->hover_link_block = new_link_blk;
        s->hover_link_s = new_link_s;
        s->hover_action_block = new_act_blk;
        s->hover_action_idx = new_act_idx;
        egui_invalidate_node(ctx, idx);
    }
}

void egui__docview_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = find_dv(ctx, idx);
    if (!s) return;
    if (s->hover_copy_block != -1 || s->hover_tool_block != -1 ||
        s->hover_link_block != -1 || s->hover_link_s != 0u ||
        s->hover_action_block != -1 || s->hover_action_idx != -1) {
        s->hover_copy_block = -1;
        s->hover_tool_block = -1;
        s->hover_link_block = -1;
        s->hover_link_s = 0u;
        s->hover_action_block = -1;
        s->hover_action_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

GuiCursor egui__docview_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = find_dv_c(ctx, idx);
    if (!s) return EGUI_CURSOR_DEFAULT;
    if (s->hover_copy_block >= 0 || s->hover_tool_block >= 0 ||
        s->hover_link_block >= 0 || s->hover_action_block >= 0) {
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
                                       (bool *)0, (DvLinkInfo *)0, (uint8_t *)0);
    if (part == DV_HIT_COPY_BTN || part == DV_HIT_TOOL_HEADER || part == DV_HIT_ACTION_BTN) {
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
                                       (bool *)0, (DvLinkInfo *)0, (uint8_t *)0);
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
    uint8_t act_idx = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off, &is_link, &li, &act_idx);
    if (part == DV_HIT_ACTION_BTN && s->blocks && bi < s->count &&
        s->blocks[bi].actions && act_idx < s->blocks[bi].action_count) {
        const GuiDocAction *act = &s->blocks[bi].actions[act_idx];
        if (!act->disabled && s->on_block_action) {
            s->on_block_action(idx, bi, s->blocks[bi].id, act->id, ctx->user_data);
        }
    } else if (part == DV_HIT_COPY_BTN && s->blocks && bi < s->count &&
        (s->blocks[bi].kind == EGUI_DOC_CODE || s->blocks[bi].kind == EGUI_DOC_DIFF)) {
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

            bool is_dark = dv_is_dark_color(bg);
            if (b->kind == EGUI_DOC_PARAGRAPH && (b->flags & EGUI_DOC_ROLE_USER) != 0u) {
                egui_draw_rrect(buf, stride, tile, &bclip, cr, card_rad,
                                is_dark ? EGUI_COL(0x16u, 0x23u, 0x3Bu)
                                        : EGUI_COL(0xEFu, 0xF6u, 0xFFu));
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u,
                                       is_dark ? EGUI_COL(0x28u, 0x41u, 0x6Eu)
                                               : EGUI_COL(0xBFu, 0xDBu, 0xFEu));
            }
            if (b->kind == EGUI_DOC_PARAGRAPH && bm.hdr_h > 0 && b->title) {
                uint8_t tfs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                uint16_t ttl_len = dv_title_len(b->title, b->title_len);
                int64_t ty64 = sy1_64 + ((b->flags & EGUI_DOC_ROLE_USER) ? (EGUI_DESKTOP ? 8 : 6) : 0);
                if (ty64 + 16 >= bclip.y1 && ty64 <= bclip.y2) {
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + bm.text_x_rel), dv_clamp_i16(ty64),
                                   b->title, ttl_len, tfs, fg_muted, true);
                }
            } else if (b->kind == EGUI_DOC_HEADING) {
                uint8_t lvl = (uint8_t)(b->flags & EGUI_DOC_HEADING_MASK);
                if (lvl <= 1u && sy2_64 - 2 >= bclip.y1 && sy2_64 - 2 <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(sy2_64 - 2), cx2, dv_clamp_i16(sy2_64 - 2) };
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
                    GuiRect hr = { cx1, dv_clamp_i16(sy1_64), cx2, dv_clamp_i16(hdr_y2) };
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad, code_hdr);
                    uint8_t hdr_fs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    const char *lang = b->title ? b->title : "code";
                    uint16_t lang_len = b->title ? dv_title_len(b->title, b->title_len) : 4u;
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + 8), dv_clamp_i16(sy1_64 + 4),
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
                    GuiRect hr = { cx1, dv_clamp_i16(sy1_64), cx2, dv_clamp_i16(hdr_y2) };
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
                    int32_t ttl_max = (int32_t)copy_x1 - ((int32_t)cx1 + 8) - stat_w - 10;
                    int32_t ttl_w = egui__dv_slice_width(ctx, ttl, 0u, ttl_len, hdr_fs);
                    bool show_stats = (ttl_max >= 20 && ttl_w <= ttl_max);
                    int16_t ttl_lim = show_stats ? dv_clamp_i16((int64_t)copy_x1 - stat_w - 10)
                                                 : dv_clamp_i16((int64_t)copy_x1 - 6);
                    if (ttl_lim > cx1 + 8) {
                        GuiRect tclip = { (int16_t)(cx1 + 8), dv_clamp_i16(sy1_64),
                                          ttl_lim, dv_clamp_i16(hdr_y2) };
                        GuiRect tclip_i;
                        if (egui__rect_intersect(bclip, tclip, &tclip_i)) {
                            egui__dv_paint_slice(ctx, buf, stride, tile, &tclip_i,
                                           (int16_t)(cx1 + 8), dv_clamp_i16(sy1_64 + 4),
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
                GuiRect dbox = { dv_clamp_i16((int64_t)cx1 + 1),
                                 dv_clamp_i16(hdr_y2 + 1),
                                 dv_clamp_i16((int64_t)cx2 - 1),
                                 dv_clamp_i16(sy2_64 - 1) };
                GuiRect dclip;
                if (dbox.x2 >= dbox.x1 && dbox.y2 >= dbox.y1 &&
                    egui__rect_intersect(bclip, dbox, &dclip)) {
                    (void)egui__dv_diff_walk(ctx, DV_WALK_PAINT, b->text, tlen, bm.text_fs, hdr_fs, cw,
                                       blk_sel, sa, se, buf, stride, tile, &dclip,
                                       cx1, sy1_64 + bm.text_y_rel, 0, 0);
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
                GuiRect tbox = { dv_clamp_i16((int64_t)cx1 + 1),
                                 dv_clamp_i16(sy1_64 + 1),
                                 dv_clamp_i16((int64_t)cx2 - 1),
                                 dv_clamp_i16(sy2_64 - 1) };
                GuiRect tclip_i;
                if (tbox.x2 >= tbox.x1 && tbox.y2 >= tbox.y1 &&
                    egui__rect_intersect(bclip, tbox, &tclip_i)) {
                    (void)egui__dv_table_walk(ctx, DV_WALK_PAINT, b->text, tlen, bm.text_fs, cw,
                                        fg_main, is_dark, blk_sel, sa, se, tbl_sel_bg,
                                        buf, stride, tile, &tclip_i, cx1, sy1_64 + bm.text_y_rel,
                                        0, 0);
                }
                egui_draw_rrect_border(buf, stride, tile, &bclip, cr, card_rad, 1u, tbl_bd);
            } else if (b->kind == EGUI_DOC_QUOTE) {
                egui_draw_rect(buf, stride, tile, &bclip, cr,
                               is_dark ? EGUI_COL(0x14u, 0x1Cu, 0x2Bu)
                                       : EGUI_COL(0xF8u, 0xFAu, 0xFCu));
                GuiRect bar = { cx1, cr.y1, (int16_t)(cx1 + 2), cr.y2 };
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
                                is_dark ? EGUI_COL(0x11u, 0x18u, 0x26u)
                                        : EGUI_COL(0xF8u, 0xFAu, 0xFCu));
                int64_t hdr_y2 = sy1_64 + bm.hdr_h - 1;
                if (hdr_y2 >= bclip.y1 && sy1_64 <= bclip.y2) {
                    GuiRect hr = { cx1, dv_clamp_i16(sy1_64), cx2, dv_clamp_i16(hdr_y2) };
                    GuiColor hdr_bg = is_dark
                        ? (hov_tool ? EGUI_COL(0x22u, 0x30u, 0x49u) : EGUI_COL(0x18u, 0x22u, 0x34u))
                        : (hov_tool ? EGUI_COL(0xE2u, 0xE8u, 0xF0u) : EGUI_COL(0xF1u, 0xF5u, 0xF9u));
                    egui_draw_rrect(buf, stride, tile, &bclip, hr, card_rad, hdr_bg);
                    const char *chev = bm.collapsed ? ">" : "v";
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + 8), dv_clamp_i16(sy1_64 + 5),
                                   chev, 1u, base_fs, fg_muted, true);
                    const char *tname = b->title ? b->title : "Tool Call";
                    uint16_t tnl = b->title ? dv_title_len(b->title, b->title_len) : 9u;
                    egui__dv_paint_slice(ctx, buf, stride, tile, &bclip,
                                   (int16_t)(cx1 + 22), dv_clamp_i16(sy1_64 + 5),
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
                        GuiRect bdg = { (int16_t)(cx2 - 44), dv_clamp_i16(sy1_64 + 4),
                                        (int16_t)(cx2 - 8), dv_clamp_i16(hdr_y2 - 4) };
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
                    int16_t ix = (int16_t)(cx1 + bm.img_x_rel);
                    int16_t iy = dv_clamp_i16(sy1_64 + bm.img_y_rel);
                    if (bm.img_w == (int16_t)b->image->w && bm.img_h == (int16_t)b->image->h) {
                        egui_draw_image(buf, stride, tile, &bclip, ix, iy, b->image, fg_main);
                    } else {
                        /* Nearest-neighbor downscale when image exceeds card width. */
                        GuiRect img_r = { ix, iy,
                                          dv_clamp_i16((int32_t)ix + bm.img_w - 1),
                                          dv_clamp_i16((int32_t)iy + bm.img_h - 1) };
                        GuiRect ic;
                        if (egui__rect_intersect(img_r, bclip, &ic) &&
                            egui__rect_intersect(ic, *tile, &ic)) {
                            for (int16_t py = ic.y1; py <= ic.y2; py++) {
                                uint32_t sy_src = (uint32_t)(((int32_t)(py - iy) * (int32_t)b->image->h) /
                                                             (int32_t)bm.img_h);
                                if (sy_src >= b->image->h) sy_src = b->image->h - 1u;
                                GuiColor *drow = buf + (py - tile->y1) * (int32_t)stride + (ic.x1 - tile->x1);
                                for (int16_t px = ic.x1; px <= ic.x2; px++) {
                                    uint32_t sx_src = (uint32_t)(((int32_t)(px - ix) * (int32_t)b->image->w) /
                                                                 (int32_t)bm.img_w);
                                    if (sx_src >= b->image->w) sx_src = b->image->w - 1u;
                                    uint32_t soff = sy_src * b->image->w + sx_src;
                                    if (b->image->format == EGUI_IMG_ARGB8888) {
                                        uint32_t argb = ((const uint32_t *)b->image->pixels)[soff];
                                        if ((argb >> 24) >= 128u) {
#if EGUI_COLOR_DEPTH == 32
                                            drow[px - ic.x1] = (GuiColor)argb;
#else
                                            drow[px - ic.x1] = (GuiColor)(((argb >> 8) & 0xF800u) |
                                                                          ((argb >> 5) & 0x07E0u) |
                                                                          ((argb >> 3) & 0x001Fu));
#endif
                                        }
                                    } else if (b->image->format == EGUI_IMG_RGB565) {
                                        uint16_t p16 = ((const uint16_t *)b->image->pixels)[soff];
#if EGUI_COLOR_DEPTH == 32
                                        uint32_t r = ((uint32_t)(p16 >> 11) * 255u) / 31u;
                                        uint32_t g = ((uint32_t)((p16 >> 5) & 0x3Fu) * 255u) / 63u;
                                        uint32_t bl = ((uint32_t)(p16 & 0x1Fu) * 255u) / 31u;
                                        drow[px - ic.x1] = (GuiColor)(0xFF000000u | (r << 16) | (g << 8) | bl);
#else
                                        drow[px - ic.x1] = (GuiColor)p16;
#endif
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
                                         (int16_t)(cx1 + bm.img_x_rel), dv_clamp_i16(cy),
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

void egui_docview_set_on_block_action(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_block_action)(GuiIdx node, uint32_t block_idx,
                                                              uint32_t block_id, uint32_t action_id,
                                                              void *user))
{
    GuiDocViewSlot *s = ensure_dv(ctx, idx);
    if (s) s->on_block_action = on_block_action;
}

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
#if EGUI_DESKTOP
    s->target_scroll_y = scroll_y;
#endif
    s->sticky_bottom = (max_s <= 0 || scroll_y >= max_s - 4);
    egui_invalidate_node(ctx, idx);
}

#if EGUI_DESKTOP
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
        (void)egui_anim_start(ctx, idx, 0xD001u, s->scroll_y, scroll_y, 140u,
                              EGUI_EASE_OUT_QUAD, dv_smooth_step, NULL);
        return;
    }
#endif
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

        if (egui__dv_use_inline_md(s, b) && egui__dv_has_md_special(b->text, tlen)) {
            DvCopyEmitCtx cc;
            cc.text = b->text;
            cc.sel_a = a;
            cc.sel_b = z;
            cc.out = out;
            cc.written = written;
            cc.avail = avail;
            cc.full = false;
            egui__dv_md_scan_range(b->text, 0u, tlen, 0u, (const DvLinkInfo *)0, 0u,
                             dv_copy_emit_run, &cc);
            written = cc.written;
            if (cc.full) break;
        } else if ((b->kind == EGUI_DOC_TOOL_CALL || (b->flags & EGUI_DOC_ANSI) != 0u) &&
                   ((b->flags & EGUI_DOC_ANSI) != 0u ||
                    (b->text && tlen > 0u && memchr(b->text, '\x1b', tlen) != NULL))) {
            written += egui__dv_ansi_copy_clean(b->text, a, z, out + written, avail - written);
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

#else
typedef int egui_disabled_tu_docview_t;
#endif /* EGUI_USE_DOCVIEW */
