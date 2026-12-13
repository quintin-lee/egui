/*
 * egui_overlays.c - anchored Popover (TAG_POPOVER) and edge-sliding Drawer (TAG_DRAWER).
 */
#include "egui_internal.h"

#define EGUI_DRAWER_ANIM_TAG 0x5101u

static GuiColor ov_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static int16_t ov_clamp16(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static int16_t ov_pct_of(int16_t base, int16_t pct)
{
    return (int16_t)(((int32_t)base * pct) / 100);
}

void egui__overlays_init(GuiCtx *ctx)
{
    ctx->popover.node = EGUI_NULL_IDX;
    ctx->popover.anchor = EGUI_NULL_IDX;
    ctx->popover.prev_focus = EGUI_NULL_IDX;
    ctx->popover.placement = (uint8_t)EGUI_POPOVER_AUTO;
    ctx->popover.resolved_side = (uint8_t)EGUI_POPOVER_BOTTOM;
    ctx->popover.show_arrow = true;
    ctx->popover.on_close = (void (*)(GuiIdx, void *))0;

    ctx->drawer.node = EGUI_NULL_IDX;
    ctx->drawer.prev_focus = EGUI_NULL_IDX;
    ctx->drawer.edge = (uint8_t)EGUI_DRAWER_LEFT;
    ctx->drawer.dismiss_backdrop = true;
    ctx->drawer.closing = false;
    ctx->drawer.size_px = 0;
    ctx->drawer.anim_offset = 0;
    ctx->drawer.on_close = (void (*)(GuiIdx, void *))0;
}

void egui__overlays_free(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->popover.node == idx) {
        ctx->popover.node = EGUI_NULL_IDX;
        ctx->popover.anchor = EGUI_NULL_IDX;
        ctx->popover.prev_focus = EGUI_NULL_IDX;
        ctx->popover.on_close = (void (*)(GuiIdx, void *))0;
    }
    if (ctx->popover.anchor == idx) ctx->popover.anchor = EGUI_NULL_IDX;
    if (ctx->popover.prev_focus == idx) ctx->popover.prev_focus = EGUI_NULL_IDX;

    if (ctx->drawer.node == idx) {
        egui_anim_stop(ctx, idx, EGUI_DRAWER_ANIM_TAG);
        ctx->drawer.node = EGUI_NULL_IDX;
        ctx->drawer.prev_focus = EGUI_NULL_IDX;
        ctx->drawer.closing = false;
        ctx->drawer.size_px = 0;
        ctx->drawer.anim_offset = 0;
        ctx->drawer.on_close = (void (*)(GuiIdx, void *))0;
    }
    if (ctx->drawer.prev_focus == idx) ctx->drawer.prev_focus = EGUI_NULL_IDX;
}

bool egui_popover_is_open(const GuiCtx *ctx)
{
    if (!ctx || ctx->popover.node == EGUI_NULL_IDX) return false;
    if (!egui__node_alive(ctx, ctx->popover.node)) return false;
    return ctx->nodes[ctx->popover.node].tag == TAG_POPOVER;
}

bool egui_drawer_is_open(const GuiCtx *ctx)
{
    if (!ctx || ctx->drawer.node == EGUI_NULL_IDX) return false;
    if (!egui__node_alive(ctx, ctx->drawer.node)) return false;
    return ctx->nodes[ctx->drawer.node].tag == TAG_DRAWER;
}

static GuiRect popover_anchor_rect(const GuiCtx *ctx)
{
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    GuiIdx a = ctx->popover.anchor;
    if (a != EGUI_NULL_IDX && egui__node_alive(ctx, a)) {
        const GuiNode *an = &ctx->nodes[a];
        if (an->w > 0 && an->h > 0) {
            return (GuiRect) { an->x, an->y, (int16_t)(an->x + an->w - 1),
                               (int16_t)(an->y + an->h - 1) };
        }
    }
    int16_t cx = (int16_t)(sw / 2);
    int16_t cy = (int16_t)(sh / 2);
    return (GuiRect) { cx, cy, cx, cy };
}

