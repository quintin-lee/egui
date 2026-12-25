/*
 * egui_draw.c - tile rasterizer, node tree traversal, and render loop.
 */
#include "core/egui_internal.h"
#if EGUI_DESKTOP
#include <stdio.h>
#endif

static void paint_node_a(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds, GuiColor *buf,
                         int16_t stride, uint8_t parent_alpha);

#if EGUI_COLOR_DEPTH == 32
/**
 * Multiply the alpha channel of 32-bit ARGB color `c` by opacity factor `alpha` `[0..255]`.
 * @param c      Source ARGB8888 color.
 * @param alpha  Inherited opacity multiplier `[0..255]`.
 * @return       Color with scaled alpha channel and unchanged RGB bytes.
 */
static GuiColor scale_color_alpha(GuiColor c, uint8_t alpha)
{
    uint8_t a = (uint8_t)((c >> 24) & 0xFFu);
    uint8_t na = (uint8_t)(((uint16_t)a * alpha + 127u) / 255u);
    return (c & 0x00FFFFFFu) | ((GuiColor)na << 24);
}
#endif

#if EGUI_DESKTOP
/**
 * Paint a 1px rectangular debug wireframe around `nb` clipped to `clip`.
 * Draws top/bottom horizontal bars plus non-overlapping left/right vertical segments.
 * @param buf, stride, tile, clip  Target tile surface and clip rect.
 * @param nb                       Rectangle to outline.
 * @param c                        ARGB wireframe color.
 */
static void debug_draw_outline(GuiColor *buf, int16_t stride, const GuiRect *tile,
                               const GuiRect *clip, GuiRect nb, GuiColor c)
{
    if (nb.x2 < nb.x1 || nb.y2 < nb.y1) return;
    egui_draw_rect(buf, stride, tile, clip, (GuiRect){nb.x1, nb.y1, nb.x2, nb.y1}, c);
    if (nb.y2 > nb.y1) {
        egui_draw_rect(buf, stride, tile, clip, (GuiRect){nb.x1, nb.y2, nb.x2, nb.y2}, c);
    }
    if (nb.y2 - nb.y1 > 1) {
        int16_t iy1 = (int16_t)(nb.y1 + 1);
        int16_t iy2 = (int16_t)(nb.y2 - 1);
        egui_draw_rect(buf, stride, tile, clip, (GuiRect){nb.x1, iy1, nb.x1, iy2}, c);
        if (nb.x2 > nb.x1) {
            egui_draw_rect(buf, stride, tile, clip, (GuiRect){nb.x2, iy1, nb.x2, iy2}, c);
        }
    }
}

/**
 * Paint post-pass debug overlays (`EGUI_DEBUG_DIRTY` rect outline and `EGUI_DEBUG_HUD`
 * top-right telemetry badge showing live nodes, hover/focus IDs, dirty size, GPU/SW mode).
 * @param ctx      Context with active `debug_flags`.
 * @param buf      Target tile buffer.
 * @param stride   Tile row stride.
 * @param tile     Tile bounds in screen space.
 * @param dirty_r  Dirty rectangle currently being rasterized.
 */
