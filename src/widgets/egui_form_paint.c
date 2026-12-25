/*
 * egui_form_paint.c - form and data-view painters (select, select popup,
 *                     tabs, spinbox, list).
 */
#include "core/egui_internal.h"

static const GuiRangeSlot *find_draw_range(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (const GuiRangeSlot *)0;
}

/*
 * find_draw_select - look up the selection slot (value/selection count) that
 * a select-bound node owns, by node index.  Same scan semantics as
 * find_draw_range over ctx->selects; NULL when unbound.
 */
static const GuiSelectSlot *find_draw_select(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (const GuiSelectSlot *)0;
}

#if EGUI_USE_TABS
/*
 * find_draw_tabs - look up the tab strip slot that a tabs node owns, by
 * node index.  Same scan semantics as find_draw_range over ctx->tabs; NULL
 * when the node is not bound to a tab strip.
 */
static const GuiTabsSlot *find_draw_tabs(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (const GuiTabsSlot *)0;
}
#endif


/*
 * paint_select - render a select/combobox node (closed state).
 *
 * ctx, idx: context and the owning node's index (for the selection slot
 *      and the open_select bookkeeping).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: background + border of the full box, then the current label —
 * ss->options[ss->selected] when a selection slot is bound, otherwise
 * n->text — left-aligned in the content box (right edge reserved 18 px for
 * the chevron).  The chevron is two 2 px segments forming a "v" (closed) or
 * a "^" (open, when ctx->open_select == idx), centered on the right edge.
 */
void egui__select_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui__paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) egui__paint_border(buf, stride, clip, &nb, st, tile);

    const GuiSelectSlot *ss = find_draw_select(ctx, idx);
    const char *label = n->text;
    if (ss && ss->options && ss->selected < ss->count) label = ss->options[ss->selected];

    int16_t inset = (int16_t)(st->pad + st->border_w);
    if (label && label[0]) {
        GuiRect tb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset - 18),
                       (int16_t)(n->y + n->h - 1 - inset) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, label,
                               st->font_size, st->text_color, TEXT_ALIGN_LEFT);
    }

    int16_t cx = (int16_t)(n->x + n->w - 1 - inset - 6);
    int16_t cy = (int16_t)(n->y + n->h / 2);
    if (ctx->open_select == idx) {
        egui__draw_seg_2px(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy + 2), cx,
                     (int16_t)(cy - 2), st->text_color);
        egui__draw_seg_2px(buf, stride, tile, clip, cx, (int16_t)(cy - 2), (int16_t)(cx + 4),
                     (int16_t)(cy + 2), st->text_color);
    } else {
        egui__draw_seg_2px(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy - 2), cx,
                     (int16_t)(cy + 2), st->text_color);
        egui__draw_seg_2px(buf, stride, tile, clip, cx, (int16_t)(cy + 2), (int16_t)(cx + 4),
                     (int16_t)(cy - 2), st->text_color);
    }
}

/*
 * paint_select_popup - render the open dropdown list of a select node.
 *
 * ctx, idx: context and the owning node index; egui_select_popup_rect
 *      computes the popup's global rect pr and per-row height ih (returns
 *      false when the popup is closed for this idx).
 * tile: tile being rendered; pclip is the intersection of pr and the tile,
 *      which bounds every write.
 *
 * The popup frame: rounded box (radius 8 default), white bg (a semi-opaque
 * 32-bit bg is forced opaque, alpha 255, so the list is readable over any
 * background), 1 px grey edge.  Each row is 4 px inset; the hovered row
 * (ctx->select_hover_item) and the selected row (ss->selected) get a
 * rounded highlight (light-blue / blue respectively, semi-transparent on
 * 32-bit).  Row labels are painted via egui_paint_str_in_rect.
 */
