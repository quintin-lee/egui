/*
 * egui_layout.c - single-axis, integer-only flexbox.
 *
 * Rules kept deliberately small (flex-wrap, flex-grow and multi-pass shrink are
 * out of scope, see the spec):
 *   - a parent decides each child's final size exactly once (child_size), and
 *     both the measuring and the placing pass use that same value;
 *   - `px` is taken as is, `%` multiplies against the parent's content box with
 *     an int32 intermediate, `auto` is the child's intrinsic content size
 *     (egui_measure), except on the cross axis under `align-items: stretch`;
 *   - `position: absolute` children leave the flow and sit at left/top inside
 *     the parent's box, painted after (on top of) their in-flow siblings.
 */
#include "egui_internal.h"

static inline bool is_overlay_tag(uint8_t tag)
{
    return tag == TAG_MODAL || tag == TAG_POPOVER || tag == TAG_DRAWER;
}

static bool overlay_is_active(const GuiCtx *ctx, GuiIdx idx)
{
    return (egui_modal_is_open(ctx) && ctx->modal.node == idx) ||
           (egui_popover_is_open(ctx) && ctx->popover.node == idx) ||
           (egui_drawer_is_open(ctx) && ctx->drawer.node == idx);
}

static int16_t clamp16(int32_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

static int16_t pct_of(int16_t base, int16_t pct)
{
    if (base < 0) base = 0;
    return clamp16((int32_t)base * (int32_t)pct / 100);
}

static bool in_flow(const CssComputed *st)
{
    return st->display != 1 && st->position != POS_ABSOLUTE;
}

static bool text_has_nl(const char *s)
{
    if (!s) return false;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') return true;
    }
    return false;
}

/* ------------------------------------------------------------ measuring */