static void debug_draw_overlay(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, GuiRect dirty_r)
{
    if (!ctx || !tile || ctx->debug_flags == 0u) return;
    GuiRect tclip = *tile;
    if (tclip.x1 < 0) tclip.x1 = 0;
    if (tclip.y1 < 0) tclip.y1 = 0;
    if (tclip.x2 >= ctx->hal.screen_w) tclip.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (tclip.y2 >= ctx->hal.screen_h) tclip.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (tclip.x2 < tclip.x1 || tclip.y2 < tclip.y1) return;
    if (ctx->debug_flags & EGUI_DEBUG_DIRTY) {
        debug_draw_outline(buf, stride, tile, &tclip, dirty_r, 0xCCFF4466u);
    }
    if (ctx->debug_flags & EGUI_DEBUG_HUD) {
        uint16_t live = 0u;
        for (uint16_t i = 0u; i < ctx->node_count; i++) {
            if (!(ctx->nodes[i].reserved & EGUI_NODE_FREE)) live++;
        }
        char msg[128];
        int32_t dw = (int32_t)dirty_r.x2 - dirty_r.x1 + 1;
        int32_t dh = (int32_t)dirty_r.y2 - dirty_r.y1 + 1;
        if (dw < 0) dw = 0;
        if (dh < 0) dh = 0;
        int hov = (ctx->hovered_node == EGUI_NULL_IDX) ? -1 : (int)ctx->hovered_node;
        int foc = (ctx->focused_node == EGUI_NULL_IDX) ? -1 : (int)ctx->focused_node;
        (void)snprintf(msg, sizeof(msg), "HUD  n:%u/%u  hov:%d  foc:%d  dirty:%dx%d  %s",
                       (unsigned)live, (unsigned)EGUI_MAX_NODES, hov, foc, (int)dw, (int)dh,
                       ctx->render_backend ? "GPU" : "SW");
        int16_t tw = 0, th = 0;
        egui_measure_text(ctx, msg, 11u, &tw, &th);
        int16_t pw = (int16_t)(tw + 16);
        if (pw < 160) pw = 160;
        if (pw > (int16_t)(ctx->hal.screen_w - 16)) pw = (int16_t)(ctx->hal.screen_w - 16);
        int16_t ph = (int16_t)(th + 10);
        if (ph < 22) ph = 22;
        if (pw > 24 && ctx->hal.screen_h > ph + 16) {
            GuiRect box = {(int16_t)(ctx->hal.screen_w - 8 - pw), 8,
                           (int16_t)(ctx->hal.screen_w - 9), (int16_t)(8 + ph - 1)};
            egui_draw_rrect(buf, stride, tile, &tclip, box, 6u, 0xD811141Au);
            debug_draw_outline(buf, stride, tile, &tclip, box, 0x9938BDF8u);
            GuiRect tbox = {(int16_t)(box.x1 + 8), (int16_t)(box.y1 + 4), (int16_t)(box.x2 - 8),
                            (int16_t)(box.y2 - 4)};
            egui_paint_str_in_rect(ctx, buf, stride, tile, &tclip, tbox, msg, 11u, 0xFFF1F5F9u,
                                   TEXT_ALIGN_LEFT);
        }
    }
}
#endif

/**
 * Convenience wrapper painting a subtree starting at opaque root alpha (`255`).
 * @param ctx, idx, tile, clip_bounds, buf, stride  Forwarded to `paint_node_a`.
 */
static void paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds, GuiColor *buf,
                       int16_t stride)
{
    paint_node_a(ctx, idx, tile, clip_bounds, buf, stride, 255u);
}

/*
 * egui__paint_node - public entry: paint one node into a tile.
 *
 * Same parameters as paint_node; delegates to it.  Ports use this for
 * partial repaints of a single node's tile.
 */
void egui__paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds, GuiColor *buf,
                      int16_t stride)
{
    paint_node(ctx, idx, tile, clip_bounds, buf, stride);
}

/*
 * has_bound_input - does an editable-text slot bound to this node exist?
 *
 * ctx: context (used in the non-desktop path to scan ctx->inputs).
 * idx: the node index.
 * n: the node (desktop builds bind inputs directly on the node).
 *
 * Desktop: n->input_slot is valid when below EGUI_MAX_INPUTS.  Embedded
 * (non-desktop) builds have no per-node input field, so the answer comes
 * from scanning ctx->inputs for a slot whose node field is idx with a live
 * buffer.
 */
static bool has_bound_input(const GuiCtx *ctx, GuiIdx idx, const GuiNode *n)
{
#if EGUI_DESKTOP
    (void)ctx;
    (void)idx;
    return n->input_slot < EGUI_MAX_INPUTS;
#else
    (void)n;
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx && ctx->inputs[i].buf) return true;
    }
    return false;
#endif
}

/*
 * paint_node - paint one node (and its descendants) into a tile.
 *
 * ctx: context (node tree, styles, widget state).
 * idx: node index to paint.
 * tile: tile being rendered; every write is bounded by the tile.
 * clip_bounds: global clip window for this node's subtree (the caller's
 *      clip; a scrolling container passes its content viewport).
 * buf, stride: tile buffer and row pitch.
 *
 * Dispatch on n->tag: each widget tag has a dedicated paint_* function
 * (checkbox, slider, list, ...); tags owned by other translation units
 * (splitter, accordion, tree, textarea, keyboard, roller, pageview, arc,
 * led, chart, gauge, combobox, datepicker, colorpicker, segmented, chip,
 * breadcrumb, pagination, gridview, richtext) call their public
 * egui__<tag>_paint.  A plain TAG_INPUT with a bound input slot paints the
 * editable text via egui_paint_input; anything else with n->text paints
 * the label via egui_paint_text_ex; a bare node with bg/border only gets
 * the frame.
 *
 * Children: in-flow children are painted before absolutely positioned ones
 * (z-order); modal/popover/drawer children are skipped here — they belong to
 * the overlay pass in egui_render_rect.  The child clip is the container's
 * content viewport when overflow is hidden (or the pageview viewport), so
 * scrollable content clips at the container edge.  Desktop overflow-hidden
 * nodes get their scrollbar overlays painted last (paint_scrollbar).
 *
 * No-op when the node is hidden (w/h <= 0, i.e. display:none or unsized) or
 * when its resolved style says display == 1 (hidden).
 */
