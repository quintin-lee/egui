/*
 * egui_overlays.c - anchored Popover (TAG_POPOVER) and edge-sliding Drawer (TAG_DRAWER).
 *
 * Both are "modal" single-instance overlays: only one popover and only one
 * drawer can be open at a time (they live as ctx->popover / ctx->drawer,
 * not in per-node slot pools).  They are excluded from the main layout;
 * egui__overlays_layout() places them relative to the screen:
 *
 *   - Popover: an auto-placement floating panel anchored to another node.
 *     The requested side (top/bottom/left/right or AUTO) is resolved
 *     against the available screen space and the panel is clamped to stay
 *     on screen.  An optional pointer "arrow" (a 6 px filled triangle)
 *     connects the panel to the anchor center.  Opening moves focus into
 *     the popover subtree; closing restores focus to the node that had
 *     focus before it opened.
 *
 *   - Drawer: a panel that slides in from one screen edge and dims the
 *     rest of the screen with a backdrop (egui__paint_backdrop).  The
 *     slide position is animated by a per-node animation tagged
 *     EGUI_DRAWER_ANIM_TAG; egui_drawer_close_animated() runs the
 *     slide-out and finishes by calling egui_drawer_close().  A backdrop
 *     dismiss (when enabled) closes the drawer on a pointer down outside
 *     of it.
 */
#include "core/egui_internal.h"

#if EGUI_USE_POPOVER_DRAWER

/*
 * Tag used to register / stop the drawer slide animation
 * (EGUI_EASE_OUT_QUAD, on the drawer node, id 0x5101).
 */
#define EGUI_DRAWER_ANIM_TAG 0x5101u

/* ----- helpers ----- */

/*
 * Clamp an int32 into the int16 range (-32768..32767); the final
 * coordinate conversion used when egui__layout_node() receives computed
 * int32 values.
 */