static void measure_with_width(const GuiCtx *ctx, GuiIdx idx, int16_t known_w,
                               int16_t *w, int16_t *h)
{
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);

    int32_t frame = 2 * ((int32_t)st.pad + st.border_w);
    int16_t avail_w = -1;
    if (known_w >= 0) {
        int32_t aw = (int32_t)known_w - frame;
        avail_w = (aw > 0) ? clamp16(aw) : 0;
    } else if (st.w_unit == UNIT_PX) {
        int32_t aw = (int32_t)st.w - frame;
        avail_w = (aw > 0) ? clamp16(aw) : 0;
    }

    int32_t cw = 0, ch = 0;
    if (n->text) {
        int16_t tw = 0, th = 0;
        if (st.white_space == WHITE_SPACE_NORMAL || text_has_nl(n->text)) {
            int16_t wrap_w = (avail_w > 0) ? avail_w : 32767;
            egui_measure_text_wrapped(ctx, n->text, st.font_size, wrap_w, &tw, &th);
        } else {
            egui_measure_text(ctx, n->text, st.font_size, &tw, &th);
        }
        cw = tw;
        ch = th;
    }
    if (n->tag == TAG_INPUT) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        int32_t min_w = EGUI_DESKTOP ? 120 : 96;
        if (ch < lh) ch = lh;
        if (cw < min_w) cw = min_w;
    }
    if (n->tag == TAG_CHECKBOX || n->tag == TAG_RADIO) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        int16_t ind = (lh >= 16) ? 18 : 14;
        cw = ind + (cw > 0 ? 8 + cw : 0);
        if (ch < ind) ch = ind;
    } else if (n->tag == TAG_SWITCH) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        int16_t sw = (lh >= 16) ? 38 : 28;
        int16_t sh = (lh >= 16) ? 20 : 16;
        cw = sw + (cw > 0 ? 8 + cw : 0);
        if (ch < sh) ch = sh;
    } else if (n->tag == TAG_DIVIDER) {
        if (cw < 1) cw = 1;
        if (ch < 1) ch = 1;
    } else if (n->tag == TAG_PROGRESS) {
        if (cw < 120) cw = 120;
        if (ch < 10) ch = 10;
    } else if (n->tag == TAG_SLIDER) {
        if (cw < 140) cw = 140;
        if (ch < 22) ch = 22;
    } else if (n->tag == TAG_SELECT) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
            if (ctx->selects[i].node == idx && ctx->selects[i].options &&
                ctx->selects[i].selected < ctx->selects[i].count) {
                int16_t ow = 0, oh = 0;
                egui_measure_text(ctx, ctx->selects[i].options[ctx->selects[i].selected],
                                  st.font_size, &ow, &oh);
                if (ow > cw) cw = ow;
                if (oh > ch) ch = oh;
                break;
            }
        }
        if (cw < 72) cw = 72;
        cw += 24;
        if (ch < lh) ch = lh;
    } else if (n->tag == TAG_IMAGE) {
        const GuiImage *img = egui_image_get(ctx, idx);
        if (img) {
            cw = (int32_t)img->w;
            ch = (int32_t)img->h;
        }
    } else if (n->tag == TAG_TABS) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        int16_t pad_tab = EGUI_DESKTOP ? 24 : 14;
        uint8_t tflags = egui_tabs_get_flags(ctx, idx);
        bool is_vert = (tflags & EGUI_TABS_VERTICAL) != 0u;
        int16_t close_w = (tflags & EGUI_TABS_CLOSABLE) ? (EGUI_DESKTOP ? 18 : 14) : 0;
        int32_t sum_w = 0, max_w = 0, sum_h = 0;
        for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
            if (ctx->tabs[i].node == idx) {
                for (uint16_t t = 0; t < ctx->tabs[i].count; t++) {
                    int16_t tw = 0, th = 0;
                    if (ctx->tabs[i].labels && ctx->tabs[i].labels[t]) {
                        egui_measure_text(ctx, ctx->tabs[i].labels[t], st.font_size, &tw, &th);
                    }
                    int32_t w_item = (int32_t)tw + pad_tab + close_w;
                    sum_w += w_item;
                    if (w_item > max_w) max_w = w_item;
                    int16_t ih = (int16_t)(lh + 12);
                    int16_t min_ih = EGUI_DESKTOP ? 28 : 22;
                    if (ih < min_ih) ih = min_ih;
                    sum_h += ih;
                    if (th > ch) ch = th;
                }
                break;
            }
        }
        if (is_vert) {
            int32_t min_w = EGUI_DESKTOP ? 100 : 80;
            int32_t min_h = EGUI_DESKTOP ? 96 : 68;
            cw = (max_w > min_w) ? max_w : min_w;
            ch = (sum_h > min_h) ? sum_h : min_h;
        } else {
            int32_t min_w = EGUI_DESKTOP ? 160 : 120;
            cw = (sum_w > min_w) ? sum_w : min_w;
            int32_t want_h = (int32_t)lh + (EGUI_DESKTOP ? 14 : 10);
            int32_t min_h = EGUI_DESKTOP ? 34 : 24;
            if (want_h < min_h) want_h = min_h;
            if (ch < want_h) ch = want_h;
        }
    } else if (n->tag == TAG_SPINBOX) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        int32_t min_w = EGUI_DESKTOP ? 116 : 96;
        int32_t min_h = EGUI_DESKTOP ? 30 : 24;
        if (cw < min_w) cw = min_w;
        if (ch < (int32_t)lh + 10) ch = (int32_t)lh + 10;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_CANVAS) {
        if (cw < 120) cw = 120;
        if (ch < 80) ch = 80;
    } else if (n->tag == TAG_SPINNER) {
        int32_t min_sz = EGUI_DESKTOP ? 28 : 24;
        if (cw < min_sz) cw = min_sz;
        if (ch < min_sz) ch = min_sz;
    } else if (n->tag == TAG_LIST) {
        int32_t min_w = EGUI_DESKTOP ? 240 : 160;
        int32_t min_h = EGUI_DESKTOP ? 160 : 100;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_MENUBAR) {
        int16_t lh = egui_font_line_height(ctx, st.font_size);
        int32_t sum_w = 0;
        for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
            if (ctx->menubars[i].node == idx) {
                for (uint16_t m = 0; m < ctx->menubars[i].count; m++) {
                    int16_t tw = 0, th = 0;
                    if (ctx->menubars[i].menus && ctx->menubars[i].menus[m].label) {
                        egui_measure_text(ctx, ctx->menubars[i].menus[m].label, st.font_size,
                                          &tw, &th);
                    }
                    sum_w += (int32_t)tw + (EGUI_DESKTOP ? 20 : 14);
                    if (th > ch) ch = th;
                }
                break;
            }
        }
        int32_t min_w = EGUI_DESKTOP ? 160 : 120;
        cw = (sum_w > min_w) ? sum_w : min_w;
        int32_t want_h = (int32_t)lh + (EGUI_DESKTOP ? 10 : 8);
        int32_t min_h = EGUI_DESKTOP ? 28 : 22;
        if (want_h < min_h) want_h = min_h;
        if (ch < want_h) ch = want_h;
    } else if (n->tag == TAG_SPLITTER) {
        int32_t min_w = EGUI_DESKTOP ? 200 : 140;
        int32_t min_h = EGUI_DESKTOP ? 120 : 80;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_ACCORDION) {
        egui__accordion_measure(ctx, idx, &st, avail_w, &cw, &ch);
        *w = clamp16(cw + frame);
        *h = clamp16(ch + frame);
        return;
    } else if (n->tag == TAG_TREE) {
        int32_t min_w = EGUI_DESKTOP ? 220 : 150;
        int32_t min_h = EGUI_DESKTOP ? 160 : 100;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_TEXTAREA) {
        int32_t min_w = EGUI_DESKTOP ? 220 : 140;
        int32_t min_h = EGUI_DESKTOP ? 100 : 64;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_KEYBOARD) {
        int32_t min_w = EGUI_DESKTOP ? 320 : 220;
        int32_t min_h = EGUI_DESKTOP ? 160 : 108;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_ROLLER) {
        int32_t rw = 0, rh = 0;
        egui__roller_measure(ctx, idx, &st, &rw, &rh);
        if (cw < rw) cw = rw;
        if (ch < rh) ch = rh;
    } else if (n->tag == TAG_PAGEVIEW) {
        egui__pageview_measure(ctx, idx, &st, avail_w, &cw, &ch);
        *w = clamp16(cw + frame);
        *h = clamp16(ch + frame);
        return;
    } else if (n->tag == TAG_ARC) {
        int32_t sz = EGUI_DESKTOP ? 88 : 68;
        if (cw < sz) cw = sz;
        if (ch < sz) ch = sz;
    } else if (n->tag == TAG_LED) {
        int32_t sz = EGUI_DESKTOP ? 18 : 14;
        if (cw < sz) cw = sz;
        if (ch < sz) ch = sz;
    } else if (n->tag == TAG_CHART) {
        int32_t min_w = EGUI_DESKTOP ? 260 : 180;
        int32_t min_h = EGUI_DESKTOP ? 160 : 110;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_GAUGE) {
        int32_t sz = EGUI_DESKTOP ? 140 : 100;
        if (cw < sz) cw = sz;
        if (ch < sz) ch = sz;
    } else if (n->tag == TAG_COMBOBOX) {
        int32_t min_w = EGUI_DESKTOP ? 180 : 130;
        int32_t min_h = EGUI_DESKTOP ? 32 : 26;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_DATEPICKER) {
        int32_t min_w = EGUI_DESKTOP ? 238 : 182;
        int32_t min_h = EGUI_DESKTOP ? 210 : 156;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_COLORPICKER) {
        int32_t min_w = EGUI_DESKTOP ? 200 : 150;
        int32_t min_h = EGUI_DESKTOP ? 190 : 146;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_SEGMENTED) {
        int32_t sw = 0, sh = 0;
        egui__segmented_measure(ctx, idx, &st, &sw, &sh);
        if (cw < sw) cw = sw;
        if (ch < sh) ch = sh;
    } else if (n->tag == TAG_CHIP) {
        int32_t sw = 0, sh = 0;
        egui__chip_measure(ctx, idx, &st, &sw, &sh);
        if (cw < sw) cw = sw;
        if (ch < sh) ch = sh;
    } else if (n->tag == TAG_BREADCRUMB) {
        int32_t sw = 0, sh = 0;
        egui__breadcrumb_measure(ctx, idx, &st, &sw, &sh);
        if (cw < sw) cw = sw;
        if (ch < sh) ch = sh;
    } else if (n->tag == TAG_PAGINATION) {
        int32_t sw = 0, sh = 0;
        egui__pagination_measure(ctx, idx, &st, &sw, &sh);
        if (cw < sw) cw = sw;
        if (ch < sh) ch = sh;
    } else if (n->tag == TAG_GRIDVIEW) {
        int32_t min_w = EGUI_DESKTOP ? 260 : 180;
        int32_t min_h = EGUI_DESKTOP ? 180 : 120;
        if (cw < min_w) cw = min_w;
        if (ch < min_h) ch = min_h;
    } else if (n->tag == TAG_RICHTEXT) {
        int32_t rw = 0, rh = 0;
        egui__richtext_measure(ctx, idx, &st, avail_w, &rw, &rh);
        if (cw < rw) cw = rw;
        if (ch < rh) ch = rh;
    }

    /* in-flow children: sum along the main axis, max across it. Percentages
     * have no base while the parent itself is being measured, so they count 0. */
    bool is_row = (st.flex_dir == FLEX_ROW);
    bool do_wrap = (st.flex_wrap == FLEX_WRAP && is_row && avail_w > 0);
    int32_t main = 0, cross = 0;
    int32_t line_main = 0, line_cross = 0, max_main = 0, total_cross = 0;
    int cnt = 0, line_cnt = 0;
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        const GuiNode *cn = &ctx->nodes[c];
        if (is_overlay_tag(cn->tag)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, cn, &cst);
        if (!in_flow(&cst)) continue;
        int16_t mw = 0, mh = 0;
        if (cn->reserved & EGUI_SIZE_PINNED) {
            mw = cn->w; mh = cn->h;
        } else {
            int16_t c_known_w = -1;
            if (cst.w_unit == UNIT_PX) c_known_w = cst.w;
            else if (cst.w_unit == UNIT_PCT && avail_w >= 0) c_known_w = pct_of(avail_w, cst.w);
            else if (cst.w_unit == UNIT_AUTO && !is_row && st.align == ALIGN_STRETCH && avail_w >= 0) {
                int32_t sw_c = (int32_t)avail_w - cst.margin * 2;
                c_known_w = (sw_c > 0) ? clamp16(sw_c) : 0;
            }
            if (cst.w_unit != UNIT_PX || cst.h_unit != UNIT_PX) {
                measure_with_width(ctx, c, c_known_w, &mw, &mh);
            }
            if (cst.w_unit == UNIT_PX) mw = cst.w; else if (cst.w_unit == UNIT_PCT) mw = 0;
            if (cst.h_unit == UNIT_PX) mh = cst.h; else if (cst.h_unit == UNIT_PCT) mh = 0;
        }
        int32_t cm = (is_row ? mw : mh) + cst.margin * 2;
        int32_t cc = (is_row ? mh : mw) + cst.margin * 2;
        if (do_wrap) {
            if (line_cnt > 0 && line_main + st.gap + cm > avail_w) {
                total_cross += line_cross + st.gap;
                if (line_main > max_main) max_main = line_main;
                line_main = 0;
                line_cross = 0;
                line_cnt = 0;
            }
            if (line_cnt > 0) line_main += st.gap;
            line_main += cm;
            if (cc > line_cross) line_cross = cc;
            line_cnt++;
        } else {
            main += cm;
            if (cc > cross) cross = cc;
            cnt++;
        }
    }
    int32_t kids_w = 0, kids_h = 0;
    if (do_wrap) {
        if (line_cnt > 0) {
            total_cross += line_cross;
            if (line_main > max_main) max_main = line_main;
        }
        kids_w = max_main;
        kids_h = total_cross;
    } else {
        if (cnt > 1) main += (int32_t)st.gap * (cnt - 1);
        kids_w = is_row ? main : cross;
        kids_h = is_row ? cross : main;
    }
    if (kids_w > cw) cw = kids_w;
    if (kids_h > ch) ch = kids_h;

    *w = clamp16(cw + frame);
    *h = clamp16(ch + frame);
}

