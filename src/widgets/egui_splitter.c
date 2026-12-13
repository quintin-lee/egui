/*
 * egui_splitter.c - resizable horizontal & vertical split container (TAG_SPLITTER).
 *
 * A splitter node is a container that divides its client area into two panes
 * (A and B) separated by a draggable sash. The division is expressed as a
 * "ratio" in milli-percent (0..1000; 500 = 50/50) and is recomputed lazily
 * inside the layout pass via egui__splitter_compute_rects().
 *
 * Per-node state lives in a fixed slot table (ctx->splitters[],
 * EGUI_MAX_SPLITTERS entries); transient drag/hover state lives in the
 * context fields ctx->split_drag_node / ctx->split_hover_node /
 * ctx->split_drag_offset.
 */
#include "core/egui_internal.h"

/* ----- Slot lookup ----- */

/*
 * Find the splitter slot bound to node idx.
 *
 * @param ctx  context; the node must be alive and tagged TAG_SPLITTER.
 * @param idx  node index.
 * @return     pointer into ctx->splitters[], or 0 if no slot is bound to idx.
 */
static GuiSplitterSlot *find_splitter_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPLITTER) {
        return (GuiSplitterSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SPLITTERS; i++) {
        if (ctx->splitters[i].node == idx) return &ctx->splitters[i];
    }
    return (GuiSplitterSlot *)0;
}

/*
 * Const variant of find_splitter_slot() for read-only callers (measure,
 * paint, hit tests). Same liveness/tag checks, returns const pointer.
 */
static const GuiSplitterSlot *find_splitter_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPLITTER) {
        return (const GuiSplitterSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SPLITTERS; i++) {
        if (ctx->splitters[i].node == idx) return &ctx->splitters[i];
    }
    return (const GuiSplitterSlot *)0;
}

/*
 * Find or lazily allocate the slot for node idx.
 *
 * A fresh slot is filled with the defaults: EGUI_SPLIT_HORIZONTAL, ratio 500,
 * sash_size 6, min_a = min_b = 24 px, no on_change callback.
 *
 * @param ctx      context.
 * @param idx      TAG_SPLITTER node index.
 * @param out_fresh optional; set to true when a previously-unbound slot was
 *                  freshly allocated for this node.
 * @return pointer to the slot, or 0 when the node is not a splitter or the
 *         slot table (EGUI_MAX_SPLITTERS) is full.
 */
static GuiSplitterSlot *ensure_splitter_slot(GuiCtx *ctx, GuiIdx idx, bool *out_fresh)
{
    if (out_fresh) *out_fresh = false;
    GuiSplitterSlot *sp = find_splitter_slot(ctx, idx);
    if (sp) return sp;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPLITTER) {
        return (GuiSplitterSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SPLITTERS; i++) {
        if (ctx->splitters[i].node == EGUI_NULL_IDX) {
            sp = &ctx->splitters[i];
            sp->node = idx;
            sp->orientation = EGUI_SPLIT_HORIZONTAL;
            sp->ratio = 500;
            sp->default_ratio = 500;
            sp->sash_size = 6;
            sp->min_a = 24;
            sp->min_b = 24;
            sp->on_change = (void (*)(GuiIdx, int16_t, void *))0;
            if (out_fresh) *out_fresh = true;
            return sp;
        }
    }
    return (GuiSplitterSlot *)0;
}

/*
 * Clamp a milli-percent ratio into the valid 0..1000 range.
 */
static int16_t clamp_ratio(int16_t ratio)
{
    if (ratio < 0) return 0;
    if (ratio > 1000) return 1000;
    return ratio;
}

/*
 * Clamp pane A's pixel size to [min_a, avail - min_b] so that both panes
 * respect their minimums.
 *
 * If min_a + min_b > avail the two minimums cannot both be honored; in that
 * degenerate case the space is split proportionally to the minimums instead,
 * so at least one pane ends up smaller than its minimum.
 *
 * @param size_a  requested size of pane A, in px, within avail.
 * @param avail   total px available to both panes (axis length minus sash).
 * @param min_a   minimum px for pane A; <= 0 is treated as 0.
 * @param min_b   minimum px for pane B; <= 0 is treated as 0.
 * @return        clamped pane-A size; 0 when avail <= 0.
 */