static void layout_popover_node(GuiCtx *ctx)
{
    if (!egui_popover_is_open(ctx)) return;
    GuiIdx p = ctx->popover.node;
    const GuiNode *pn = &ctx->nodes[p];
    CssComputed pst;
    egui_resolve_style(ctx, pn, &pst);
    if (pst.display == 1) {
        egui__hide_subtree(ctx, p);
        return;
    }
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    int16_t pw = 0, ph = 0, mmw = 0, mmh = 0;
    if (pn->reserved & EGUI_SIZE_PINNED) {
        pw = pn->w;
        ph = pn->h;
    } else {
        if (pst.w_unit == UNIT_PX) pw = pst.w;
        else if (pst.w_unit == UNIT_PCT) pw = ov_pct_of(sw, pst.w);
        else {
            egui__measure_with_width(ctx, p, -1, &mmw, &mmh);
            pw = mmw;
            if (pw < 120 && sw >= 160) pw = 120;
        }
        if (sw > 16 && pw > sw - 16) pw = (int16_t)(sw - 16);
        if (pw < 0) pw = 0;

        if (pst.h_unit == UNIT_PX) ph = pst.h;
        else if (pst.h_unit == UNIT_PCT) ph = ov_pct_of(sh, pst.h);
        else {
            egui__measure_with_width(ctx, p, pw, &mmw, &mmh);
            ph = mmh;
            if (ph < 48 && sh >= 80) ph = 48;
        }
        if (sh > 16 && ph > sh - 16) ph = (int16_t)(sh - 16);
        if (ph < 0) ph = 0;
    }

    GuiRect ar = popover_anchor_rect(ctx);
    int16_t gap = ctx->popover.show_arrow ? 8 : 4;
    uint8_t side = ctx->popover.placement;
    if (side > (uint8_t)EGUI_POPOVER_RIGHT) side = (uint8_t)EGUI_POPOVER_AUTO;

    if (side == (uint8_t)EGUI_POPOVER_AUTO) {
        int32_t space_bottom = (int32_t)(sh - 4) - ((int32_t)ar.y2 + 1 + gap);
        int32_t space_top = (int32_t)ar.y1 - gap - 4;
        int32_t space_right = (int32_t)(sw - 4) - ((int32_t)ar.x2 + 1 + gap);
        int32_t space_left = (int32_t)ar.x1 - gap - 4;
        if (space_bottom >= ph) {
            side = (uint8_t)EGUI_POPOVER_BOTTOM;
        } else if (space_top >= ph) {
            side = (uint8_t)EGUI_POPOVER_TOP;
        } else if (space_right >= pw) {
            side = (uint8_t)EGUI_POPOVER_RIGHT;
        } else if (space_left >= pw) {
            side = (uint8_t)EGUI_POPOVER_LEFT;
        } else {
            side = (space_bottom >= space_top) ? (uint8_t)EGUI_POPOVER_BOTTOM
                                               : (uint8_t)EGUI_POPOVER_TOP;
        }
    }
    ctx->popover.resolved_side = side;

    int32_t acx = ((int32_t)ar.x1 + ar.x2 + 1) / 2;
    int32_t acy = ((int32_t)ar.y1 + ar.y2 + 1) / 2;
    int32_t px = acx - pw / 2;
    int32_t py = acy - ph / 2;
    if (side == (uint8_t)EGUI_POPOVER_BOTTOM) {
        py = (int32_t)ar.y2 + 1 + gap;
    } else if (side == (uint8_t)EGUI_POPOVER_TOP) {
        py = (int32_t)ar.y1 - gap - ph;
    } else if (side == (uint8_t)EGUI_POPOVER_LEFT) {
        px = (int32_t)ar.x1 - gap - pw;
    } else {
        px = (int32_t)ar.x2 + 1 + gap;
    }

    int32_t max_x = (int32_t)sw - pw - 4;
    int32_t max_y = (int32_t)sh - ph - 4;
    if (max_x < 4) max_x = 4;
    if (max_y < 4) max_y = 4;
    if (px < 4) px = 4;
    if (px > max_x) px = max_x;
    if (py < 4) py = 4;
    if (py > max_y) py = max_y;

    egui__layout_node(ctx, p, ov_clamp16(px), ov_clamp16(py), pw, ph);
}

static int16_t drawer_resolve_size(const GuiCtx *ctx, GuiIdx d, uint8_t edge)
{
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    bool horiz = (edge == (uint8_t)EGUI_DRAWER_LEFT || edge == (uint8_t)EGUI_DRAWER_RIGHT);
    int16_t sz = ctx->drawer.size_px;
    if (sz <= 0) {
        const GuiNode *dn = &ctx->nodes[d];
        CssComputed dst;
        egui_resolve_style(ctx, dn, &dst);
        if (dn->reserved & EGUI_SIZE_PINNED) {
            sz = horiz ? dn->w : dn->h;
        } else if (horiz && dst.w_unit == UNIT_PX) {
            sz = dst.w;
        } else if (horiz && dst.w_unit == UNIT_PCT) {
            sz = ov_pct_of(sw, dst.w);
        } else if (!horiz && dst.h_unit == UNIT_PX) {
            sz = dst.h;
        } else if (!horiz && dst.h_unit == UNIT_PCT) {
            sz = ov_pct_of(sh, dst.h);
        }
        if (sz <= 0) {
            if (horiz) sz = EGUI_DESKTOP ? 280 : 200;
            else sz = EGUI_DESKTOP ? 200 : 120;
        }
    }
    int16_t lim = horiz ? (int16_t)(sw - 16) : (int16_t)(sh - 16);
    if (lim < 32) lim = horiz ? sw : sh;
    if (sz > lim) sz = lim;
    if (sz < 24) sz = 24;
    return sz;
}