void egui__select_popup_paint(const GuiCtx *ctx, GuiIdx idx, GuiRect tile,
                               GuiColor *buf, int16_t stride)
{
    GuiRect pr;
    int16_t ih = 0;
    if (!egui_select_popup_rect(ctx, idx, &pr, &ih)) return;
    GuiRect pclip;
    if (!egui__rect_intersect(pr, tile, &pclip)) return;
    const GuiSelectSlot *ss = find_draw_select(ctx, idx);
    if (!ss || !ss->options || ss->count == 0) return;

    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    GuiColor bg = st.has_bg ? st.bg_color : EGUI_COLOR_WHITE;
#if EGUI_COLOR_DEPTH == 32
    if (((bg >> 24) & 0xFFu) < 240u) bg |= 0xFF000000u;
#endif
    GuiColor edge = st.border_w ? st.border_color
                                : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x8C71u);
    int16_t rad = st.radius ? st.radius : 8;
    egui__draw_box_with_border(buf, stride, &tile, &pclip, pr, rad, bg, true, 1, edge);

    int16_t inset = (int16_t)(st.pad > 0 ? st.pad : 8);
    GuiColor hi_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor sel_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x402563EBu : 0xAD5Fu);

    uint16_t vis = egui__select_popup_vis_count(ctx, idx, pr, ih);
    bool has_sb = (vis > 0u && ss->count > vis);
    uint16_t sc = ctx->select_scroll;
    if (vis > 0u && ss->count > vis && sc > (uint16_t)(ss->count - vis)) {
        sc = (uint16_t)(ss->count - vis);
    } else if (ss->count <= vis) {
        sc = 0u;
    }
    int16_t right_pad = has_sb ? 8 : 4;

    for (uint16_t r = 0u; r < vis; r++) {
        uint16_t i = (uint16_t)(sc + r);
        if (i >= ss->count) break;
        int16_t ry1 = (int16_t)(pr.y1 + 4 + (int32_t)r * ih);
        int16_t ry2 = (int16_t)(ry1 + ih - 1);
        GuiRect row = { (int16_t)(pr.x1 + 4), ry1, (int16_t)(pr.x2 - right_pad), ry2 };
        GuiRect rclip;
        if (!egui__rect_intersect(row, pclip, &rclip)) continue;
        if ((int16_t)i == ctx->select_hover_item || i == ss->selected) {
            GuiColor hc = (i == ss->selected) ? sel_c : hi_c;
            egui__draw_box_with_border(buf, stride, &tile, &rclip, row, 4, hc, true, 0, hc);
        }
        GuiRect tb = { (int16_t)(row.x1 + inset), row.y1, (int16_t)(row.x2 - inset), row.y2 };
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, tb, ss->options[i],
                               st.font_size, st.text_color, TEXT_ALIGN_LEFT);
    }
    if (has_sb) {
        int16_t tr_x1 = (int16_t)(pr.x2 - 5);
        int16_t tr_y1 = (int16_t)(pr.y1 + 4);
        int16_t tr_y2 = (int16_t)(pr.y2 - 4);
        int32_t tr_h = (int32_t)tr_y2 - tr_y1 + 1;
        if (tr_h > 8) {
            int32_t th_h = (tr_h * (int32_t)vis) / (int32_t)ss->count;
            if (th_h < 8) th_h = 8;
            int32_t max_sc = (int32_t)(ss->count - vis);
            int32_t th_y1 = tr_y1 + ((tr_h - th_h) * (int32_t)sc) / max_sc;
            GuiRect thumb = { tr_x1, (int16_t)th_y1, (int16_t)(tr_x1 + 2),
                              (int16_t)(th_y1 + th_h - 1) };
            GuiColor sb_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x8C71u);
            egui_draw_rect(buf, stride, &tile, &pclip, thumb, sb_c);
        }
    }
}


/*
 * i16_to_str - format an int16 into a NUL-terminated buffer, no stdio.
 *
 * val: value to format (full int16 range).
 * suffix: appended after the digits, or NULL for none.
 * out: destination; cap: its capacity in bytes.  When cap is too small the
 *      output is truncated to cap-1 chars + NUL (the suffix drops off
 *      first; the number keeps as many trailing digits as fit).
 *
 * Digits are generated backwards into a 16-byte scratch buffer (more than
 * enough for INT16_MIN + sign), then copied forward with the '-' prepended
 * when negative.
 */