/* O(1) widget paint dispatch table indexed by GuiTag. */
static const EguiWidgetPaintFn k_widget_paint_ops[TAG_CUSTOM + 1u] = {
    [TAG_DIVIDER] = egui__divider_paint,
    [TAG_CHECKBOX] = egui__checkbox_paint,
    [TAG_RADIO] = egui__radio_paint,
    [TAG_SWITCH] = egui__switch_paint,
    [TAG_PROGRESS] = egui__progress_paint,
    [TAG_SLIDER] = egui__slider_paint,
    [TAG_SELECT] = egui__select_paint,
    [TAG_IMAGE] = egui__image_paint,
#if EGUI_USE_TABS
    [TAG_TABS] = egui__tabs_paint,
#endif
    [TAG_SPINBOX] = egui__spinbox_paint,
    [TAG_CANVAS] = egui__canvas_paint,
    [TAG_SPINNER] = egui__spinner_paint,
#if EGUI_USE_LIST
    [TAG_LIST] = egui__list_paint,
#endif
#if EGUI_USE_MENU
    [TAG_MENUBAR] = egui__menubar_paint,
#endif
#if EGUI_USE_SPLITTER
    [TAG_SPLITTER] = egui__splitter_paint,
#endif
#if EGUI_USE_ACCORDION
    [TAG_ACCORDION] = egui__accordion_paint,
#endif
#if EGUI_USE_TREE
    [TAG_TREE] = egui__tree_paint,
#endif
#if EGUI_USE_TEXTAREA
    [TAG_TEXTAREA] = egui__textarea_paint,
#endif
#if EGUI_USE_KEYBOARD
    [TAG_KEYBOARD] = egui__keyboard_paint,
#endif
#if EGUI_USE_ROLLER
    [TAG_ROLLER] = egui__roller_paint,
#endif
#if EGUI_USE_PAGEVIEW
    [TAG_PAGEVIEW] = egui__pageview_paint,
#endif
#if EGUI_USE_ARC_LED
    [TAG_ARC] = egui__arc_paint,
    [TAG_LED] = egui__led_paint,
#endif
#if EGUI_USE_CHART
    [TAG_CHART] = egui__chart_paint,
#endif
#if EGUI_USE_GAUGE
    [TAG_GAUGE] = egui__gauge_paint,
#endif
#if EGUI_USE_COMBOBOX
    [TAG_COMBOBOX] = egui__combobox_paint,
#endif
#if EGUI_USE_PICKERS
    [TAG_DATEPICKER] = egui__datepicker_paint,
    [TAG_COLORPICKER] = egui__colorpicker_paint,
#endif
#if EGUI_USE_NAV
    [TAG_SEGMENTED] = egui__segmented_paint,
    [TAG_CHIP] = egui__chip_paint,
    [TAG_BREADCRUMB] = egui__breadcrumb_paint,
    [TAG_PAGINATION] = egui__pagination_paint,
#endif
#if EGUI_USE_GRIDVIEW
    [TAG_GRIDVIEW] = egui__gridview_paint,
#endif
#if EGUI_USE_RICHTEXT
    [TAG_RICHTEXT] = egui__richtext_paint,
#endif
#if EGUI_USE_DOCVIEW
    [TAG_DOCVIEW] = egui__docview_paint,
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    [TAG_CUSTOM] = egui__custom_paint,
#endif
};

EGUI_STATIC_ASSERT(TAG_CUSTOM + 1u == TAG_COUNT, "TAG_CUSTOM must remain the last tag or update "
                                                 "k_widget_paint_ops");