static int32_t clamp_pane_a(int32_t size_a, int32_t avail, int16_t min_a, int16_t min_b)
{
    int32_t ma = min_a > 0 ? (int32_t)min_a : 0;
    int32_t mb = min_b > 0 ? (int32_t)min_b : 0;
    if (avail <= 0) return 0;
    if (ma + mb <= avail) {
        if (size_a < ma) size_a = ma;
        if (size_a > avail - mb) size_a = avail - mb;
        return size_a;
    }
    if (ma + mb > 0) {
        size_a = (int32_t)((int64_t)avail * ma / (ma + mb));
    }
    if (size_a < 0) size_a = 0;
    if (size_a > avail) size_a = avail;
    return size_a;
}

/* ----- Lifecycle ----- */

/*
 * Reset the whole splitter slot table and the context-level drag/hover state.
 * Called from egui_init(). All slots start at the defaults: horizontal
 * orientation, 500 ratio, 6 px sash, 24 px pane minimums.
 */
void egui__splitter_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_SPLITTERS; i++) {
        ctx->splitters[i].node = EGUI_NULL_IDX;
        ctx->splitters[i].orientation = EGUI_SPLIT_HORIZONTAL;
        ctx->splitters[i].ratio = 500;
        ctx->splitters[i].default_ratio = 500;
        ctx->splitters[i].sash_size = 6;
        ctx->splitters[i].min_a = 24;
        ctx->splitters[i].min_b = 24;
        ctx->splitters[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
    }
    ctx->split_drag_node = EGUI_NULL_IDX;
    ctx->split_hover_node = EGUI_NULL_IDX;
    ctx->split_drag_offset = 0;
}

/*
 * Release the slot bound to node idx when that node is removed.
 * Any in-flight drag/hover pointing at idx is also cleared so the
 * context never holds a dangling split_drag_node / split_hover_node.
 */
void egui__splitter_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    if (ctx->split_drag_node == idx) {
        ctx->split_drag_node = EGUI_NULL_IDX;
        ctx->split_drag_offset = 0;
    }
    if (ctx->split_hover_node == idx) {
        ctx->split_hover_node = EGUI_NULL_IDX;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SPLITTERS; i++) {
        if (ctx->splitters[i].node == idx) {
            ctx->splitters[i].node = EGUI_NULL_IDX;
            ctx->splitters[i].orientation = EGUI_SPLIT_HORIZONTAL;
            ctx->splitters[i].ratio = 500;
            ctx->splitters[i].default_ratio = 500;
            ctx->splitters[i].sash_size = 6;
            ctx->splitters[i].min_a = 24;
            ctx->splitters[i].min_b = 24;
            ctx->splitters[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
        }
    }
}

/*
 * Read back the effective configuration of a splitter.
 *
 * When no slot is bound to idx the built-in defaults are reported
 * (horizontal, ratio 500, sash 6, min_a = min_b = 24). sash_size is
 * never reported below 2 px.
 * All out_* parameters may be 0 to skip.
 */
void egui__splitter_defaults(const GuiCtx *ctx, GuiIdx idx, uint8_t *out_orient,
                             int16_t *out_ratio, int16_t *out_sash,
                             int16_t *out_min_a, int16_t *out_min_b)
{
    const GuiSplitterSlot *sp = find_splitter_slot_c(ctx, idx);
    uint8_t orient = sp ? sp->orientation : EGUI_SPLIT_HORIZONTAL;
    int16_t ratio = sp ? clamp_ratio(sp->ratio) : 500;
    int16_t sash = sp ? sp->sash_size : 6;
    int16_t min_a = sp ? sp->min_a : 24;
    int16_t min_b = sp ? sp->min_b : 24;
    if (sash < 2) sash = 2;
    if (out_orient) *out_orient = orient;
    if (out_ratio) *out_ratio = ratio;
    if (out_sash) *out_sash = sash;
    if (out_min_a) *out_min_a = min_a;
    if (out_min_b) *out_min_b = min_b;
}