static void layout_drawer_node(GuiCtx *ctx)
{
    if (!egui_drawer_is_open(ctx)) return;
    GuiIdx d = ctx->drawer.node;
    CssComputed dst;
    egui_resolve_style(ctx, &ctx->nodes[d], &dst);
    if (dst.display == 1) {
        egui__hide_subtree(ctx, d);
        return;
    }
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    uint8_t edge = ctx->drawer.edge;
    int16_t sz = drawer_resolve_size(ctx, d, edge);
    int16_t off = ctx->drawer.anim_offset;
    if (off < 0) off = 0;
    if (off > sz) off = sz;

    int16_t x = 0, y = 0, w = sw, h = sh;
    if (edge == (uint8_t)EGUI_DRAWER_LEFT) {
        x = (int16_t)(-off);
        y = 0;
        w = sz;
        h = sh;
    } else if (edge == (uint8_t)EGUI_DRAWER_RIGHT) {
        x = (int16_t)(sw - sz + off);
        y = 0;
        w = sz;
        h = sh;
    } else if (edge == (uint8_t)EGUI_DRAWER_TOP) {
        x = 0;
        y = (int16_t)(-off);
        w = sw;
        h = sz;
    } else {
        x = 0;
        y = (int16_t)(sh - sz + off);
        w = sw;
        h = sz;
    }
    egui__layout_node(ctx, d, x, y, w, h);
}

void egui__overlays_layout(GuiCtx *ctx)
{
    layout_drawer_node(ctx);
    layout_popover_node(ctx);
}

void egui__popover_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_popover_is_open(ctx)) return;
    GuiIdx p = ctx->popover.node;
    const GuiNode *pn = &ctx->nodes[p];
    if (pn->w <= 0 || pn->h <= 0) return;

    egui__paint_node(ctx, p, tile, tile, buf, stride);
    if (!ctx->popover.show_arrow) return;

    CssComputed pst;
    egui_resolve_style(ctx, pn, &pst);
    GuiColor fill_c = pst.has_bg ? pst.bg_color : ov_col(0xFFFFFFFFu, 0xFFFFu);
    GuiRect ar = popover_anchor_rect(ctx);
    int16_t acx = (int16_t)(((int32_t)ar.x1 + ar.x2) / 2);
    int16_t acy = (int16_t)(((int32_t)ar.y1 + ar.y2) / 2);
    int16_t min_cx = (int16_t)(pn->x + 10);
    int16_t max_cx = (int16_t)(pn->x + pn->w - 11);
    int16_t min_cy = (int16_t)(pn->y + 10);
    int16_t max_cy = (int16_t)(pn->y + pn->h - 11);
    if (min_cx <= max_cx) {
        if (acx < min_cx) acx = min_cx;
        if (acx > max_cx) acx = max_cx;
    } else {
        acx = (int16_t)(pn->x + pn->w / 2);
    }
    if (min_cy <= max_cy) {
        if (acy < min_cy) acy = min_cy;
        if (acy > max_cy) acy = max_cy;
    } else {
        acy = (int16_t)(pn->y + pn->h / 2);
    }

    const int16_t ah = 6;
    uint8_t side = ctx->popover.resolved_side;
    if (side == (uint8_t)EGUI_POPOVER_BOTTOM) {
        int16_t base_y = (int16_t)(pn->y - 1);
        for (int16_t r = 0; r < ah; r++) {
            int16_t hw = (int16_t)(ah - 1 - r);
            GuiRect seg = { (int16_t)(acx - hw), (int16_t)(base_y - r),
                            (int16_t)(acx + hw), (int16_t)(base_y - r) };
            egui_draw_rect(buf, stride, &tile, &tile, seg, fill_c);
        }
    } else if (side == (uint8_t)EGUI_POPOVER_TOP) {
        int16_t base_y = (int16_t)(pn->y + pn->h);
        for (int16_t r = 0; r < ah; r++) {
            int16_t hw = (int16_t)(ah - 1 - r);
            GuiRect seg = { (int16_t)(acx - hw), (int16_t)(base_y + r),
                            (int16_t)(acx + hw), (int16_t)(base_y + r) };
            egui_draw_rect(buf, stride, &tile, &tile, seg, fill_c);
        }
    } else if (side == (uint8_t)EGUI_POPOVER_RIGHT) {
        int16_t base_x = (int16_t)(pn->x - 1);
        for (int16_t r = 0; r < ah; r++) {
            int16_t hh = (int16_t)(ah - 1 - r);
            GuiRect seg = { (int16_t)(base_x - r), (int16_t)(acy - hh),
                            (int16_t)(base_x - r), (int16_t)(acy + hh) };
            egui_draw_rect(buf, stride, &tile, &tile, seg, fill_c);
        }
    } else {
        int16_t base_x = (int16_t)(pn->x + pn->w);
        for (int16_t r = 0; r < ah; r++) {
            int16_t hh = (int16_t)(ah - 1 - r);
            GuiRect seg = { (int16_t)(base_x + r), (int16_t)(acy - hh),
                            (int16_t)(base_x + r), (int16_t)(acy + hh) };
            egui_draw_rect(buf, stride, &tile, &tile, seg, fill_c);
        }
    }
}