static void i16_to_str(int16_t val, const char *suffix, char *out, uint16_t cap)
{
    if (!out || cap == 0) return;
    char tmp[16];
    uint16_t n = 0;
    uint32_t mag;
    bool neg = (val < 0);
    if (neg) mag = (uint32_t)(-(int32_t)val);
    else mag = (uint32_t)val;
    do {
        tmp[n++] = (char)('0' + (mag % 10u));
        mag /= 10u;
    } while (mag > 0u && n < sizeof(tmp));
    uint16_t pos = 0;
    if (neg && pos + 1u < cap) out[pos++] = '-';
    while (n > 0u && pos + 1u < cap) out[pos++] = tmp[--n];
    if (suffix) {
        for (uint16_t i = 0; suffix[i] && pos + 1u < cap; i++) out[pos++] = suffix[i];
    }
    out[pos] = '\0';
}

#if EGUI_USE_TABS
/*
 * paint_tabs - render a tab strip node: frame, tab pills, close buttons,
 * and the prev/next scroll arrows for an overflowing strip.
 *
 * ctx, idx: context and the owning node index (tab strip slot lookup).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Frame: light rounded box (default 0xFFF1F5F9/0xEF7D), bottom hairline
 * when borderless.  Each tab pill (egui_tabs_item_rect) is rounded and
 * colored by state: active = white bg + accent, hovered = grey highlight,
 * otherwise transparent.  A closable tab shows an "x" (two crossed 2 px
 * segments) on its right; the close button hot area is from the same
 * rect call (close_r) and highlights red-ish on hover.  When the strip
 * overflows, the prev/next arrows (egui_tabs_scroll_info) are painted in
 * the 2 px segment style.
 */