/*
 * Compute the three rects (pane A, sash, pane B) for splitter idx from the
 * node's current bounds and the slot's orientation/ratio/sash settings.
 *
 * All three out_* pointers may be 0 to skip a rect. The usable axis is the
 * node's interior (after padding + border) minus the sash; pane A gets
 * avail * ratio / 1000 px (clamped via clamp_pane_a), pane B gets the rest.
 *
 * @return true when rects were computed, false if the node is not an
 *         alive splitter, has zero area, or its interior is empty.
 */
bool egui__splitter_compute_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_a,
                                  GuiRect *out_sash, GuiRect *out_b)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPLITTER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    // Interior origin/size: inset = padding + border on each side.
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t ix = (int16_t)(n->x + inset);
    int16_t iy = (int16_t)(n->y + inset);
    int16_t iw = (int16_t)(n->w - inset * 2);
    int16_t ih = (int16_t)(n->h - inset * 2);
    if (iw <= 0 || ih <= 0) return false;

    // Effective slot values; unbound slots fall back to the defaults above.
    uint8_t orient = EGUI_SPLIT_HORIZONTAL;
    int16_t ratio = 500, sash = 6, min_a = 24, min_b = 24;
    egui__splitter_defaults(ctx, idx, &orient, &ratio, &sash, &min_a, &min_b);

    bool horiz = (orient == EGUI_SPLIT_HORIZONTAL);
    // Sash may not swallow the whole axis: clamp to [min(2, axis), axis].
    int32_t axis_len = horiz ? (int32_t)iw : (int32_t)ih;
    if (sash > axis_len) sash = (int16_t)axis_len;
    if (sash < 2) sash = (axis_len >= 2) ? 2 : (int16_t)axis_len;
    int32_t avail = axis_len - (int32_t)sash;
    if (avail < 0) avail = 0;

    // Split the remaining axis with 64-bit math to avoid int16 overflow.
    int32_t size_a = (int32_t)((int64_t)avail * (int64_t)ratio / 1000);
    size_a = clamp_pane_a(size_a, avail, min_a, min_b);
    int32_t size_b = avail - size_a;

    // Horizontal: [A | sash | B] left-to-right; vertical: stacked top-to-bottom.
    // Both rects are empty (x1 > x2 / y1 > y2) when their size is 0.
    if (horiz) {
        int16_t ax2 = (int16_t)(ix + size_a - 1);
        int16_t sx1 = (int16_t)(ix + size_a);
        int16_t sx2 = (int16_t)(sx1 + sash - 1);
        int16_t bx1 = (int16_t)(sx2 + 1);
        int16_t bx2 = (int16_t)(bx1 + size_b - 1);
        int16_t y2 = (int16_t)(iy + ih - 1);
        if (out_a) *out_a = (GuiRect){ ix, iy, ax2, y2 };
        if (out_sash) *out_sash = (GuiRect){ sx1, iy, sx2, y2 };
        if (out_b) *out_b = (GuiRect){ bx1, iy, bx2, y2 };
    } else {
        int16_t ay2 = (int16_t)(iy + size_a - 1);
        int16_t sy1 = (int16_t)(iy + size_a);
        int16_t sy2 = (int16_t)(sy1 + sash - 1);
        int16_t by1 = (int16_t)(sy2 + 1);
        int16_t by2 = (int16_t)(by1 + size_b - 1);
        int16_t x2 = (int16_t)(ix + iw - 1);
        if (out_a) *out_a = (GuiRect){ ix, iy, x2, ay2 };
        if (out_sash) *out_sash = (GuiRect){ ix, sy1, x2, sy2 };
        if (out_b) *out_b = (GuiRect){ ix, by1, x2, by2 };
    }
    return true;
}

/*
 * Walk up the parent chain from hit_leaf and return the first splitter whose
 * sash contains (x, y), or EGUI_NULL_IDX if none.
 *
 * The hit box is the sash rect grown by 2 px along its orientation axis so a
 * thin (2 px) sash stays grabbable. A DISABLED splitter stops the search.
 */