static int16_t ov_clamp16(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

/*
 * `pct` percent of `base` (32-bit intermediate to avoid int16 overflow).
 * Used for CSS UNIT_PCT sizes against the screen dimensions.
 */
static int16_t ov_pct_of(int16_t base, int16_t pct)
{
    return (int16_t)(((int32_t)base * pct) / 100);
}

/*
 * Called from egui_new() to initialize both overlay singletons to the
 * closed state: no node/anchor/prev-focus, auto placement, bottom side,
 * arrow on, no callback; drawer edge left, backdrop-dismiss on, zero
 * slide offset, no animation.
 */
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

/*
 * Called from the node-removal path when node `idx` is destroyed.
 *
 * Popover side:
 *   - if `idx` is the open popover node, clear the whole popover state;
 *   - if `idx` was the anchor or the remembered prev-focus node, just
 *     clear that field (the popover itself may keep running).
 *
 * Drawer side:
 *   - if `idx` is the open drawer node, stop any running slide
 *     animation (EGUI_DRAWER_ANIM_TAG) and reset the whole drawer state;
 *   - otherwise, if `idx` was the remembered prev-focus node, clear it.
 */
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

/*
 * True when a popover is currently open: a non-NULL node id that is
 * still alive and is really a TAG_POPOVER node.
 */
bool egui_popover_is_open(const GuiCtx *ctx)
{
    if (!ctx || ctx->popover.node == EGUI_NULL_IDX) return false;
    if (!egui__node_alive(ctx, ctx->popover.node)) return false;
    return ctx->nodes[ctx->popover.node].tag == TAG_POPOVER;
}

/*
 * True when a drawer is currently open: a non-NULL node id that is still
 * alive and is really a TAG_DRAWER node.
 */
bool egui_drawer_is_open(const GuiCtx *ctx)
{
    if (!ctx || ctx->drawer.node == EGUI_NULL_IDX) return false;
    if (!egui__node_alive(ctx, ctx->drawer.node)) return false;
    return ctx->nodes[ctx->drawer.node].tag == TAG_DRAWER;
}

/*
 * The on-screen rect of the popover's anchor node.  When the anchor is
 * missing, dead, or has zero size, a degenerate 1x1 rect at the screen
 * center is returned so the caller can still place the panel.
 * Returns: a GuiRect {x1,y1,x2,y2} (inclusive).
 */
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

/*
 * Place the open popover on screen (called by egui__overlays_layout).
 *
 *   1. If the popover's CSS display is "none", hide its subtree and bail
 *      out.
 *   2. Resolve the panel size (pw, ph):
 *        - EGUI_SIZE_PINNED: use the node's own w/h.
 *        - CSS UNIT_PX / UNIT_PCT: fixed or screen-relative.
 *        - otherwise: auto-measure (content width/height), with a minimum
 *          of 120 px (desktop) and 48 px height.  Both are clamped to
 *          (screen - 16 px).
 *   3. Resolve the placement side.  AUTO picks the side with the most
 *      free space (bottom > top > right > left, each requiring the panel
 *      to fit in that space; the last resort falls back to the side with
 *      more vertical space).
 *   4. Compute the panel top-left: by default centered on the anchor
 *      center; a chosen side pins the panel against the anchor edge with
 *      a gap (8 px when an arrow is drawn, 4 px otherwise).
 *   5. Clamp the top-left to a 4 px screen margin on every side so the
 *      panel never leaves the screen.
 *   6. egui__layout_node() applies the final position and size.
 *
 * The resolved side is stored in ctx->popover.resolved_side so the paint
 * path knows where to draw the arrow.
 */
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
    // Arrow takes more room (8 px gap) than a plain anchor (4 px gap).
    int16_t gap = ctx->popover.show_arrow ? 8 : 4;
    uint8_t side = ctx->popover.placement;
    if (side > (uint8_t)EGUI_POPOVER_RIGHT) side = (uint8_t)EGUI_POPOVER_AUTO;

    if (side == (uint8_t)EGUI_POPOVER_AUTO) {
        // Free space on each side of the anchor, minus the 4 px screen
        // margin.  The first side that fits the panel (in that order)
        // wins; if none fits, the vertical side with more space wins.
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

    // Default position: centered on the anchor center.
    int32_t acx = ((int32_t)ar.x1 + ar.x2 + 1) / 2;
    int32_t acy = ((int32_t)ar.y1 + ar.y2 + 1) / 2;
    int32_t px = acx - pw / 2;
    int32_t py = acy - ph / 2;
    // Pin the panel against the chosen side of the anchor.
    if (side == (uint8_t)EGUI_POPOVER_BOTTOM) {
        py = (int32_t)ar.y2 + 1 + gap;
    } else if (side == (uint8_t)EGUI_POPOVER_TOP) {
        py = (int32_t)ar.y1 - gap - ph;
    } else if (side == (uint8_t)EGUI_POPOVER_LEFT) {
        px = (int32_t)ar.x1 - gap - pw;
    } else {
        px = (int32_t)ar.x2 + 1 + gap;
    }

    // Keep the panel at least 4 px away from the screen edges.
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

/*
 * Resolve the drawer panel thickness (pixels away from its edge).
 *
 * When ctx->drawer.size_px is 0 (or was reset), the size comes from the
 * drawer node's CSS:
 *   - EGUI_SIZE_PINNED: the node's own w/h.
 *   - UNIT_PX / UNIT_PCT on the relevant axis (width for horizontal
 *     edges, height for vertical edges).
 *   - otherwise: a default of 280 px (desktop) / 200 px (embedded) for
 *     horizontal drawers and 200 px (desktop) / 120 px (embedded) for
 *     vertical drawers.
 * The result is clamped to [24 px, screen - 16 px] (the whole screen
 * when screen < 32 px).
 * Returns: the drawer thickness in pixels.
 */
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

/*
 * Position the open drawer at its screen edge (called by
 * egui__overlays_layout).
 *
 * The panel thickness is drawer_resolve_size(); the current slide
 * progress is ctx->drawer.anim_offset (0 = fully open, thickness = fully
 * off-screen).  Depending on the edge:
 *   LEFT:  x = -off, w = sz, full height;
 *   RIGHT: x = sw - sz + off, w = sz, full height;
 *   TOP:   y = -off, h = sz, full width;
 *   BOTTOM:y = sh - sz + off, h = sz, full width.
 * A CSS display:none hides the drawer subtree and skips positioning.
 */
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

    int16_t x, y, w, h;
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

/*
 * Place the open drawer and the open popover on screen.  Called from the
 * layout pass after the main tree has been laid out, so the overlays can
 * be positioned relative to the (possibly moved) anchor node and the
 * full-screen backdrop.
 */
void egui__overlays_layout(GuiCtx *ctx)
{
    layout_drawer_node(ctx);
    layout_popover_node(ctx);
}

/*
 * Paint the open popover panel plus its optional pointer arrow.
 *
 * The panel is painted first (egui__paint_node walks its subtree).
 * When the arrow is enabled a 6 px filled triangle is drawn from the
 * panel edge towards the anchor center.  The arrow tip is clamped to
 * stay inside the panel (10 px from each edge) so a very small panel
 * still has a sensible arrow position.  The fill color is the panel's
 * CSS background (white when unset), so the arrow blends in with the
 * panel.
 */
void egui__popover_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_popover_is_open(ctx)) return;
    GuiIdx p = ctx->popover.node;
    const GuiNode *pn = &ctx->nodes[p];
    if (pn->w <= 0 || pn->h <= 0) return;

    CssComputed pst_sh;
    egui_resolve_style(ctx, pn, &pst_sh);
    if (pst_sh.display == 1 || pst_sh.opacity_inv == 255u) return;
    GuiRect pr_sh = { pn->x, pn->y, (int16_t)(pn->x + pn->w - 1), (int16_t)(pn->y + pn->h - 1) };
    if (pst_sh.opacity_inv <= 127u) {
        egui_draw_shadow_rrect(buf, stride, &tile, &tile, pr_sh, pst_sh.radius,
                               pst_sh.elevation > 0u ? pst_sh.elevation : 2u);
    }

    egui__paint_node(ctx, p, tile, tile, buf, stride);
    if (!ctx->popover.show_arrow) return;

    CssComputed pst;
    egui_resolve_style(ctx, pn, &pst);
    GuiColor fill_c = pst.has_bg ? pst.bg_color : EGUI_COL(0xFF, 0xFF, 0xFF);
#if EGUI_COLOR_DEPTH == 32
    if (pst_sh.opacity_inv > 0u) {
        uint32_t a = (((fill_c >> 24) & 0xFFu) * (uint32_t)(255u - pst_sh.opacity_inv) + 127u) / 255u;
        fill_c = (fill_c & 0x00FFFFFFu) | (a << 24);
    }
#endif
    GuiRect ar = popover_anchor_rect(ctx);
    int16_t acx = (int16_t)(((int32_t)ar.x1 + ar.x2) / 2);
    int16_t acy = (int16_t)(((int32_t)ar.y1 + ar.y2) / 2);
    // Keep the arrow tip at least 10 px inside the panel on every side.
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

    // The arrow is a 6 px tall/wide filled triangle.  Each row `r`
    // (from the panel edge outwards) spans `ah - 1 - r` pixels around
    // the center, i.e. the triangle narrows away from the panel.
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

/*
 * Paint the open drawer: first the full-screen backdrop (dims the
 * content behind), then the drawer panel on top.
 */
void egui__drawer_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_drawer_is_open(ctx)) return;
    egui__paint_backdrop(tile, buf, stride);
    egui__paint_node(ctx, ctx->drawer.node, tile, tile, buf, stride);
}