void egui__tabs_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                      const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color
                             : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF1F5F9u : 0xEF7Du);
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    int16_t rad = st->radius ? st->radius : 8;
    egui__draw_box_with_border(buf, stride, tile, clip, nb, rad, bg, true, st->border_w, edge);

    if (st->border_w == 0) {
        GuiRect line_r = { nb.x1, nb.y2, nb.x2, nb.y2 };
        GuiRect lclip;
        if (egui__rect_intersect(line_r, *clip, &lclip)) {
            egui__draw_box_with_border(buf, stride, tile, &lclip, line_r, 0, edge, true, 0, edge);
        }
    }

    const GuiTabsSlot *ts = find_draw_tabs(ctx, idx);
    if (!ts || ts->count == 0) return;

    GuiRect vp, prev_r, next_r;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, &prev_r, &next_r, &max_s)) return;
    GuiRect vclip;
    bool vp_vis = egui__rect_intersect(vp, *clip, &vclip);

    GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x231Du);
    GuiColor act_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFFFFFFFu : 0xFFFFu);
    GuiColor hov_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    GuiColor close_hov = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x33EF4444u : 0xFBB2u);
    GuiColor muted = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x5AEBu);
    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    bool closable = (ts->flags & EGUI_TABS_CLOSABLE) != 0u;

    if (vp_vis) {
        for (uint16_t i = 0; i < ts->count; i++) {
            GuiRect seg, close_r;
            if (!egui_tabs_item_rect(ctx, idx, i, &seg, &close_r)) continue;
            GuiRect sclip;
            if (!egui__rect_intersect(seg, vclip, &sclip)) continue;

            bool is_act = (i == ts->active);
            bool is_hov = ((int16_t)i == ts->hover_tab && (n->state & ST_HOVERED) != 0);
            if (is_act) {
                int16_t srad = (rad > 2) ? (int16_t)(rad - 2) : 0;
                egui__draw_box_with_border(buf, stride, tile, &sclip, seg, srad, act_bg, true, 0, act_bg);
                GuiRect bar;
                if (is_vert) {
                    bar = (GuiRect) { (int16_t)(seg.x1 + 2), (int16_t)(seg.y1 + 4),
                                      (int16_t)(seg.x1 + 4), (int16_t)(seg.y2 - 4) };
                } else {
                    bar = (GuiRect) { (int16_t)(seg.x1 + 4), (int16_t)(seg.y2 - 2),
                                      (int16_t)(seg.x2 - 4), seg.y2 };
                }
                if (bar.x1 <= bar.x2 && bar.y1 <= bar.y2) {
                    GuiRect bclip;
                    if (egui__rect_intersect(bar, sclip, &bclip)) {
                        egui__draw_box_with_border(buf, stride, tile, &bclip, bar, 1, accent, true, 0,
                                             accent);
                    }
                }
            } else if (is_hov) {
                int16_t srad = (rad > 2) ? (int16_t)(rad - 2) : 0;
                egui__draw_box_with_border(buf, stride, tile, &sclip, seg, srad, hov_bg, true, 0, hov_bg);
            }
            if (ts->labels && ts->labels[i]) {
                GuiColor tc = is_act ? accent : st->text_color;
                GuiRect lr = seg;
                if (is_vert) lr.x1 = (int16_t)(lr.x1 + 8);
                if (closable && close_r.x1 <= close_r.x2) lr.x2 = (int16_t)(close_r.x1 - 3);
                if (lr.x1 <= lr.x2) {
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &sclip, lr, ts->labels[i],
                                           st->font_size, tc,
                                           is_vert ? TEXT_ALIGN_LEFT : TEXT_ALIGN_CENTER);
                }
            }
            if (closable && close_r.x1 <= close_r.x2) {
                GuiRect cclip;
                if (egui__rect_intersect(close_r, sclip, &cclip)) {
                    bool chov = ((int16_t)i == ts->hover_close && (n->state & ST_HOVERED) != 0);
                    if (chov) {
                        egui__draw_box_with_border(buf, stride, tile, &cclip, close_r, 3, close_hov,
                                             true, 0, close_hov);
                    }
                    int16_t cx1 = (int16_t)(close_r.x1 + 3);
                    int16_t cy1 = (int16_t)(close_r.y1 + 3);
                    int16_t cx2 = (int16_t)(close_r.x2 - 3);
                    int16_t cy2 = (int16_t)(close_r.y2 - 3);
                    GuiColor xc = chov ? accent : muted;
                    if (cx1 < cx2 && cy1 < cy2) {
                        egui_draw_line(buf, stride, tile, &cclip, cx1, cy1, cx2, cy2, 1, xc);
                        egui_draw_line(buf, stride, tile, &cclip, cx1, cy2, cx2, cy1, 1, xc);
                    }
                }
            }
        }
    }
    if (max_s > 0) {
        GuiColor abg = hov_bg;
        GuiColor afg = st->text_color;
        if (prev_r.x1 <= prev_r.x2) {
            GuiRect pclip;
            if (egui__rect_intersect(prev_r, *clip, &pclip)) {
                egui__draw_box_with_border(buf, stride, tile, &pclip, prev_r, 4, abg, true, 0, abg);
                egui_paint_str_in_rect(ctx, buf, stride, tile, &pclip, prev_r,
                                       is_vert ? "^" : "<", st->font_size, afg, TEXT_ALIGN_CENTER);
            }
        }
        if (next_r.x1 <= next_r.x2) {
            GuiRect nclip;
            if (egui__rect_intersect(next_r, *clip, &nclip)) {
                egui__draw_box_with_border(buf, stride, tile, &nclip, next_r, 4, abg, true, 0, abg);
                egui_paint_str_in_rect(ctx, buf, stride, tile, &nclip, next_r,
                                       is_vert ? "v" : ">", st->font_size, afg, TEXT_ALIGN_CENTER);
            }
        }
    }
    if (n->state & ST_FOCUSED) {
        GuiColor fc = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0284C7u : 0x0439u);
        egui__draw_box_with_border(buf, stride, tile, clip, nb, rad, fc, false, 2, fc);
    }
}
#endif /* EGUI_USE_TABS */

/*
 * paint_spinbox - render a stepper node: value text flanked by -/+ buttons.
 *
 * ctx, idx: context and the owning node index (range slot for the value).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: white rounded box (r=6 default, 1 px grey edge when borderless).
 * Two equal square buttons (width = inner height, clamped 20..32 and to a
 * third of the width) sit on the left and right edges; the center shows
 * the value via i16_to_str (n->text acts as a suffix, e.g. "%").  The
 * left button carries a minus glyph (a 2 px horizontal bar), the right a
 * plus glyph (horizontal + vertical bars); glyphs dim to the muted color
 * when the value is at min/max.  Button colors come from ST_HOVERED/
 * ST_PRESSED + ctx->spin_hover_part/spin_press_part (-1 left, +1 right).
 * 1 px separator hairlines frame the value column.
 */