GuiIdx egui__splitter_hit_sash(const GuiCtx *ctx, GuiIdx hit_leaf, int16_t x, int16_t y)
{
    for (GuiIdx cur = hit_leaf; cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur);
         cur = ctx->nodes[cur].parent) {
        const GuiNode *cn = &ctx->nodes[cur];
        if (cn->tag != TAG_SPLITTER) continue;
        if (cn->state & ST_DISABLED) return EGUI_NULL_IDX;
        GuiRect sash;
        if (!egui__splitter_compute_rects(ctx, cur, (GuiRect *)0, &sash, (GuiRect *)0)) continue;
        if (sash.x1 > sash.x2 || sash.y1 > sash.y2) continue;
        uint8_t orient = EGUI_SPLIT_HORIZONTAL;
        egui__splitter_defaults(ctx, cur, &orient, (int16_t *)0, (int16_t *)0,
                                (int16_t *)0, (int16_t *)0);
        GuiRect hit_r = sash;
        if (orient == EGUI_SPLIT_HORIZONTAL) {
            hit_r.x1 = (int16_t)(hit_r.x1 - 2);
            hit_r.x2 = (int16_t)(hit_r.x2 + 2);
        } else {
            hit_r.y1 = (int16_t)(hit_r.y1 - 2);
            hit_r.y2 = (int16_t)(hit_r.y2 + 2);
        }
        if (egui__pt_in_rect(hit_r, x, y)) return cur;
    }
    return EGUI_NULL_IDX;
}

/* ----- Drag handling ----- */

/*
 * Begin a sash drag on splitter sp.
 *
 * Records sp in ctx->split_drag_node / split_hover_node and stores the
 * grab offset (pointer position minus the sash leading edge, along the
 * oriented axis) in ctx->split_drag_offset, so drag moves do not jump.
 * No-op if the rects cannot be computed.
 */
void egui__splitter_drag_start(GuiCtx *ctx, GuiIdx sp, int16_t x, int16_t y)
{
    GuiSplitterSlot *slot = ensure_splitter_slot(ctx, sp, (bool *)0);
    if (!slot) return;
    GuiRect sash;
    if (!egui__splitter_compute_rects(ctx, sp, (GuiRect *)0, &sash, (GuiRect *)0)) return;
    ctx->split_drag_node = sp;
    ctx->split_hover_node = sp;
    ctx->split_drag_offset = (slot->orientation == EGUI_SPLIT_HORIZONTAL)
                                 ? (int16_t)(x - sash.x1)
                                 : (int16_t)(y - sash.y1);
}

/*
 * Update the ratio while a sash drag is in progress (pointer at x, y).
 *
 * The desired pane-A width/height is the pointer position minus the grab
 * offset, relative to the interior origin; it is clamped with
 * clamp_pane_a() and converted back to milli-percent (rounded to the
 * nearest). Only when the ratio actually changes does the subtree re-layout
 * (egui_layout_subtree), the node invalidate, and on_change fire.
 * No-op when no drag is active or the node is disabled / zero-area.
 */
void egui__splitter_drag_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    GuiIdx sp = ctx->split_drag_node;
    GuiSplitterSlot *slot = find_splitter_slot(ctx, sp);
    if (!slot) return;
    const GuiNode *n = &ctx->nodes[sp];
    if (n->w <= 0 || n->h <= 0 || (n->state & ST_DISABLED)) return;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    bool horiz = (slot->orientation == EGUI_SPLIT_HORIZONTAL);
    int16_t origin = (int16_t)((horiz ? n->x : n->y) + inset);
    int32_t axis_len = (horiz ? (int32_t)n->w : (int32_t)n->h) - (int32_t)inset * 2;
    if (axis_len <= 0) return;

    // Same sash clamping as compute_rects, so the drag math matches paint.
    int16_t sash = slot->sash_size;
    if (sash > axis_len) sash = (int16_t)axis_len;
    if (sash < 2) sash = (axis_len >= 2) ? 2 : (int16_t)axis_len;
    int32_t avail = axis_len - (int32_t)sash;
    if (avail <= 0) return;

    int32_t want_a = (int32_t)(horiz ? x : y) - (int32_t)ctx->split_drag_offset - (int32_t)origin;
    int32_t clamped_a = clamp_pane_a(want_a, avail, slot->min_a, slot->min_b);
    int16_t new_ratio = (int16_t)((clamped_a * 1000 + avail / 2) / avail);
    new_ratio = clamp_ratio(new_ratio);
    if (new_ratio != slot->ratio) {
        slot->ratio = new_ratio;
        egui_layout_subtree(ctx, sp);
        egui_invalidate_node(ctx, sp);
        if (slot->on_change) slot->on_change(sp, new_ratio, ctx->user_data);
    }
}