void egui__measure_with_width(const GuiCtx *ctx, GuiIdx idx, int16_t known_w,
                              int16_t *w, int16_t *h)
{
    measure_with_width(ctx, idx, known_w, w, h);
}

void egui_measure(const GuiCtx *ctx, GuiIdx idx, int16_t *w, int16_t *h)
{
    measure_with_width(ctx, idx, -1, w, h);
}

/* final border-box size of child `c` inside a content box of inner_w x inner_h */
static void child_size(const GuiCtx *ctx, GuiIdx c, const CssComputed *cst, int16_t inner_w,
                       int16_t inner_h, bool is_row, uint8_t align, int16_t *cw, int16_t *ch)
{
    const GuiNode *cn = &ctx->nodes[c];
    if (cn->reserved & EGUI_SIZE_PINNED) { /* the app owns this size */
        *cw = cn->w; *ch = cn->h;
        return;
    }
    int16_t known_cw = -1;
    if (cst->w_unit == UNIT_PX) known_cw = cst->w;
    else if (cst->w_unit == UNIT_PCT) known_cw = pct_of(inner_w, cst->w);
    else if (!is_row && align == ALIGN_STRETCH) {
        int32_t sw_c = (int32_t)inner_w - cst->margin * 2;
        known_cw = (sw_c > 0) ? clamp16(sw_c) : 0;
    }

    int16_t mw = 0, mh = 0;
    if (cst->w_unit == UNIT_AUTO || cst->h_unit == UNIT_AUTO) {
        measure_with_width(ctx, c, known_cw, &mw, &mh);
    }

    if (cst->w_unit == UNIT_PX) *cw = cst->w;
    else if (cst->w_unit == UNIT_PCT) *cw = pct_of(inner_w, cst->w);
    else *cw = (!is_row && align == ALIGN_STRETCH) ? (int16_t)(inner_w - cst->margin * 2) : mw;

    if (cst->h_unit == UNIT_PX) *ch = cst->h;
    else if (cst->h_unit == UNIT_PCT) *ch = pct_of(inner_h, cst->h);
    else *ch = (is_row && align == ALIGN_STRETCH) ? (int16_t)(inner_h - cst->margin * 2) : mh;

    if (*cw < 0) *cw = 0;
    if (*ch < 0) *ch = 0;
}