EGUI_STATIC_ASSERT(sizeof(k_widget_paint_ops) / sizeof(k_widget_paint_ops[0]) == TAG_COUNT, "k_"
                                                                                            "widget"
                                                                                            "_paint"
                                                                                            "_ops "
                                                                                            "size "
                                                                                            "must "
                                                                                            "match "
                                                                                            "TAG_"
                                                                                            "COUN"
                                                                                            "T");

/**
 * Recursively paint node `idx` and its children with cascaded inherited opacity `parent_alpha`.
 * Resolves `CssComputed`, skips `display:none` / zero-size subtrees, draws background/border,
 * dispatches widget-specific paint via `k_widget_paint_ops[n->tag]`, then recurses into
 * in-flow children before `POS_ABS` children while deferring overlay tags to the overlay pass.
 * @param ctx           Context owning nodes and stylesheets.
 * @param idx           Node index to paint.
 * @param tile          Current tile buffer rectangle.
 * @param clip_bounds   Effective clip rect inherited from ancestor viewports.
 * @param buf           Tile pixel buffer.
 * @param stride        Tile row stride in pixels.
 * @param parent_alpha  Accumulated ancestor opacity `[0..255]` (`255` = fully opaque).
 */
static void paint_node_a(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds, GuiColor *buf,
                         int16_t stride, uint8_t parent_alpha)
{
    GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return; /* hidden (display:none) or unsized */
    GuiRect nb = {n->x, n->y, egui__clamp_i16((int32_t)n->x + n->w - 1),
                  egui__clamp_i16((int32_t)n->y + n->h - 1)};
    GuiRect clip;
    bool visible = egui__rect_intersect(nb, clip_bounds, &clip);

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return;

    uint8_t self_alpha = (uint8_t)(255u - st.opacity_inv);
    uint8_t eff_alpha = (uint8_t)(((uint16_t)parent_alpha * self_alpha + 127u) / 255u);
    if (eff_alpha == 0u) return;
    if (eff_alpha < 255u) {
#if EGUI_COLOR_DEPTH == 32
        st.bg_color = scale_color_alpha(st.bg_color, eff_alpha);
        st.text_color = scale_color_alpha(st.text_color, eff_alpha);
        st.border_color = scale_color_alpha(st.border_color, eff_alpha);
#endif
        st.opacity_inv = (uint8_t)(255u - eff_alpha);
    }

    if (st.elevation > 0u && n->tag != TAG_MODAL && n->tag != TAG_POPOVER && eff_alpha >= 128u) {
        egui_draw_shadow_rrect(buf, stride, &tile, &clip_bounds, nb, st.radius, st.elevation);
    }

    if (visible) {
        EguiWidgetPaintFn pfn =
            (n->tag <= TAG_CUSTOM) ? k_widget_paint_ops[n->tag] : (EguiWidgetPaintFn)0;
        if (pfn) {
            pfn(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else {
            if (st.has_bg) egui__paint_background(ctx, buf, stride, &clip, &nb, &st, &tile);
            if (st.border_w) egui__paint_border(buf, stride, &clip, &nb, &st, &tile);
            if (n->tag == TAG_INPUT && has_bound_input(ctx, idx, n)) {
                egui_paint_input(ctx, buf, stride, &tile, &clip, n, &st);
            } else {
#if EGUI_DESKTOP
                if (n->icon != EGUI_ICON_NONE) {
                    int16_t ins_x = (int16_t)(st.pad_x + st.border_w);
                    int16_t ins_y = (int16_t)(st.pad + st.border_w);
                    int16_t cw = (int16_t)(n->w - ins_x * 2);
                    int16_t ch = (int16_t)(n->h - ins_y * 2);
                    if (n->text && n->text[0]) {
                        GuiRect ibox = {(int16_t)(n->x + ins_x + 1),
                                        (int16_t)(n->y + ins_y + (ch - 14) / 2),
                                        (int16_t)(n->x + ins_x + 14),
                                        (int16_t)(n->y + ins_y + (ch - 14) / 2 + 13)};
                        egui_paint_icon(buf, stride, &tile, &clip, ibox, (GuiIconId)n->icon,
                                        st.text_color);
                        GuiNode tn = *n;
                        tn.x = (int16_t)(n->x + 16);
                        tn.w = (int16_t)(n->w > 16 ? n->w - 16 : 0);
                        if (tn.w > 0) egui_paint_text_ex(ctx, buf, stride, &tile, &clip, &tn, &st);
                    } else if (cw >= 8 && ch >= 8) {
                        GuiRect ibox = {(int16_t)(n->x + ins_x), (int16_t)(n->y + ins_y),
                                        (int16_t)(n->x + n->w - 1 - ins_x),
                                        (int16_t)(n->y + n->h - 1 - ins_y)};
                        egui_paint_icon(buf, stride, &tile, &clip, ibox, (GuiIconId)n->icon,
                                        st.text_color);
                    }
                } else if (n->text) {
                    egui_paint_text_ex(ctx, buf, stride, &tile, &clip, n, &st);
                }
#else
                if (n->text) egui_paint_text_ex(ctx, buf, stride, &tile, &clip, n, &st);
#endif
            }
        }
    }

    GuiRect child_clip = clip_bounds;
    bool children_clipped = false;
#if EGUI_USE_PAGEVIEW
    if (n->tag == TAG_PAGEVIEW) {
        GuiRect pv_rect;
        if (!egui__pageview_content_rect(ctx, idx, &pv_rect)) {
            children_clipped = true;
        } else {
            children_clipped = !egui__rect_intersect(clip_bounds, pv_rect, &child_clip);
        }
    } else
#endif
        if (st.overflow != OVERFLOW_VISIBLE) {
        int16_t ins_x = (int16_t)(st.pad_x + st.border_w);
        int16_t ins_y = (int16_t)(st.pad + st.border_w);
        GuiRect inner = {egui__clamp_i16((int32_t)n->x + ins_x),
                         egui__clamp_i16((int32_t)n->y + ins_y),
                         egui__clamp_i16((int32_t)n->x + n->w - 1 - ins_x),
                         egui__clamp_i16((int32_t)n->y + n->h - 1 - ins_y)};
        children_clipped = !egui__rect_intersect(clip_bounds, inner, &child_clip);
    }

    if (!children_clipped) {
        /* in-flow children first, then absolutely positioned overlays on top */
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            uint8_t ctag = ctx->nodes[c].tag;
            if (ctag == TAG_MODAL || ctag == TAG_POPOVER || ctag == TAG_DRAWER) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display != 1 && cst.position != POS_ABSOLUTE) {
                paint_node_a(ctx, c, tile, child_clip, buf, stride, eff_alpha);
            }
        }
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            uint8_t ctag = ctx->nodes[c].tag;
            if (ctag == TAG_MODAL || ctag == TAG_POPOVER || ctag == TAG_DRAWER) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display != 1 && cst.position == POS_ABSOLUTE) {
                paint_node_a(ctx, c, tile, child_clip, buf, stride, eff_alpha);
            }
        }
    }