void egui__spinbox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    int16_t bw = st->border_w ? (int16_t)st->border_w : 1;
    int16_t rad = st->radius ? st->radius : 6;
    egui__draw_box_with_border(buf, stride, tile, clip, nb, rad, bg, true, bw, edge);

    int16_t ix1 = (int16_t)(nb.x1 + bw);
    int16_t iy1 = (int16_t)(nb.y1 + bw);
    int16_t ix2 = (int16_t)(nb.x2 - bw);
    int16_t iy2 = (int16_t)(nb.y2 - bw);
    int16_t iw = (int16_t)(ix2 - ix1 + 1);
    int16_t ih = (int16_t)(iy2 - iy1 + 1);
    if (iw <= 12 || ih <= 6) return;

    int16_t btn_w = ih;
    if (btn_w < 20) btn_w = 20;
    if (btn_w > 32) btn_w = 32;
    if (btn_w > iw / 3) btn_w = (int16_t)(iw / 3);

    GuiRect left_r = { ix1, iy1, (int16_t)(ix1 + btn_w - 1), iy2 };
    GuiRect right_r = { (int16_t)(ix2 - btn_w + 1), iy1, ix2, iy2 };
    GuiRect mid_r = { (int16_t)(left_r.x2 + 1), iy1, (int16_t)(right_r.x1 - 1), iy2 };

    const GuiRangeSlot *rs = find_draw_range(ctx, idx);
    int16_t val = rs ? rs->value : 0;
    bool at_min = rs && (val <= rs->min_val);
    bool at_max = rs && (val >= rs->max_val);

    GuiColor btn_hov = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE0F2FEu : 0xE73Fu);
    GuiColor btn_prs = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFBAE6FDu : 0xAEFFu);
    GuiColor btn_def = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF8FAFCu : 0xF7BEu);

    bool hov_here = ((n->state & ST_HOVERED) != 0);
    bool prs_here = ((n->state & ST_PRESSED) != 0);
    GuiColor lc = (prs_here && ctx->spin_press_part < 0) ? btn_prs
                  : ((hov_here && ctx->spin_hover_part < 0) ? btn_hov : btn_def);
    GuiColor rc = (prs_here && ctx->spin_press_part > 0) ? btn_prs
                  : ((hov_here && ctx->spin_hover_part > 0) ? btn_hov : btn_def);

    GuiRect lclip, rclip;
    if (egui__rect_intersect(left_r, *clip, &lclip)) {
        egui__draw_box_with_border(buf, stride, tile, &lclip, left_r, 0, lc, true, 0, lc);
    }
    if (egui__rect_intersect(right_r, *clip, &rclip)) {
        egui__draw_box_with_border(buf, stride, tile, &rclip, right_r, 0, rc, true, 0, rc);
    }

    GuiColor sep_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    for (int16_t y = iy1; y <= iy2; y++) {
        egui__put_px_clipped(buf, stride, tile, clip, left_r.x2, y, sep_c);
        egui__put_px_clipped(buf, stride, tile, clip, right_r.x1, y, sep_c);
    }

    GuiColor dim_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x94B2u);
    GuiColor mc = at_min ? dim_c : st->text_color;
    GuiColor pc = at_max ? dim_c : st->text_color;
    int16_t lcx = (int16_t)((left_r.x1 + left_r.x2) / 2);
    int16_t rcx = (int16_t)((right_r.x1 + right_r.x2) / 2);
    int16_t cy = (int16_t)((iy1 + iy2) / 2);
    egui__draw_seg_2px(buf, stride, tile, clip, (int16_t)(lcx - 4), cy, (int16_t)(lcx + 4), cy, mc);
    egui__draw_seg_2px(buf, stride, tile, clip, (int16_t)(rcx - 4), cy, (int16_t)(rcx + 4), cy, pc);
    for (int16_t dy = -4; dy <= 4; dy++) {
        egui__put_px_clipped(buf, stride, tile, clip, rcx, (int16_t)(cy + dy), pc);
        egui__put_px_clipped(buf, stride, tile, clip, (int16_t)(rcx + 1), (int16_t)(cy + dy), pc);
    }

    char vbuf[24];
    i16_to_str(val, n->text, vbuf, (uint16_t)sizeof(vbuf));
    if (mid_r.x1 <= mid_r.x2) {
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, mid_r, vbuf,
                               st->font_size, st->text_color, TEXT_ALIGN_CENTER);
    }
}