/* ------------------------------------------------------------- placement */

static void hide_subtree(GuiCtx *ctx, GuiIdx idx)
{
    GuiNode *n = &ctx->nodes[idx];
    if (!(n->reserved & EGUI_SIZE_PINNED)) {
        n->w = 0; n->h = 0;
    }
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        hide_subtree(ctx, c);
    }
}

/* forward decl for wrap helper */
static void layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h);

void egui__hide_subtree(GuiCtx *ctx, GuiIdx idx)
{
    hide_subtree(ctx, idx);
}

void egui__layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h)
{
    layout_node(ctx, idx, x, y, w, h);
}

static GuiIdx scan_wrap_line(const GuiCtx *ctx, GuiIdx start, int16_t inner_w, int16_t inner_h,
                             bool is_row, uint8_t gap, int16_t main_avail,
                             int32_t *out_main, int32_t *out_cross,
                             int32_t *out_total_grow, GuiIdx *out_last_grow, int16_t *out_cnt)
{
    int32_t line_main = 0, line_cross = 0, total_grow = 0;
    GuiIdx last_grow = EGUI_NULL_IDX;
    int16_t cnt = 0;
    GuiIdx c = start;
    for (; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (!in_flow(&cst)) continue;
        int16_t cw = 0, ch = 0;
        child_size(ctx, c, &cst, inner_w, inner_h, is_row, ALIGN_START, &cw, &ch);
        int32_t cm = (is_row ? cw : ch) + cst.margin * 2;
        int32_t cc = (is_row ? ch : cw) + cst.margin * 2;
        if (cnt > 0 && line_main + gap + cm > main_avail) break;
        if (cnt > 0) line_main += gap;
        line_main += cm;
        if (cc > line_cross) line_cross = cc;
        if (cst.flex_grow > 0 && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
            total_grow += cst.flex_grow;
            last_grow = c;
        }
        cnt++;
    }
    *out_main = line_main;
    *out_cross = line_cross;
    *out_total_grow = total_grow;
    *out_last_grow = last_grow;
    *out_cnt = cnt;
    return c;
}