/*
 * Open a popover anchored to another node.
 * Params: popover_node - the TAG_POPOVER node to show;
 *         anchor_node  - the node the popover points at (may be NULL /
 *                        dead, in which case the screen center is used);
 *         placement    - preferred side (EGUI_POPOVER_AUTO picks the side
 *                        with the most free space);
 *         on_close     - optional callback fired from egui_popover_close().
 *
 * Opening a second popover closes any open popups first.  Focus moves to
 * the first focusable node in the popover; the node that had focus before
 * opening is remembered in ctx->popover.prev_focus and restored on close.
 * Side effects: relays the whole tree and invalidates the full screen.
 */
void egui_popover_open(GuiCtx *ctx, GuiIdx popover_node, GuiIdx anchor_node,
                       GuiPopoverPlacement placement,
                       void (*on_close)(GuiIdx popover_node, void *user))
{
    if (!ctx || !egui__node_alive(ctx, popover_node) ||
        ctx->nodes[popover_node].tag != TAG_POPOVER) {
        return;
    }
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    egui__clear_hover(ctx);
    GuiIdx replaced_node = EGUI_NULL_IDX;
    void (*replaced_cb)(GuiIdx, void *) = (void (*)(GuiIdx, void *))0;
    if (ctx->popover.node == EGUI_NULL_IDX) {
        ctx->popover.prev_focus = ctx->focused_node;
    } else if (ctx->popover.node != popover_node) {
        replaced_node = ctx->popover.node;
        replaced_cb = ctx->popover.on_close;
    }
    ctx->popover.node = popover_node;
    ctx->popover.anchor = egui__node_alive(ctx, anchor_node) ? anchor_node : EGUI_NULL_IDX;
    ctx->popover.placement = (uint8_t)placement;
    ctx->popover.show_arrow = true;
    ctx->popover.on_close = on_close;
    if (replaced_cb) replaced_cb(replaced_node, ctx->user_data);
    // Drop any in-flight pointer state so the new popup does not
    // inherit a pressed/touch node from the closed one.
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx first = egui_focus_next_from(ctx, EGUI_NULL_IDX);
    egui__set_focus(ctx, first);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

/*
 * Close the open popover.
 * Restores focus to the node that had focus before the popover opened
 * (when still focusable), drops in-flight pointer state, relays and
 * invalidates the full screen, and fires the on_close callback with the
 * closed popover node.  No-op when no popover is open.
 */
void egui_popover_close(GuiCtx *ctx)
{
    if (!egui_popover_is_open(ctx)) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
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
    GuiIdx next_f = egui__is_focusable(ctx, prev_f)
                        ? prev_f
                        : ((egui_modal_is_open(ctx) || egui_drawer_is_open(ctx))
                               ? egui_focus_next_from(ctx, EGUI_NULL_IDX)
                               : EGUI_NULL_IDX);
    egui__set_focus(ctx, next_f);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(closed, ctx->user_data);
}

/*
 * Toggle the pointer arrow of the open popover.  No-op when the value is
 * unchanged.  Changing it re-relays (the arrow changes the layout gap
 * and screen clamp) and repaints the full screen when a popover is open.
 */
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

/*
 * Get the on-screen rect of the open popover ({x1,y1,x2,y2} inclusive).
 * Returns: false when no popover is open or the panel has zero size;
 *          otherwise writes *out_rect (when non-NULL) and returns true.
 */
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

/*
 * Per-frame step of the drawer slide animation.
 * `value` is the current animation value (0 = fully open, thickness =
 * fully off-screen; see egui_anim_start() calls below).  It is written
 * to ctx->drawer.anim_offset, the drawer is re-positioned, and the full
 * screen is invalidated.  No-ops when the drawer node was destroyed
 * while the animation was still running.
 */
static void drawer_anim_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    (void)user;
    if (!ctx || ctx->drawer.node != node) return;
    ctx->drawer.anim_offset = (int16_t)(value < 0 ? 0 : value);
    layout_drawer_node(ctx);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

/*
 * Done-callback of the slide-OUT animation: when the animation finishes
 * (offset reached the fully-closed value) the drawer is finally closed
 * with egui_drawer_close().  No-ops when the drawer node was destroyed
 * while the animation was still running.
 */
static void drawer_anim_close_done(GuiCtx *ctx, GuiIdx node, void *user)
{
    (void)user;
    if (!ctx || ctx->drawer.node != node) return;
    egui_drawer_close(ctx);
}

/*
 * Shared implementation of egui_drawer_open() / egui_drawer_open_animated().
 *
 * Params: drawer_node    - the TAG_DRAWER node to show;
 *         edge           - which screen edge the panel slides in from;
 *         size_px        - panel thickness in pixels (0 = resolve from
 *                          the node's CSS / defaults, see
 *                          drawer_resolve_size);
 *         dismiss_backdrop- when true, a pointer down outside the panel
 *                          (on the dimmed backdrop) closes the drawer;
 *         duration_ms    - 0 = instant open (offset 0), otherwise the
 *                          slide-in animation duration;
 *         on_close       - optional callback fired from
 *                          egui_drawer_close().
 *
 * Opening a second drawer stops any animation of the old one and, when
 * replacing a *different* drawer, keeps the original prev-focus so
 * focus returns to the right node later.  Focus moves to the first
 * focusable node in the drawer.  For an animated open, the drawer starts
 * fully off-screen (offset = thickness) and slides in over `duration_ms`
 * with EGUI_EASE_OUT_QUAD.  Side effects: relays the tree, invalidates
 * the full screen.
 */
static void drawer_open_common(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                               bool dismiss_backdrop, uint16_t duration_ms,
                               void (*on_close)(GuiIdx drawer_node, void *user))
{
    if (!ctx || !egui__node_alive(ctx, drawer_node) ||
        ctx->nodes[drawer_node].tag != TAG_DRAWER) {
        return;
    }
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    egui__clear_hover(ctx);
    // When replacing a different drawer, stop its animation and capture its on_close; when
    // opening the very first drawer, remember who had focus.
    GuiIdx replaced_drawer = EGUI_NULL_IDX;
    void (*replaced_cb)(GuiIdx, void *) = (void (*)(GuiIdx, void *))0;
    if (ctx->drawer.node != EGUI_NULL_IDX && ctx->drawer.node != drawer_node) {
        replaced_drawer = ctx->drawer.node;
        replaced_cb = ctx->drawer.on_close;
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
    // Animated open starts fully off-screen; instant open sits fully in.
    ctx->drawer.anim_offset = (duration_ms > 0u) ? resolved : 0;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx first = egui_focus_next_from(ctx, EGUI_NULL_IDX);
    egui__set_focus(ctx, first);
    if (duration_ms > 0u) {
        if (!egui_anim_start(ctx, drawer_node, EGUI_DRAWER_ANIM_TAG, resolved, 0, duration_ms,
                             EGUI_EASE_OUT_QUAD, drawer_anim_step, (GuiAnimDoneFn)0)) {
            ctx->drawer.anim_offset = 0;
            if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
        }
    } else {
        egui_anim_stop(ctx, drawer_node, EGUI_DRAWER_ANIM_TAG);
    }
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (replaced_cb) replaced_cb(replaced_drawer, ctx->user_data);
}

/*
 * Open a drawer instantly (no slide animation): the panel appears fully
 * in place on its edge.  See drawer_open_common() for the parameter
 * semantics.
 */
void egui_drawer_open(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                      bool dismiss_backdrop, void (*on_close)(GuiIdx drawer_node, void *user))
{
    drawer_open_common(ctx, drawer_node, edge, size_px, dismiss_backdrop, 0u, on_close);
}

/*
 * Open a drawer with a slide-in animation of `duration_ms` (EGUI_EASE_OUT_QUAD).
 * The panel starts fully off-screen and glides in over the duration.  See
 * drawer_open_common() for the parameter semantics.
 */
void egui_drawer_open_animated(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                               bool dismiss_backdrop, uint16_t duration_ms,
                               void (*on_close)(GuiIdx drawer_node, void *user))
{
    drawer_open_common(ctx, drawer_node, edge, size_px, dismiss_backdrop, duration_ms, on_close);
}

/*
 * Close the open drawer immediately.
 *
 * Stops any running slide animation, resets the whole drawer state,
 * restores focus to the node that had focus before the drawer opened
 * (when still focusable), drops in-flight pointer state, relays the
 * tree and invalidates the full screen, then fires the on_close
 * callback with the closed drawer node.  No-op when no drawer is open.
 */
void egui_drawer_close(GuiCtx *ctx)
{
    if (!egui_drawer_is_open(ctx)) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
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
    GuiIdx next_f = egui__is_focusable(ctx, prev_f)
                        ? prev_f
                        : (egui_modal_is_open(ctx)
                               ? egui_focus_next_from(ctx, EGUI_NULL_IDX)
                               : EGUI_NULL_IDX);
    egui__set_focus(ctx, next_f);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(closed, ctx->user_data);
}

/*
 * Close the open drawer with a slide-OUT animation of `duration_ms`.
 * The animation runs from the current offset to the fully-closed
 * position (thickness) with EGUI_EASE_OUT_QUAD, stepping through
 * drawer_anim_step() and finishing in drawer_anim_close_done(), which
 * calls egui_drawer_close().
 *
 * duration_ms == 0 is a shortcut to egui_drawer_close().  A second
 * call while a close animation is already in flight is ignored
 * (ctx->drawer.closing guard).
 */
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
    if (!egui_anim_start(ctx, ctx->drawer.node, EGUI_DRAWER_ANIM_TAG, ctx->drawer.anim_offset, sz,
                         duration_ms, EGUI_EASE_OUT_QUAD, drawer_anim_step,
                         drawer_anim_close_done)) {
        ctx->drawer.closing = false;
        egui_drawer_close(ctx);
    }
}

/*
 * Get the on-screen rect of the open drawer ({x1,y1,x2,y2} inclusive),
 * which follows the current slide position during an animation.
 * Returns: false when no drawer is open or its size is zero; otherwise
 *          writes *out_rect (when non-NULL) and returns true.
 */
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

/*
 * Current slide offset of the open drawer (pixels the panel has moved
 * towards its closed edge; 0 = fully open, thickness = fully
 * off-screen).  Returns 0 when no drawer is open.
 */
int16_t egui_drawer_get_offset(const GuiCtx *ctx)
{
    if (!egui_drawer_is_open(ctx)) return 0;
    return ctx->drawer.anim_offset;
}

#else
typedef int egui_disabled_tu_overlays_t;
#endif /* EGUI_USE_POPOVER_DRAWER */