/*
 * Paint the splitter background, border, sash and the three-grip dots.
 *
 * The sash is drawn "hot" (blue fill, white dots) when the pointer hovers
 * it or a drag is in progress (ctx->split_hover_node / split_drag_node ==
 * idx) and the node is not disabled; otherwise it is light-gray with slate
 * dots. Three 2x2 dots are laid out perpendicular to the orientation,
 * centered on the sash, and clipped to the sash rect.
 */
void egui__splitter_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w,
                               st->border_color);
    }

    GuiRect sash;
    if (!egui__splitter_compute_rects(ctx, idx, (GuiRect *)0, &sash, (GuiRect *)0)) return;
    if (sash.x1 > sash.x2 || sash.y1 > sash.y2) return;

    // Hot = hovered or actively dragged; colors switch on EGUI_COLOR_DEPTH.
    bool hot = !(n->state & ST_DISABLED) &&
               (ctx->split_hover_node == idx || ctx->split_drag_node == idx);
    GuiColor sash_c = hot
                          ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu)
                          : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
    GuiColor dot_c = hot
                         ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFFFFFFFu : 0xFFFFu)
                         : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x7BEFu);
    egui_draw_rect(buf, stride, tile, clip, sash, sash_c);

    uint8_t orient = EGUI_SPLIT_HORIZONTAL;
    egui__splitter_defaults(ctx, idx, &orient, (int16_t *)0, (int16_t *)0,
                            (int16_t *)0, (int16_t *)0);
    // Three grip dots centered on the sash, spaced 6 px apart, oriented
    // perpendicular to the split axis.
    int16_t cx = (int16_t)((sash.x1 + sash.x2) / 2);
    int16_t cy = (int16_t)((sash.y1 + sash.y2) / 2);
    for (int16_t d = -1; d <= 1; d++) {
        int16_t dx = (orient == EGUI_SPLIT_HORIZONTAL) ? cx : (int16_t)(cx + d * 6);
        int16_t dy = (orient == EGUI_SPLIT_HORIZONTAL) ? (int16_t)(cy + d * 6) : cy;
        GuiRect dot = { dx, dy, (int16_t)(dx + 1), (int16_t)(dy + 1) };
        if (dot.x2 > sash.x2) dot.x2 = sash.x2;
        if (dot.y2 > sash.y2) dot.y2 = sash.y2;
        if (dot.x1 >= sash.x1 && dot.y1 >= sash.y1 && dot.x1 <= dot.x2 && dot.y1 <= dot.y2) {
            egui_draw_rect(buf, stride, tile, clip, dot, dot_c);
        }
    }
}

/* ----- Public configuration API ----- */

/*
 * Set the splitter orientation and initial ratio; both also become the
 * default_ratio used by egui_splitter_reset().
 *
 * @param ctx         context.
 * @param idx         TAG_SPLITTER node.
 * @param orientation EGUI_SPLIT_HORIZONTAL or EGUI_SPLIT_VERTICAL; anything
 *                    else is treated as horizontal.
 * @param ratio       milli-percent 0..1000, clamped; 500 = 50/50.
 * @return true on success, false when the node is not an alive splitter or
 *         the slot table is full. Triggers egui_layout_subtree() when the
 *         node already has a laid-out size, otherwise queues ctx->relayout.
 */
bool egui_splitter_configure(GuiCtx *ctx, GuiIdx idx, uint8_t orientation, int16_t ratio)
{
    bool fresh = false;
    GuiSplitterSlot *sp = ensure_splitter_slot(ctx, idx, &fresh);
    if (!sp) return false;
    ratio = clamp_ratio(ratio);
    sp->orientation = (orientation == EGUI_SPLIT_VERTICAL) ? EGUI_SPLIT_VERTICAL : EGUI_SPLIT_HORIZONTAL;
    sp->ratio = ratio;
    sp->default_ratio = ratio;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) {
        egui_layout_subtree(ctx, idx);
    } else {
        ctx->relayout = true;
    }
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Set the ratio (milli-percent 0..1000, clamped). No-op when unchanged.
 * Re-layouts the subtree immediately if the node has a size, else sets
 * ctx->relayout; always invalidates the node.
 */