static void layout_wrapped_children(GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                                    int16_t inset, int16_t inner_w, int16_t inner_h)
{
    GuiNode *n = &ctx->nodes[idx];
    bool is_row = (st->flex_dir == FLEX_ROW);
    int16_t main_avail = is_row ? inner_w : inner_h;

    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) {
            if (!overlay_is_active(ctx, c)) hide_subtree(ctx, c);
            continue;
        }
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1) hide_subtree(ctx, c);
    }

#if EGUI_DESKTOP
    int32_t max_line_main = 0, total_cross_used = 0;
    int16_t line_idx = 0;
    GuiIdx scan_start = n->first_child;
    while (scan_start != EGUI_NULL_IDX) {
        int32_t lm = 0, lc = 0, tg = 0;
        GuiIdx lg = EGUI_NULL_IDX;
        int16_t cnt = 0;
        GuiIdx line_end = scan_wrap_line(ctx, scan_start, inner_w, inner_h, is_row, st->gap,
                                         main_avail, &lm, &lc, &tg, &lg, &cnt);
        if (cnt == 0) break;
        if (lm > max_line_main) max_line_main = lm;
        if (line_idx > 0) total_cross_used += st->gap;
        total_cross_used += lc;
        line_idx++;
        scan_start = line_end;
    }

    n->content_w = clamp16(is_row ? max_line_main : total_cross_used);
    n->content_h = clamp16(is_row ? total_cross_used : max_line_main);
    if (st->overflow == OVERFLOW_SCROLL || st->overflow == OVERFLOW_AUTO) {
        int16_t max_sx = (n->content_w > inner_w) ? (int16_t)(n->content_w - inner_w) : 0;
        int16_t max_sy = (n->content_h > inner_h) ? (int16_t)(n->content_h - inner_h) : 0;
        if (n->scroll_x < 0) n->scroll_x = 0;
        if (n->scroll_x > max_sx) n->scroll_x = max_sx;
        if (n->scroll_y < 0) n->scroll_y = 0;
        if (n->scroll_y > max_sy) n->scroll_y = max_sy;
    } else {
        n->scroll_x = 0;
        n->scroll_y = 0;
    }