void egui__drawer_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_drawer_is_open(ctx)) return;
    egui__paint_backdrop(tile, buf, stride);
    egui__paint_node(ctx, ctx->drawer.node, tile, tile, buf, stride);
}

void egui_popover_open(GuiCtx *ctx, GuiIdx popover_node, GuiIdx anchor_node,
                       GuiPopoverPlacement placement,
                       void (*on_close)(GuiIdx popover_node, void *user))
{
    if (!ctx || !egui__node_alive(ctx, popover_node) ||
        ctx->nodes[popover_node].tag != TAG_POPOVER) {
        return;
    }
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
    egui__clear_hover(ctx);
    if (ctx->popover.node != popover_node) {
        ctx->popover.prev_focus = ctx->focused_node;
    }
    ctx->popover.node = popover_node;
    ctx->popover.anchor = egui__node_alive(ctx, anchor_node) ? anchor_node : EGUI_NULL_IDX;
    ctx->popover.placement = (uint8_t)placement;
    ctx->popover.show_arrow = true;
    ctx->popover.on_close = on_close;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx first = egui_focus_next_from(ctx, EGUI_NULL_IDX);
    egui__set_focus(ctx, first);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

void egui_popover_close(GuiCtx *ctx)
{
    if (!egui_popover_is_open(ctx)) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
    egui__clear_hover(ctx);
    GuiIdx closed = ctx->popover.node;
    GuiIdx prev_f = ctx->popover.prev_focus;
    void (*cb)(GuiIdx, void *) = ctx->popover.on_close;
    ctx->popover.node = EGUI_NULL_IDX;
    ctx->popover.anchor = EGUI_NULL_IDX;
    ctx->popover.prev_focus = EGUI_NULL_IDX;
    ctx->popover.on_close = (void (*)(GuiIdx, void *))0;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    egui__set_focus(ctx, egui__is_focusable(ctx, prev_f) ? prev_f : EGUI_NULL_IDX);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(closed, ctx->user_data);
}

void egui_popover_set_arrow(GuiCtx *ctx, bool show_arrow)
{
    if (!ctx) return;
    if (ctx->popover.show_arrow == show_arrow) return;
    ctx->popover.show_arrow = show_arrow;
    if (egui_popover_is_open(ctx)) {
        egui_layout(ctx);
        egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                         (int16_t)(ctx->hal.screen_h - 1) });
    }
}

bool egui_popover_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    if (!egui_popover_is_open(ctx)) return false;
    const GuiNode *pn = &ctx->nodes[ctx->popover.node];
    if (pn->w <= 0 || pn->h <= 0) return false;
    if (out_rect) {
        *out_rect = (GuiRect) { pn->x, pn->y, (int16_t)(pn->x + pn->w - 1),
                                (int16_t)(pn->y + pn->h - 1) };
    }
    return true;
}

static void drawer_anim_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    (void)user;
    if (!ctx || ctx->drawer.node != node) return;
    ctx->drawer.anim_offset = (int16_t)(value < 0 ? 0 : value);
    layout_drawer_node(ctx);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

static void drawer_anim_close_done(GuiCtx *ctx, GuiIdx node, void *user)
{
    (void)user;
    if (!ctx || ctx->drawer.node != node) return;
    egui_drawer_close(ctx);
}