#if EGUI_DESKTOP
    if (visible && st.overflow != OVERFLOW_VISIBLE) {
        egui__scrollbar_paint(ctx, idx, buf, stride, &tile, &clip_bounds);
    }
    if (visible && (ctx->debug_flags & EGUI_DEBUG_BOUNDS)) {
        GuiColor bc = (idx == ctx->focused_node)          ? 0xCCFFAA00u
                      : (idx == ctx->hovered_node)        ? 0xCC00DDFFu
                      : (n->first_child != EGUI_NULL_IDX) ? 0x7744DD88u
                                                          : 0x774488FFu;
        debug_draw_outline(buf, stride, &tile, &clip_bounds, nb, bc);
    }
#endif
}

/*
 * egui_render_rect - render a screen sub-rect into a ping-pong tile pair
 * (public API, per-tile pipeline).
 *
 * ctx: context; a pending relayout is executed first (egui_layout).
 * r: screen region to repaint, inclusive; it is clamped into the screen
 *      bounds — a region that misses the screen entirely is a no-op.
 * tile_bufs: two tile buffers of EGUI_TILE_H rows, stride = r width; the
 *      buffers are ping-ponged (buf_idx ^= 1) so the HAL flush can double-
 *      buffer.
 *
 * Per tile row band: when the root is not opaque+square-cornered covering
 * the band, the band is cleared to black first (semi-transparent roots must
 * not show stale tile data underneath).  Then the node tree is painted
 * (paint_node on the root, clipped to the tile), followed by every open
 * overlay in z-order: drawer, modal, popover, message box, select popup,
 * combobox popup, menu, tooltip, toast.  Each band ends with
 * ctx->hal.flush_cb(&tile, buf) so the port can upload/merge the tile.
 */