#endif

    int16_t cross_cursor = (int16_t)((is_row ? n->y : n->x) + inset);
    GuiIdx line_start = n->first_child;
    while (line_start != EGUI_NULL_IDX) {
        int32_t lm = 0, lc = 0, total_grow = 0;
        GuiIdx last_grow = EGUI_NULL_IDX;
        int16_t cnt = 0;
        GuiIdx line_end = scan_wrap_line(ctx, line_start, inner_w, inner_h, is_row, st->gap,
                                         main_avail, &lm, &lc, &total_grow, &last_grow, &cnt);
        if (cnt == 0) break;

        int32_t free_space = main_avail - lm;
        if (free_space < 0) free_space = 0;
        int32_t grow_space = 0, grow_used = 0;
        if (free_space > 0 && total_grow > 0) {
            grow_space = free_space;
            free_space = 0;
        }
        int16_t cursor = (int16_t)((is_row ? n->x : n->y) + inset);
        int16_t step_gap = st->gap;
        if (st->justify == ALIGN_CENTER) cursor = (int16_t)(cursor + free_space / 2);
        else if (st->justify == ALIGN_END) cursor = (int16_t)(cursor + free_space);
        else if (st->justify == ALIGN_BETWEEN && cnt > 1) {
            step_gap = (int16_t)(step_gap + free_space / (cnt - 1));
        }

        for (GuiIdx c = line_start; c != line_end; c = ctx->nodes[c].next_sibling) {
            if (is_overlay_tag(ctx->nodes[c].tag)) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (!in_flow(&cst)) continue;
            int16_t cw = 0, ch = 0;
            child_size(ctx, c, &cst, inner_w, inner_h, is_row, ALIGN_START, &cw, &ch);
            if (grow_space > 0 && cst.flex_grow > 0 && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                int32_t extra = (c == last_grow)
                                    ? (grow_space - grow_used)
                                    : (grow_space * (int32_t)cst.flex_grow / total_grow);
                grow_used += extra;
                if (is_row) cw = clamp16((int32_t)cw + extra);
                else ch = clamp16((int32_t)ch + extra);
            }
            if (st->align == ALIGN_STRETCH && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                if (is_row && cst.h_unit == UNIT_AUTO) {
                    int32_t sh = lc - cst.margin * 2;
                    ch = (sh > 0) ? clamp16(sh) : 0;
                } else if (!is_row && cst.w_unit == UNIT_AUTO) {
                    int32_t sw = lc - cst.margin * 2;
                    cw = (sw > 0) ? clamp16(sw) : 0;
                }
            }
            int16_t cross_size = (int16_t)((is_row ? ch : cw) + cst.margin * 2);
            int16_t cross_pos = cross_cursor;
            int16_t slack = (int16_t)(lc - cross_size);
            if (st->align == ALIGN_CENTER && slack > 0) cross_pos = (int16_t)(cross_pos + slack / 2);
            else if (st->align == ALIGN_END && slack > 0) cross_pos = (int16_t)(cross_pos + slack);
            cross_pos = (int16_t)(cross_pos + cst.margin);

            cursor = (int16_t)(cursor + cst.margin);
            int16_t cx = is_row ? cursor : cross_pos;
            int16_t cy = is_row ? cross_pos : cursor;
#if EGUI_DESKTOP
            cx = (int16_t)(cx - n->scroll_x);
            cy = (int16_t)(cy - n->scroll_y);
#endif
            layout_node(ctx, c, cx, cy, cw, ch);
            cursor = (int16_t)(cursor + (is_row ? cw : ch) + cst.margin + step_gap);
        }
        cross_cursor = (int16_t)(cross_cursor + (int16_t)lc + st->gap);
        line_start = line_end;
    }
}

/* place node `idx` at (x, y) with its final size w x h, then its children */
static void layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h)
{
    GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);

    n->x = x; n->y = y;
    n->w = w < 0 ? 0 : w;
    n->h = h < 0 ? 0 : h;

    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;
    bool is_row = (st.flex_dir == FLEX_ROW);

    if (n->tag == TAG_SPLITTER) {
        GuiRect ra, rs, rb;
        bool ok = egui__splitter_compute_rects(ctx, idx, &ra, &rs, &rb);
        (void)rs;
        GuiIdx panes[2] = { EGUI_NULL_IDX, EGUI_NULL_IDX };
        uint8_t pcnt = 0u;
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            if (ctx->nodes[c].tag == TAG_MODAL) {
                if (!(egui_modal_is_open(ctx) && ctx->modal.node == c)) hide_subtree(ctx, c);
                continue;
            }
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display == 1) { hide_subtree(ctx, c); continue; }
            if (cst.position == POS_ABSOLUTE) continue;
            if (pcnt < 2u && ok) panes[pcnt++] = c;
            else hide_subtree(ctx, c);
        }
        if (ok) {
            if (panes[0] != EGUI_NULL_IDX) {
                int16_t pw = (ra.x2 >= ra.x1) ? (int16_t)(ra.x2 - ra.x1 + 1) : 0;
                int16_t ph = (ra.y2 >= ra.y1) ? (int16_t)(ra.y2 - ra.y1 + 1) : 0;
                layout_node(ctx, panes[0], ra.x1, ra.y1, pw, ph);
            }
            if (panes[1] != EGUI_NULL_IDX) {
                int16_t pw = (rb.x2 >= rb.x1) ? (int16_t)(rb.x2 - rb.x1 + 1) : 0;
                int16_t ph = (rb.y2 >= rb.y1) ? (int16_t)(rb.y2 - rb.y1 + 1) : 0;
                layout_node(ctx, panes[1], rb.x1, rb.y1, pw, ph);
            }
        }
#if EGUI_DESKTOP
        n->content_w = inner_w;
        n->content_h = inner_h;
        n->scroll_x = 0;
        n->scroll_y = 0;