#if EGUI_USE_LIST
/*
 * find_draw_list - look up the list-view slot that a list node owns, by
 * node index.  Same scan semantics as find_draw_range over ctx->lists;
 * NULL when the node is not a bound list.
 */
static const GuiListSlot *find_draw_list(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (const GuiListSlot *)0;
}

/*
 * paint_list - render a list-view node: frame, columns, and visible rows.
 *
 * ctx, idx: context and the owning node index (list slot lookup).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: a white rounded frame (1 px grey edge when borderless) with an
 * optional 8 px vertical scrollbar gutter on the right when the content
 * overflows (egui_list_viewport gives the scrolled body rect + max_scroll).
 * Column x/widths come from egui_list_col_rects (max EGUI_LIST_MAX_COLS).
 * Rows inside the visible viewport are painted via find_draw_list's
 * data provider (row height from egui_list_row_height): the selected row
 * gets a blue highlight, the hovered row a grey one, and each cell's text
 * is clipped to its column box.
 */
void egui__list_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                      const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    int16_t bw = st->border_w ? (int16_t)st->border_w : 1;
    egui__draw_box_with_border(buf, stride, tile, clip, nb, st->radius, bg, true, bw, edge);

    const GuiListSlot *ls = find_draw_list(ctx, idx);
    GuiRect body;
    int32_t max_scroll = 0;
    if (!ls || !egui_list_viewport(ctx, idx, &body, &max_scroll)) return;

    int16_t sb_w = (max_scroll > 0) ? 8 : 0;
    int16_t avail_w = (int16_t)((body.x2 - body.x1 + 1) - sb_w);
    if (avail_w <= 4) return;

    int16_t col_x[EGUI_LIST_MAX_COLS];
    int16_t col_w[EGUI_LIST_MAX_COLS];
    uint8_t cols = egui_list_col_rects(ctx, idx, col_x, col_w);
    if (cols == 0u) return;

    int16_t inset = (int16_t)(st->pad + st->border_w);
    if (ls->headers && ls->header_height > 0) {
        GuiRect hbox = { body.x1, (int16_t)(n->y + inset), body.x2,
                         (int16_t)(body.y1 - 1) };
        GuiRect hclip;
        if (egui__rect_intersect(hbox, *clip, &hclip)) {
            GuiColor hbg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF1F5F9u : 0xEF7Du);
            GuiColor hline = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
            GuiColor hfg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF475569u : 0x5AEBu);
            GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
            egui_draw_rect(buf, stride, tile, &hclip, hbox, hbg);
            GuiRect div_r = { hbox.x1, hbox.y2, hbox.x2, hbox.y2 };
            egui_draw_rect(buf, stride, tile, &hclip, div_r, hline);
            for (uint8_t c = 0u; c < cols; c++) {
                bool sorted = (ls->sort_col == (int8_t)c && ls->sort_dir != (uint8_t)EGUI_SORT_NONE);
                int16_t right_pad = (sorted && col_w[c] >= 22) ? 18 : 7;
                if (ls->headers[c] && col_w[c] > (int16_t)(right_pad + 6)) {
                    int32_t tx1 = (int32_t)col_x[c] + 6;
                    int32_t tx2 = (int32_t)col_x[c] + col_w[c] - right_pad;
                    if (tx1 <= hclip.x2 && tx2 >= hclip.x1) {
                        GuiRect tr = { egui__clamp_i16(tx1), hbox.y1,
                                       egui__clamp_i16(tx2),
                                       (int16_t)(hbox.y2 - 1) };
                        GuiRect tclip;
                        if (egui__rect_intersect(tr, hclip, &tclip)) {
                            egui_paint_str_in_rect(ctx, buf, stride, tile, &tclip, tr, ls->headers[c],
                                                   st->font_size, hfg, TEXT_ALIGN_LEFT);
                        }
                    }
                }
                if (sorted && col_w[c] >= 22) {
                    int32_t ix32 = (int32_t)col_x[c] + col_w[c] - 10;
                    if (ix32 >= hclip.x1 - 4 && ix32 <= hclip.x2 + 4) {
                        int16_t ix = (int16_t)ix32;
                        int16_t iy = (int16_t)((hbox.y1 + hbox.y2) / 2);
                        for (int16_t row = 0; row < 4; row++) {
                            int16_t hw = (ls->sort_dir == (uint8_t)EGUI_SORT_ASC)
                                             ? row
                                             : (int16_t)(3 - row);
                            GuiRect sr = { (int16_t)(ix - hw), (int16_t)(iy - 1 + row),
                                           (int16_t)(ix + hw), (int16_t)(iy - 1 + row) };
                            egui_draw_rect(buf, stride, tile, &hclip, sr, accent);
                        }
                    }
                }
                if (c + 1u < cols && col_w[c] > 0) {
                    bool hot_div = ((ctx->hovered_node == idx && ctx->list_hover_div == (int8_t)c) ||
                                    (ctx->list_resize_node == idx &&
                                     ctx->list_resize_col == (int8_t)c));
                    int32_t dx32 = (int32_t)col_x[c] + col_w[c] - 1;
                    if (dx32 >= hbox.x1 && dx32 <= hbox.x2 && hbox.y2 - hbox.y1 >= 8) {
                        int16_t dx = (int16_t)dx32;
                        GuiRect cdiv = { dx, (int16_t)(hbox.y1 + 4), dx, (int16_t)(hbox.y2 - 4) };
                        egui_draw_rect(buf, stride, tile, &hclip, cdiv, hot_div ? accent : hline);
                    }
                }
            }
        }
    }

    GuiRect bclip;
    if (egui__rect_intersect(body, *clip, &bclip) && ls->row_count > 0u && ls->row_height > 0) {
        int32_t eff_scroll = ls->scroll_y;
        if (eff_scroll < 0) eff_scroll = 0;
        if (eff_scroll > max_scroll) eff_scroll = max_scroll;
        int16_t rh = ls->row_height;
        int64_t r0 = ((int64_t)bclip.y1 - body.y1 + eff_scroll) / rh;
        int64_t r1 = ((int64_t)bclip.y2 - body.y1 + eff_scroll) / rh;
        if (r0 < 0) r0 = 0;
        if (r1 >= (int64_t)ls->row_count) r1 = (int64_t)ls->row_count - 1;

        GuiColor def_fg = (st->text_color != EGUI_COLOR_WHITE)
                              ? st->text_color
                              : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : 0x0000u);