void egui_render_rect(GuiCtx *ctx, GuiRect r, GuiColor *tile_bufs[2])
{
    if (!ctx || ctx->root == EGUI_NULL_IDX || !egui__node_alive(ctx, ctx->root)) return;
    if (ctx->relayout) egui_layout(ctx);
    if (r.x1 < 0) r.x1 = 0;
    if (r.y1 < 0) r.y1 = 0;
    if (r.x2 >= ctx->hal.screen_w) r.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (r.y2 >= ctx->hal.screen_h) r.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (r.x1 > r.x2 || r.y1 > r.y2) return;

    const GuiNode *rnode = &ctx->nodes[ctx->root];
    CssComputed root_st;
    egui_resolve_style(ctx, rnode, &root_st);
    bool root_opaque_color = root_st.has_bg && (root_st.opacity_inv == 0u);
#if EGUI_COLOR_DEPTH == 32
    root_opaque_color = root_opaque_color && (((root_st.bg_color >> 24) & 0xFFu) == 0xFFu);
#endif
    bool root_opaque_full =
        (root_st.display == 0 && root_opaque_color && root_st.radius == 0 && rnode->x <= r.x1 &&
         rnode->y <= r.y1 && rnode->x + rnode->w - 1 >= r.x2 && rnode->y + rnode->h - 1 >= r.y2);

    int16_t stride = (int16_t)(r.x2 - r.x1 + 1);
    GuiRect loop_r = r;
#if EGUI_DESKTOP
    uint16_t scale_q8 = (ctx->dpi_scale_q8 > 256u) ? ctx->dpi_scale_q8 : 256u;
    if (ctx->render_backend) {
        GuiRect full = {0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1)};
        if (full.x2 >= full.x1 && full.y2 >= full.y1) {
            static GuiColor gpu_dummy_px = 0u;
            const GuiRenderBackend *prev_gpu = egui__gpu_backend();
            uint16_t prev_gpu_s = egui__gpu_scale_q8();
            if (ctx->render_backend->begin_frame) {
                ctx->render_backend->begin_frame(ctx->render_backend->user, ctx->hal.screen_w,
                                                 ctx->hal.screen_h, scale_q8);
            }
            egui__gpu_begin_frame(ctx->render_backend, scale_q8);
            paint_node(ctx, ctx->root, full, full, &gpu_dummy_px, 1);
#if EGUI_USE_POPOVER_DRAWER
            if (egui_drawer_is_open(ctx)) egui__drawer_paint(ctx, full, &gpu_dummy_px, 1);
#endif
            if (egui_modal_is_open(ctx)) egui__modal_overlay_paint(ctx, full, &gpu_dummy_px, 1);
#if EGUI_USE_POPOVER_DRAWER
            if (egui_popover_is_open(ctx)) egui__popover_paint(ctx, full, &gpu_dummy_px, 1);
#endif
            if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
                egui__select_popup_paint(ctx, ctx->open_select, full, &gpu_dummy_px, 1);
            }
#if EGUI_USE_COMBOBOX
            if (egui__combobox_has_popup(ctx))
                egui__combobox_paint_popup(ctx, full, &gpu_dummy_px, 1);
#endif
#if EGUI_USE_OVERLAYS
            if (egui_autocomplete_is_open(ctx))
                egui__autocomplete_paint(ctx, full, &gpu_dummy_px, 1);
#endif
#if EGUI_USE_MENU
            if (egui_menu_is_open(ctx)) egui__menu_paint(ctx, full, &gpu_dummy_px, 1);
#endif
#if EGUI_USE_OVERLAYS
            if (egui_cmdpalette_is_open(ctx)) egui__cmdpalette_paint(ctx, full, &gpu_dummy_px, 1);
#endif
            if (egui_msgbox_is_open(ctx)) egui__msgbox_paint(ctx, full, &gpu_dummy_px, 1);
            if (ctx->tooltip_node != EGUI_NULL_IDX)
                egui__tooltip_paint(ctx, full, &gpu_dummy_px, 1);
            if (egui_dnd_is_active(ctx)) egui__dnd_paint(ctx, full, &gpu_dummy_px, 1);
            if (egui_toast_is_visible(ctx)) egui__toast_paint(ctx, full, &gpu_dummy_px, 1);
            debug_draw_overlay(ctx, &gpu_dummy_px, 1, &full, r);
            if (prev_gpu)
                egui__gpu_begin_frame(prev_gpu, prev_gpu_s);
            else
                egui__gpu_end_frame();
            if (ctx->render_backend->end_frame) {
                ctx->render_backend->end_frame(ctx->render_backend->user);
            }
        }
        return;
    }
    if (scale_q8 > 256u) {
        int16_t phys_w = (int16_t)(((int32_t)ctx->hal.screen_w * scale_q8 + 128) >> 8);
        int16_t phys_h = (int16_t)(((int32_t)ctx->hal.screen_h * scale_q8 + 128) >> 8);
        loop_r.x1 = (int16_t)(((int32_t)r.x1 * scale_q8 + 128) >> 8);
        loop_r.y1 = (int16_t)(((int32_t)r.y1 * scale_q8 + 128) >> 8);
        loop_r.x2 = (int16_t)((((int32_t)(r.x2 + 1) * scale_q8 + 128) >> 8) - 1);
        loop_r.y2 = (int16_t)((((int32_t)(r.y2 + 1) * scale_q8 + 128) >> 8) - 1);
        if (loop_r.x1 < 0) loop_r.x1 = 0;
        if (loop_r.y1 < 0) loop_r.y1 = 0;
        if (loop_r.x2 >= phys_w) loop_r.x2 = (int16_t)(phys_w - 1);
        if (loop_r.y2 >= phys_h) loop_r.y2 = (int16_t)(phys_h - 1);
        if (loop_r.x1 > loop_r.x2 || loop_r.y1 > loop_r.y2) return;
        stride = (int16_t)(loop_r.x2 - loop_r.x1 + 1);
    }