#endif
    } else if (n->tag == TAG_ACCORDION) {
        egui__accordion_layout(ctx, idx, &st, inset, inner_w, inner_h);
    } else if (n->tag == TAG_PAGEVIEW) {
        egui__pageview_layout(ctx, idx, &st, inset, inner_w, inner_h);
    } else if (st.flex_wrap == FLEX_WRAP) {
        layout_wrapped_children(ctx, idx, &st, inset, inner_w, inner_h);
    } else {

    /* pass 1: size every in-flow child once, sum the main axis */
    int32_t total_main = 0;
    int32_t max_cross = 0;
    int32_t total_grow = 0;
    GuiIdx last_grow = EGUI_NULL_IDX;
    int16_t child_cnt = 0;
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) {
            if (!overlay_is_active(ctx, c)) hide_subtree(ctx, c);
            continue;
        }
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1) { hide_subtree(ctx, c); continue; }
        if (cst.position == POS_ABSOLUTE) continue;
        int16_t cw, ch;
        child_size(ctx, c, &cst, inner_w, inner_h, is_row, st.align, &cw, &ch);
        total_main += (is_row ? cw : ch) + cst.margin * 2;
        int32_t c_cross = (is_row ? ch : cw) + cst.margin * 2;
        if (c_cross > max_cross) max_cross = c_cross;
        if (cst.flex_grow > 0 && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
            total_grow += cst.flex_grow;
            last_grow = c;
        }
        child_cnt++;
    }

#if EGUI_DESKTOP
    int32_t main_content = total_main + (child_cnt > 1 ? (int32_t)st.gap * (child_cnt - 1) : 0);
    n->content_w = clamp16(is_row ? main_content : max_cross);
    n->content_h = clamp16(is_row ? max_cross : main_content);
    if (st.overflow == OVERFLOW_SCROLL || st.overflow == OVERFLOW_AUTO) {
        int16_t max_sx = (n->content_w > inner_w) ? (int16_t)(n->content_w - inner_w) : 0;
        int16_t max_sy = (n->content_h > inner_h) ? (int16_t)(n->content_h - inner_h) : 0;
        if (n->scroll_x < 0) n->scroll_x = 0;
        if (n->scroll_x > max_sx) n->scroll_x = max_sx;
        if (n->scroll_y < 0) n->scroll_y = 0;
        if (n->scroll_y > max_sy) n->scroll_y = max_sy;
    } else {
        n->scroll_x = 0;
        n->scroll_y = 0;
    }
#endif

    if (child_cnt > 0) {
        int16_t main_avail = is_row ? inner_w : inner_h;
        int32_t free_space = main_avail - total_main - (int32_t)st.gap * (child_cnt - 1);
        if (free_space < 0) free_space = 0;
        int32_t grow_space = 0;
        int32_t grow_used = 0;
        if (free_space > 0 && total_grow > 0) {
            grow_space = free_space;
            free_space = 0;
        }

        int16_t cursor = (int16_t)((is_row ? n->x : n->y) + inset);
        int16_t step_gap = st.gap;
        if (st.justify == ALIGN_CENTER) cursor = (int16_t)(cursor + free_space / 2);
        else if (st.justify == ALIGN_END) cursor = (int16_t)(cursor + free_space);
        else if (st.justify == ALIGN_BETWEEN && child_cnt > 1) {
            step_gap = (int16_t)(step_gap + free_space / (child_cnt - 1));
        }

        /* pass 2: place. A child larger than the cross axis starts at the
         * content origin and overflows instead of being centred backwards. */
        int16_t cross_avail = is_row ? inner_h : inner_w;
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            if (is_overlay_tag(ctx->nodes[c].tag)) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (!in_flow(&cst)) continue;
            int16_t cw, ch;
            child_size(ctx, c, &cst, inner_w, inner_h, is_row, st.align, &cw, &ch);
            if (grow_space > 0 && cst.flex_grow > 0 && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                int32_t extra = (c == last_grow)
                                    ? (grow_space - grow_used)
                                    : (grow_space * (int32_t)cst.flex_grow / total_grow);
                grow_used += extra;
                if (is_row) cw = clamp16((int32_t)cw + extra);
                else ch = clamp16((int32_t)ch + extra);
            }

            int16_t cross_size = (int16_t)((is_row ? ch : cw) + cst.margin * 2);
            int16_t cross_pos = (int16_t)((is_row ? n->y : n->x) + inset);
            int16_t slack = (int16_t)(cross_avail - cross_size);
            if (st.align == ALIGN_CENTER && slack > 0) cross_pos = (int16_t)(cross_pos + slack / 2);
            else if (st.align == ALIGN_END && slack > 0) cross_pos = (int16_t)(cross_pos + slack);
            cross_pos = (int16_t)(cross_pos + cst.margin);

            cursor = (int16_t)(cursor + cst.margin);
            int16_t cx = is_row ? cursor : cross_pos;
            int16_t cy = is_row ? cross_pos : cursor;
#if EGUI_DESKTOP
            cx = (int16_t)(cx - n->scroll_x);
            cy = (int16_t)(cy - n->scroll_y);
#endif
            layout_node(ctx, c, cx, cy, cw, ch);
            cursor = (int16_t)(cursor + (is_row ? cw : ch) + cst.margin + step_gap);
        }
    }
    } /* end FLEX_NOWRAP */

    /* out-of-flow children: sized against the parent's box, offset by left/top */
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1 || cst.position != POS_ABSOLUTE) continue;
        int16_t cw, ch;
        child_size(ctx, c, &cst, n->w, n->h, false, ALIGN_START, &cw, &ch);
        layout_node(ctx, c, (int16_t)(n->x + cst.left), (int16_t)(n->y + cst.top), cw, ch);
    }
}