#if EGUI_COLOR_DEPTH == 16
        bool dark_bg = st->has_bg &&
                       ((((uint32_t)(bg >> 11) & 0x1Fu) * 8u +
                         ((uint32_t)(bg >> 5) & 0x3Fu) * 4u +
                         ((uint32_t)bg & 0x1Fu) * 8u) < 300u);
        GuiColor sel_bg = dark_bg ? EGUI_COL(0x1D, 0x35, 0x62) : (GuiColor)0xD6BFu;
        GuiColor sel_fg = dark_bg ? EGUI_COL(0x93, 0xC5, 0xFD) : (GuiColor)0x1A7Bu;
        GuiColor hov_bg = dark_bg ? EGUI_COL(0x1E, 0x29, 0x3B) : (GuiColor)0xEF7Du;
        GuiColor row_div = dark_bg
                               ? (st->border_w ? st->border_color : EGUI_COL(0x2E, 0x40, 0x66))
                               : (GuiColor)0xEF7Du;
#else
        GuiColor sel_bg = (GuiColor)0x262563EBu;
        GuiColor sel_fg = (GuiColor)0xFF1D4ED8u;
        GuiColor hov_bg = (GuiColor)0x1464748Bu;
        GuiColor row_div = (GuiColor)0x1864748Bu;