#endif
    if (!tile_bufs || !tile_bufs[0] || !tile_bufs[1] || !ctx->hal.flush_cb) return;
    int buf_idx = (int)(ctx->tile_buf_idx & 1u);
#if EGUI_DESKTOP
    uint16_t saved_dpi_s = egui__dpi_scale_q8();
    GuiRect saved_dpi_tile = egui__dpi_phys_tile();
    int16_t saved_dpi_stride = egui__dpi_phys_stride();
    bool had_dpi = egui__dpi_active();
    const GuiRenderBackend *saved_gpu = egui__gpu_backend();
    uint16_t saved_gpu_s = egui__gpu_scale_q8();
    if (saved_gpu) egui__gpu_end_frame();
#endif
    for (int32_t ty = loop_r.y1; ty <= loop_r.y2; ty += EGUI_TILE_H) {
        int32_t ty2 = ty + EGUI_TILE_H - 1;
        if (ty2 > loop_r.y2) ty2 = loop_r.y2;
        GuiRect phys_tile = {loop_r.x1, (int16_t)ty, loop_r.x2, (int16_t)ty2};
        GuiRect tile = phys_tile;
#if EGUI_DESKTOP
        if (scale_q8 > 256u) {
            int16_t lx1 = (int16_t)(((int32_t)phys_tile.x1 * 256) / scale_q8);
            int16_t ly1 = (int16_t)(((int32_t)phys_tile.y1 * 256) / scale_q8);
            int16_t lx2 =
                (int16_t)((((int32_t)(phys_tile.x2 + 1) * 256 + scale_q8 - 1) / scale_q8) - 1);
            int16_t ly2 =
                (int16_t)((((int32_t)(phys_tile.y2 + 1) * 256 + scale_q8 - 1) / scale_q8) - 1);
            if (lx1 < 0) lx1 = 0;
            if (ly1 < 0) ly1 = 0;
            if (lx2 < lx1) lx2 = lx1;
            if (ly2 < ly1) ly2 = ly1;
            if (lx2 >= ctx->hal.screen_w) lx2 = (int16_t)(ctx->hal.screen_w - 1);
            if (ly2 >= ctx->hal.screen_h) ly2 = (int16_t)(ctx->hal.screen_h - 1);
            tile = (GuiRect){lx1, ly1, lx2, ly2};
            egui__dpi_begin_tile(scale_q8, &phys_tile, stride);
        }
#endif
        if (!root_opaque_full) {
            GuiRect local_tile = {0, 0, (int16_t)(stride - 1), (int16_t)(ty2 - ty)};
            egui_hal_fill_rect(tile_bufs[buf_idx], stride, local_tile, EGUI_COLOR_BLACK);
        }
        paint_node(ctx, ctx->root, tile, tile, tile_bufs[buf_idx], stride);
#if EGUI_USE_POPOVER_DRAWER
        if (egui_drawer_is_open(ctx)) {
            egui__drawer_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#endif
        if (egui_modal_is_open(ctx)) {
            egui__modal_overlay_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#if EGUI_USE_POPOVER_DRAWER
        if (egui_popover_is_open(ctx)) {
            egui__popover_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#endif
        if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
            egui__select_popup_paint(ctx, ctx->open_select, tile, tile_bufs[buf_idx], stride);
        }
#if EGUI_USE_COMBOBOX
        if (egui__combobox_has_popup(ctx)) {
            egui__combobox_paint_popup(ctx, tile, tile_bufs[buf_idx], stride);
        }
#endif
#if EGUI_USE_OVERLAYS
        if (egui_autocomplete_is_open(ctx)) {
            egui__autocomplete_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#endif
#if EGUI_USE_MENU
        if (egui_menu_is_open(ctx)) {
            egui__menu_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#endif
#if EGUI_USE_OVERLAYS
        if (egui_cmdpalette_is_open(ctx)) {
            egui__cmdpalette_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#endif
        if (egui_msgbox_is_open(ctx)) {
            egui__msgbox_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (ctx->tooltip_node != EGUI_NULL_IDX) {
            egui__tooltip_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_dnd_is_active(ctx)) {
            egui__dnd_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_toast_is_visible(ctx)) {
            egui__toast_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
#if EGUI_DESKTOP
        debug_draw_overlay(ctx, tile_bufs[buf_idx], stride, &tile, r);
        if (scale_q8 > 256u) {
            egui__dpi_end_tile();
        }
#endif
        ctx->hal.flush_cb(&phys_tile, tile_bufs[buf_idx]);
        buf_idx ^= 1;
        ctx->tile_buf_idx = (uint8_t)buf_idx;
    }
#if EGUI_DESKTOP
    if (had_dpi) egui__dpi_begin_tile(saved_dpi_s, &saved_dpi_tile, saved_dpi_stride);
    if (saved_gpu) egui__gpu_begin_frame(saved_gpu, saved_gpu_s);
#endif
}

/*
 * egui_render_frame - dirty-driven frame entry point (public API).
 *
 * ctx: context; tile_bufs: two tile buffers (as egui_render_rect).
 *
 * A pending relayout invalidates the whole screen first: node geometry may
 * move anywhere, so the pre-layout dirty rect cannot know where nodes used
 * to be — repaint the full frame once.  Otherwise the frame renders only
 * ctx->dirty_rect (the union of invalidated regions since the last frame)
 * and clears the dirty flag.  A frame with no relayout and no dirty rect
 * is a no-op (nothing uploaded to the HAL).
 */
void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2])
{
    if (!ctx) return;
    if (ctx->relayout && ctx->root != EGUI_NULL_IDX) {
        /* geometry may move anywhere: the pre-layout dirty rect cannot know
         * where nodes used to be, so repaint the whole screen once. */
        egui_layout(ctx);
        ctx->has_dirty = false;
        ctx->dirty_count = 0u;
        egui_invalidate(ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                       (int16_t)(ctx->hal.screen_h - 1)});
    }
    if (!ctx->has_dirty) return;
    bool use_multi = (ctx->dirty_count > 0u);
#if EGUI_DESKTOP
    if (ctx->render_backend != NULL) use_multi = false;
#endif
    if (use_multi) {
        GuiRect u = ctx->dirty_rects[0];
        for (uint8_t i = 1u; i < ctx->dirty_count; i++) {
            GuiRect r = ctx->dirty_rects[i];
            if (r.x1 < u.x1) u.x1 = r.x1;
            if (r.y1 < u.y1) u.y1 = r.y1;
            if (r.x2 > u.x2) u.x2 = r.x2;
            if (r.y2 > u.y2) u.y2 = r.y2;
        }
        if (u.x1 != ctx->dirty_rect.x1 || u.y1 != ctx->dirty_rect.y1 ||
            u.x2 != ctx->dirty_rect.x2 || u.y2 != ctx->dirty_rect.y2) {
            use_multi = false;
        }
    }
    if (use_multi) {
        for (uint8_t i = 0u; i < ctx->dirty_count; i++) {
            egui_render_rect(ctx, ctx->dirty_rects[i], tile_bufs);
        }
    } else {
        GuiRect d = ctx->dirty_rect;
        egui_render_rect(ctx, d, tile_bufs);
    }
    ctx->has_dirty = false;
    ctx->dirty_count = 0u;
}