void egui_layout(GuiCtx *ctx)
{
    ctx->relayout = false;
    if (ctx->root == EGUI_NULL_IDX) return;
    GuiNode *r = &ctx->nodes[ctx->root];
    CssComputed st;
    egui_resolve_style(ctx, r, &st);
    int16_t sw = ctx->hal.screen_w, sh = ctx->hal.screen_h;
    int16_t w = sw, h = sh;
    if (r->reserved & EGUI_SIZE_PINNED) {
        w = r->w; h = r->h;
    } else {
        if (st.w_unit == UNIT_PX) w = st.w; else if (st.w_unit == UNIT_PCT) w = pct_of(sw, st.w);
        if (st.h_unit == UNIT_PX) h = st.h; else if (st.h_unit == UNIT_PCT) h = pct_of(sh, st.h);
    }
    if (st.display == 1) hide_subtree(ctx, ctx->root);
    else layout_node(ctx, ctx->root, 0, 0, w, h);

    if (egui_modal_is_open(ctx)) {
        GuiIdx m = ctx->modal.node;
        const GuiNode *mn = &ctx->nodes[m];
        CssComputed mst;
        egui_resolve_style(ctx, mn, &mst);
        if (mst.display == 1) {
            hide_subtree(ctx, m);
        } else {
            int16_t mw = 0, mh = 0, mmw = 0, mmh = 0;
            if (mn->reserved & EGUI_SIZE_PINNED) {
                mw = mn->w;
                mh = mn->h;
            } else {
                if (mst.w_unit == UNIT_PX) mw = mst.w;
                else if (mst.w_unit == UNIT_PCT) mw = pct_of(sw, mst.w);
                else {
                    measure_with_width(ctx, m, -1, &mmw, &mmh);
                    mw = mmw;
                    if (mw < 220 && sw >= 260) mw = 220;
                }
                if (sw > 16 && mw > sw - 16) mw = (int16_t)(sw - 16);
                if (mw < 0) mw = 0;

                if (mst.h_unit == UNIT_PX) mh = mst.h;
                else if (mst.h_unit == UNIT_PCT) mh = pct_of(sh, mst.h);
                else {
                    measure_with_width(ctx, m, mw, &mmw, &mmh);
                    mh = mmh;
                }
                if (sh > 16 && mh > sh - 16) mh = (int16_t)(sh - 16);
                if (mh < 0) mh = 0;
            }
            int16_t mx = (int16_t)((sw - mw) / 2);
            int16_t my = (int16_t)((sh - mh) / 2);
            if (mx < 0) mx = 0;
            if (my < 0) my = 0;
            layout_node(ctx, m, mx, my, mw, mh);
        }
    }
    egui__overlays_layout(ctx);

    for (GuiIdx i = 0; i < ctx->node_count; i++) ctx->nodes[i].dirty = 0;
    if (ctx->focused_node != EGUI_NULL_IDX) {
        GuiNode *fn = &ctx->nodes[ctx->focused_node];
        if ((fn->reserved & EGUI_NODE_FREE) || fn->w <= 0 || fn->h <= 0 || (fn->state & ST_DISABLED)) {
            fn->state &= (uint8_t)~ST_FOCUSED;
            ctx->focused_node = EGUI_NULL_IDX;
        }
    }
    if (ctx->open_select != EGUI_NULL_IDX) {
        const GuiNode *sn = &ctx->nodes[ctx->open_select];
        if (ctx->open_select >= ctx->node_count || (sn->reserved & EGUI_NODE_FREE) ||
            sn->w <= 0 || sn->h <= 0 || (sn->state & ST_DISABLED)) {
            ctx->open_select = EGUI_NULL_IDX;
            ctx->select_hover_item = -1;
        }
    }
}

/* re-run placement under one node, keeping its current box */
void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx)
{
    if (idx == EGUI_NULL_IDX || idx >= ctx->node_count) return;
    const GuiNode *n = &ctx->nodes[idx];
    int16_t aw = n->w > 0 ? n->w : ctx->hal.screen_w;
    int16_t ah = n->h > 0 ? n->h : ctx->hal.screen_h;
    layout_node(ctx, idx, n->x, n->y, aw, ah);
}