void egui_splitter_set_ratio(GuiCtx *ctx, GuiIdx idx, int16_t ratio)
{
    GuiSplitterSlot *sp = ensure_splitter_slot(ctx, idx, (bool *)0);
    if (!sp) return;
    ratio = clamp_ratio(ratio);
    if (sp->ratio == ratio) return;
    sp->ratio = ratio;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) {
        egui_layout_subtree(ctx, idx);
    } else {
        ctx->relayout = true;
    }
    egui_invalidate_node(ctx, idx);
}

/*
 * Current ratio in milli-percent; returns the default 500 when no slot is
 * bound to idx.
 */
int16_t egui_splitter_get_ratio(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiSplitterSlot *sp = find_splitter_slot_c(ctx, idx);
    return sp ? sp->ratio : 500;
}

/*
 * Set the minimum pixel sizes for panes A and B (negatives clamped to 0).
 * Applied during every clamp_pane_a() call, so an existing ratio that now
 * violates a minimum is re-derived on the next layout. Re-layouts or
 * queues relayout, and invalidates the node.
 */
void egui_splitter_set_min_sizes(GuiCtx *ctx, GuiIdx idx, int16_t min_a, int16_t min_b)
{
    GuiSplitterSlot *sp = ensure_splitter_slot(ctx, idx, (bool *)0);
    if (!sp) return;
    if (min_a < 0) min_a = 0;
    if (min_b < 0) min_b = 0;
    sp->min_a = min_a;
    sp->min_b = min_b;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) {
        egui_layout_subtree(ctx, idx);
    } else {
        ctx->relayout = true;
    }
    egui_invalidate_node(ctx, idx);
}

/*
 * Set the sash thickness in px, clamped to [2, 32]. Re-layouts or queues
 * relayout, and invalidates the node.
 */
void egui_splitter_set_sash_size(GuiCtx *ctx, GuiIdx idx, int16_t sash_size)
{
    GuiSplitterSlot *sp = ensure_splitter_slot(ctx, idx, (bool *)0);
    if (!sp) return;
    if (sash_size < 2) sash_size = 2;
    if (sash_size > 32) sash_size = 32;
    sp->sash_size = sash_size;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) {
        egui_layout_subtree(ctx, idx);
    } else {
        ctx->relayout = true;
    }
    egui_invalidate_node(ctx, idx);
}

/*
 * Install the ratio-change callback, invoked with the new ratio after a
 * drag or reset actually changes the split. May be 0 to disable.
 */
void egui_splitter_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, int16_t ratio, void *user))
{
    GuiSplitterSlot *sp = ensure_splitter_slot(ctx, idx, (bool *)0);
    if (!sp) return;
    sp->on_change = on_change;
}

/*
 * Restore the default ratio (the one set by egui_splitter_configure or the
 * last one captured there). No-op when the current ratio already equals the
 * default; otherwise re-layouts, invalidates, and fires on_change.
 */
void egui_splitter_reset(GuiCtx *ctx, GuiIdx idx)
{
    GuiSplitterSlot *sp = find_splitter_slot(ctx, idx);
    if (!sp) return;
    int16_t def_r = clamp_ratio(sp->default_ratio);
    if (sp->ratio == def_r) return;
    sp->ratio = def_r;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) {
        egui_layout_subtree(ctx, idx);
    } else {
        ctx->relayout = true;
    }
    egui_invalidate_node(ctx, idx);
    if (sp->on_change) sp->on_change(idx, def_r, ctx->user_data);
}

/*
 * Report the current sash rect for idx.
 * @return true when computed; out_sash may be 0 to skip.
 */
bool egui_splitter_sash_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sash)
{
    return egui__splitter_compute_rects(ctx, idx, (GuiRect *)0, out_sash, (GuiRect *)0);
}
