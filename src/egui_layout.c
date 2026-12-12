/*
 * egui_layout.c - single-axis, integer-only flexbox.
 *
 * Rules kept deliberately small (flex-wrap and multi-pass shrink are out of
 * scope, see the spec): main axis is resolved once per child, cross axis grows
 * on stretch, `auto` falls back to the available space. Percentages multiply
 * against the parent's content box with an int32 intermediate, so the result
 * stays exact for every representable screen size.
 */
#include "egui.h"

static int16_t clamp16(int32_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

static int16_t resolve_dim(int16_t val, uint8_t unit, int16_t avail, int16_t fallback)
{
    if (unit == UNIT_PX) return val;
    if (unit == UNIT_PCT) {
        if (avail < 0) avail = 0;
        return clamp16((int32_t)avail * (int32_t)val / 100);
    }
    return fallback;
}

static bool display_none(const GuiCtx *ctx, GuiIdx idx)
{
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    return st.display == 1;
}

static void layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t avail_w, int16_t avail_h);

void egui_layout(GuiCtx *ctx)
{
    ctx->relayout = false;
    if (ctx->root == EGUI_NULL_IDX) return;
    layout_node(ctx, ctx->root, 0, 0, ctx->hal.screen_w, ctx->hal.screen_h);
    for (GuiIdx i = 0; i < ctx->node_count; i++) ctx->nodes[i].dirty = 0;
}

static void layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t avail_w, int16_t avail_h)
{
    GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) { n->w = 0; n->h = 0; return; }

    n->x = x; n->y = y;
    /* a caller-assigned size wins over `auto`: progress bars and other
     * size-driven controls keep the width the app wrote into the node. */
    if (!(n->reserved & EGUI_SIZE_PINNED)) {
        n->w = resolve_dim(st.w, st.w_unit, avail_w, avail_w);
        n->h = resolve_dim(st.h, st.h_unit, avail_h, avail_h);
    }
    if (n->w < 0) n->w = 0;
    if (n->h < 0) n->h = 0;

    int16_t pad = st.pad;
    int16_t inner_w = (int16_t)(n->w - pad * 2);
    int16_t inner_h = (int16_t)(n->h - pad * 2);
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;
    bool is_row = (st.flex_dir == FLEX_ROW);

    /* pass 1: measure children, count them, sum the main axis */
    int16_t total_main = 0, child_cnt = 0;
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (display_none(ctx, c)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        int16_t cw = resolve_dim(cst.w, cst.w_unit, inner_w, is_row ? 0 : inner_w);
        int16_t ch = resolve_dim(cst.h, cst.h_unit, inner_h, is_row ? inner_h : 0);
        total_main = (int16_t)(total_main + (is_row ? cw : ch) + cst.margin * 2);
        child_cnt++;
    }
    if (child_cnt == 0) return;

    int16_t main_avail = is_row ? inner_w : inner_h;
    int16_t free_space = (int16_t)(main_avail - total_main - st.gap * (child_cnt - 1));
    if (free_space < 0) free_space = 0;

    int16_t origin = is_row ? n->x : n->y;
    int16_t cursor = (int16_t)(origin + pad);
    int16_t step_gap = st.gap;
    if (st.justify == ALIGN_CENTER) cursor = (int16_t)(cursor + free_space / 2);
    else if (st.justify == ALIGN_END) cursor = (int16_t)(cursor + free_space);
    else if (st.justify == ALIGN_BETWEEN && child_cnt > 1) {
        step_gap = (int16_t)(step_gap + free_space / (child_cnt - 1));
    }

    /* pass 2: place children; stretch re-resolves the cross size against the
     * parent content box, exactly like the spec's one-pass placement.
     * A child taller than the parent is never shifted past the parent's
     * content origin: it starts there and overflows, instead of being centred
     * backwards over the parent's other children. */
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (display_none(ctx, c)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);

        int16_t cw = resolve_dim(cst.w, cst.w_unit, inner_w, is_row ? (inner_w / child_cnt) : inner_w);
        int16_t ch = resolve_dim(cst.h, cst.h_unit, inner_h, is_row ? inner_h : (inner_h / child_cnt));
        int16_t cross_avail = is_row ? inner_h : inner_w;
        int16_t cross_size = is_row ? ch : cw;
        int16_t cross_origin = is_row ? n->y : n->x;
        int16_t cross_pos = (int16_t)(cross_origin + pad);

        if (st.align == ALIGN_CENTER) {
            /* an oversized child still starts at the content origin; centring
             * it would push it out of the parent's box and over its siblings */
            int16_t slack = (int16_t)((cross_avail - cross_size) / 2);
            if (slack > 0) cross_pos = (int16_t)(cross_pos + slack);
        } else if (st.align == ALIGN_END) {
            int16_t slack = (int16_t)(cross_avail - cross_size);
            if (slack > 0) cross_pos = (int16_t)(cross_pos + slack);
        } else if (st.align == ALIGN_STRETCH) {
            if (is_row) ch = inner_h; else cw = inner_w;
        }

        cursor = (int16_t)(cursor + cst.margin);
        int16_t cx = is_row ? cursor : cross_pos;
        int16_t cy = is_row ? cross_pos : cursor;
        layout_node(ctx, c, cx, cy, cw, ch);
        cursor = (int16_t)(cursor + (is_row ? cw : ch) + cst.margin + step_gap);
    }
}

/* keeps egui_set_theme() and egui_add_node() callers from needing this file */
void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx)
{
    if (idx == EGUI_NULL_IDX) return;
    const GuiNode *n = &ctx->nodes[idx];
    int16_t aw = n->w > 0 ? n->w : ctx->hal.screen_w;
    int16_t ah = n->h > 0 ? n->h : ctx->hal.screen_h;
    layout_node(ctx, idx, n->x, n->y, aw, ah);
}