static void drawer_open_common(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                               bool dismiss_backdrop, uint16_t duration_ms,
                               void (*on_close)(GuiIdx drawer_node, void *user))
{
    if (!ctx || !egui__node_alive(ctx, drawer_node) ||
        ctx->nodes[drawer_node].tag != TAG_DRAWER) {
        return;
    }
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
    egui__clear_hover(ctx);
    if (ctx->drawer.node != EGUI_NULL_IDX && ctx->drawer.node != drawer_node) {
        egui_anim_stop(ctx, ctx->drawer.node, EGUI_DRAWER_ANIM_TAG);
    } else if (ctx->drawer.node == EGUI_NULL_IDX) {
        ctx->drawer.prev_focus = ctx->focused_node;
    }
    ctx->drawer.node = drawer_node;
    ctx->drawer.edge = (uint8_t)edge;
    ctx->drawer.dismiss_backdrop = dismiss_backdrop;
    ctx->drawer.closing = false;
    ctx->drawer.size_px = size_px;
    ctx->drawer.on_close = on_close;
    int16_t resolved = drawer_resolve_size(ctx, drawer_node, (uint8_t)edge);
    ctx->drawer.size_px = resolved;
    ctx->drawer.anim_offset = (duration_ms > 0u) ? resolved : 0;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx first = egui_focus_next_from(ctx, EGUI_NULL_IDX);
    egui__set_focus(ctx, first);
    if (duration_ms > 0u) {
        egui_anim_start(ctx, drawer_node, EGUI_DRAWER_ANIM_TAG, resolved, 0, duration_ms,
                        EGUI_EASE_OUT_QUAD, drawer_anim_step, (GuiAnimDoneFn)0);
    } else {
        egui_anim_stop(ctx, drawer_node, EGUI_DRAWER_ANIM_TAG);
    }
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

void egui_drawer_open(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                      bool dismiss_backdrop, void (*on_close)(GuiIdx drawer_node, void *user))
{
    drawer_open_common(ctx, drawer_node, edge, size_px, dismiss_backdrop, 0u, on_close);
}

void egui_drawer_open_animated(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                               bool dismiss_backdrop, uint16_t duration_ms,
                               void (*on_close)(GuiIdx drawer_node, void *user))
{
    drawer_open_common(ctx, drawer_node, edge, size_px, dismiss_backdrop, duration_ms, on_close);
}

void egui_drawer_close(GuiCtx *ctx)
{
    if (!egui_drawer_is_open(ctx)) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
    egui__clear_hover(ctx);
    GuiIdx closed = ctx->drawer.node;
    GuiIdx prev_f = ctx->drawer.prev_focus;
    void (*cb)(GuiIdx, void *) = ctx->drawer.on_close;
    egui_anim_stop(ctx, closed, EGUI_DRAWER_ANIM_TAG);
    ctx->drawer.node = EGUI_NULL_IDX;
    ctx->drawer.prev_focus = EGUI_NULL_IDX;
    ctx->drawer.closing = false;
    ctx->drawer.size_px = 0;
    ctx->drawer.anim_offset = 0;
    ctx->drawer.on_close = (void (*)(GuiIdx, void *))0;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    egui__set_focus(ctx, egui__is_focusable(ctx, prev_f) ? prev_f : EGUI_NULL_IDX);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(closed, ctx->user_data);
}

void egui_drawer_close_animated(GuiCtx *ctx, uint16_t duration_ms)
{
    if (!egui_drawer_is_open(ctx)) return;
    if (duration_ms == 0u) {
        egui_drawer_close(ctx);
        return;
    }
    if (ctx->drawer.closing) return;
    ctx->drawer.closing = true;
    int16_t sz = drawer_resolve_size(ctx, ctx->drawer.node, ctx->drawer.edge);
    egui_anim_start(ctx, ctx->drawer.node, EGUI_DRAWER_ANIM_TAG, ctx->drawer.anim_offset, sz,
                    duration_ms, EGUI_EASE_OUT_QUAD, drawer_anim_step, drawer_anim_close_done);
}

bool egui_drawer_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    if (!egui_drawer_is_open(ctx)) return false;
    const GuiNode *dn = &ctx->nodes[ctx->drawer.node];
    if (dn->w <= 0 || dn->h <= 0) return false;
    if (out_rect) {
        *out_rect = (GuiRect) { dn->x, dn->y, (int16_t)(dn->x + dn->w - 1),
                                (int16_t)(dn->y + dn->h - 1) };
    }
    return true;
}

int16_t egui_drawer_get_offset(const GuiCtx *ctx)
{
    if (!egui_drawer_is_open(ctx)) return 0;
    return ctx->drawer.anim_offset;
}