#endif
        char cell_buf[96];

        for (uint32_t row = (uint32_t)r0; (int64_t)row <= r1; row++) {
            int64_t ry1_64 = (int64_t)body.y1 + (int64_t)row * rh - eff_scroll;
            int64_t ry2_64 = ry1_64 + rh - 1;
            GuiRect rbox = { body.x1, (int16_t)ry1_64,
                             (int16_t)(body.x1 + avail_w - 1), (int16_t)ry2_64 };
            GuiRect rclip;
            if (!egui__rect_intersect(rbox, bclip, &rclip)) continue;

            bool is_sel = egui_list_is_row_selected(ctx, idx, row);
            bool is_hov = (!is_sel && (int32_t)row == ls->hover_row);
            if (is_sel) {
                egui_draw_rect(buf, stride, tile, &rclip, rbox, sel_bg);
            } else if (is_hov) {
                egui_draw_rect(buf, stride, tile, &rclip, rbox, hov_bg);
            }
#if EGUI_COLOR_DEPTH == 32
            else if ((row & 1u) != 0u) {
                egui_draw_rect(buf, stride, tile, &rclip, rbox, 0x0864748Bu);
            }
#endif
            if (rbox.y2 >= rclip.y1 && rbox.y2 <= rclip.y2) {
                GuiRect div_r = { rclip.x1, rbox.y2, rclip.x2, rbox.y2 };
                egui_draw_rect(buf, stride, tile, &rclip, div_r, row_div);
            }

            GuiColor row_fg = is_sel ? sel_fg : def_fg;
            for (uint8_t c = 0u; c < cols; c++) {
                if (col_w[c] <= 2) continue;
                int32_t cx2_32 = (int32_t)col_x[c] + col_w[c] - 1;
                if (col_x[c] > rclip.x2 || cx2_32 < rclip.x1) continue;
                GuiRect cell_full = { col_x[c], rbox.y1,
                                      egui__clamp_i16(cx2_32),
                                      (int16_t)(rbox.y2 - 1) };
                GuiRect fclip;
                if (cell_full.x1 <= cell_full.x2 && cell_full.y1 <= cell_full.y2 &&
                    egui__rect_intersect(cell_full, rclip, &fclip) && ls->draw_cell &&
                    ls->draw_cell(ctx, idx, row, c, buf, stride, tile, &fclip, cell_full, is_sel,
                                  ctx->user_data)) {
                    continue;
                }
                if (col_w[c] <= 8 || !ls->get_cell) continue;
                cell_buf[0] = '\0';
                ls->get_cell(idx, row, c, cell_buf, (uint16_t)sizeof(cell_buf), ctx->user_data);
                if (!cell_buf[0]) continue;
                int32_t cr_x1 = (int32_t)col_x[c] + 6;
                int32_t cr_x2 = (int32_t)col_x[c] + col_w[c] - 7;
                GuiRect cr = { egui__clamp_i16(cr_x1), rbox.y1,
                               egui__clamp_i16(cr_x2), (int16_t)(rbox.y2 - 1) };
                GuiRect cclip;
                if (cr.x1 <= cr.x2 && egui__rect_intersect(cr, rclip, &cclip)) {
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &cclip, cr, cell_buf,
                                           st->font_size, row_fg, TEXT_ALIGN_LEFT);
                }
            }
        }
    }

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
        egui__paint_scrollbar_box(ctx, idx, buf, stride, tile, clip, sb_tr, sb_th, 0u);
    }
    int32_t max_sx = egui__list_max_scroll_x(ctx, idx, ls);
    if (max_sx > 0) {
        int16_t hty2 = (int16_t)(body.y2 - 1);
        int16_t hty1 = (int16_t)(hty2 - 4);
        int16_t htx1 = (int16_t)(body.x1 + 2);
        int16_t htx2 = (int16_t)(body.x1 + avail_w - 3);
        if (hty1 > body.y1 && htx2 > htx1 + 6) {
            int32_t eff_sx = ls->scroll_x;
            if (eff_sx < 0) eff_sx = 0;
            if (eff_sx > max_sx) eff_sx = max_sx;
            int32_t track_w = (int32_t)htx2 - htx1 + 1;
            int32_t total_w = (int32_t)avail_w + max_sx;
            int32_t thumb_w = (int32_t)((int64_t)track_w * avail_w / (total_w > 0 ? total_w : 1));
            if (thumb_w < 16) thumb_w = 16;
            if (thumb_w > track_w) thumb_w = track_w;
            int32_t thumb_x = htx1;
            if (track_w > thumb_w) {
                thumb_x = htx1 + (int32_t)((int64_t)(track_w - thumb_w) * eff_sx / max_sx);
            }
            GuiRect htr = { htx1, hty1, htx2, hty2 };
            GuiRect hth = { (int16_t)thumb_x, hty1, (int16_t)(thumb_x + thumb_w - 1), hty2 };
            egui__paint_scrollbar_box(ctx, idx, buf, stride, tile, clip, htr, hth, 1u);
        }
    }
}
#endif /* EGUI_USE_LIST */

