/*
 * egui_input.c - hit-testing, pointer/touch/keyboard/wheel/IME routing,
 *                focus traversal, input/range/select controls, and scrollbars.
 */
#include "core/egui_internal.h"

/* ------------------------- hit-testing ------------------------- */
/**
 * Walk the sibling chain to find the node whose next_sibling is
 * @p idx, i.e. the previous sibling of idx under parent.
 * @param ctx    Context.
 * @param parent  Parent node index.
 * @param idx    Target node.
 * @return       Previous sibling index, or EGUI_NULL_IDX if idx is
 *               the first child.
 */
static GuiIdx prev_sibling(const GuiCtx *ctx, GuiIdx parent, GuiIdx idx)
{
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (ctx->nodes[c].next_sibling == idx) return c;
    }
    return EGUI_NULL_IDX;
}

/**
 * Recursively hit-test a node and its descendants.  Children are
 * tested in reverse paint order (last child first, i.e. top-most
 * layer wins).  Absolute-positioned children are tested before
 * flow children.  The clip rectangle restricts the search region.
 *
 * @param ctx   Context.
 * @param idx   Root of the subtree to search.
 * @param x     Screen x coordinate.
 * @param y     Screen y coordinate.
 * @param clip  Clip rect (screen coords); points outside are skipped.
 * @return      The deepest node under idx that contains (x,y), or
 *              EGUI_NULL_IDX if none found.
 */
static GuiIdx hit_test_node(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, GuiRect clip);

/**
 * Test each child of @p parent against a point.  Iterates in reverse
 * paint order (last child = top-most) so overlapping children
 * resolve correctly.  Filters by whether the child is absolutely
 * positioned or not (want_abs selects which class to test).
 *
 * @param ctx      Context.
 * @param parent   Parent node whose children are tested.
 * @param x        Screen x.
 * @param y        Screen y.
 * @param clip     Clip rect; children outside are skipped.
 * @param want_abs true to test only absolute-positioned children,
 *                 false for flow-positioned children.
 * @return         First matching child, or EGUI_NULL_IDX.
 */
static GuiIdx hit_test_children(const GuiCtx *ctx, GuiIdx parent, int16_t x, int16_t y,
                                GuiRect clip, bool want_abs)
{
    GuiIdx last = EGUI_NULL_IDX;
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        last = c;
    }
    for (GuiIdx c = last; c != EGUI_NULL_IDX; c = prev_sibling(ctx, parent, c)) {
        uint8_t ctag = ctx->nodes[c].tag;
        if (ctag == TAG_MODAL || ctag == TAG_POPOVER || ctag == TAG_DRAWER) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1) continue;
        bool is_abs = (cst.position == POS_ABSOLUTE);
        if (is_abs != want_abs) continue;
        GuiIdx hit = hit_test_node(ctx, c, x, y, clip);
        if (hit != EGUI_NULL_IDX) return hit;
    }
    return EGUI_NULL_IDX;
}

static GuiIdx hit_test_node(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, GuiRect clip)
{
    if (!egui__node_alive(ctx, idx)) return EGUI_NULL_IDX;
    if (x < clip.x1 || x > clip.x2 || y < clip.y1 || y > clip.y2) return EGUI_NULL_IDX;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return EGUI_NULL_IDX;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return EGUI_NULL_IDX;

    GuiRect child_clip = clip;
    bool children_ok = true;
    if (n->tag == TAG_PAGEVIEW) {
        GuiRect pv_rect;
        if (!egui__pageview_content_rect(ctx, idx, &pv_rect)) {
            children_ok = false;
        } else {
            if (pv_rect.x1 > child_clip.x1) child_clip.x1 = pv_rect.x1;
            if (pv_rect.y1 > child_clip.y1) child_clip.y1 = pv_rect.y1;
            if (pv_rect.x2 < child_clip.x2) child_clip.x2 = pv_rect.x2;
            if (pv_rect.y2 < child_clip.y2) child_clip.y2 = pv_rect.y2;
            children_ok = (child_clip.x1 <= child_clip.x2 && child_clip.y1 <= child_clip.y2);
        }
    } else if (st.overflow != OVERFLOW_VISIBLE) {
        int16_t inset = (int16_t)(st.pad + st.border_w);
        int16_t ix1 = (int16_t)(n->x + inset);
        int16_t iy1 = (int16_t)(n->y + inset);
        int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
        int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
        if (ix1 > child_clip.x1) child_clip.x1 = ix1;
        if (iy1 > child_clip.y1) child_clip.y1 = iy1;
        if (ix2 < child_clip.x2) child_clip.x2 = ix2;
        if (iy2 < child_clip.y2) child_clip.y2 = iy2;
        children_ok = (child_clip.x1 <= child_clip.x2 && child_clip.y1 <= child_clip.y2);
    }

    if (children_ok) {
        /* absolute overlays paint after flow siblings and win hits first */
        GuiIdx hit = hit_test_children(ctx, idx, x, y, child_clip, true);
        if (hit != EGUI_NULL_IDX) return hit;
        hit = hit_test_children(ctx, idx, x, y, child_clip, false);
        if (hit != EGUI_NULL_IDX) return hit;
    }
    if (x >= n->x && x < n->x + n->w && y >= n->y && y < n->y + n->h) return idx;
    return EGUI_NULL_IDX;
}

/**
 * Top-level hit test: returns the deepest node under the root that
 * contains (x,y).  Overlay nodes (modal, popover, drawer) are
 * checked before the root tree because they paint on top.
 *
 * @param ctx  Context.
 * @param x    Screen x.
 * @param y    Screen y.
 * @return     Deepest node containing the point, or EGUI_NULL_IDX.
 */
GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (ctx->root == EGUI_NULL_IDX || ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) {
        return EGUI_NULL_IDX;
    }
    GuiRect screen = { 0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1) };
    if (egui_popover_is_open(ctx)) {
        GuiIdx ph = hit_test_node(ctx, ctx->popover.node, x, y, screen);
        if (ph != EGUI_NULL_IDX) return ph;
    }
    if (egui_modal_is_open(ctx)) return hit_test_node(ctx, ctx->modal.node, x, y, screen);
    if (egui_drawer_is_open(ctx)) return hit_test_node(ctx, ctx->drawer.node, x, y, screen);
    return hit_test_node(ctx, ctx->root, x, y, screen);
}


/* ------------------------- interaction helpers ------------------------- */
/**
 * @return true if @p tag is a widget tag that accepts pointer or
 *         keyboard interaction (buttons, inputs, lists, menus, etc.).
 */
static bool is_interactive_tag(uint8_t tag)
{
    return tag == TAG_BTN || tag == TAG_INPUT || tag == TAG_CHECKBOX ||
           tag == TAG_SWITCH || tag == TAG_RADIO || tag == TAG_SLIDER ||
           tag == TAG_SELECT || tag == TAG_TABS || tag == TAG_SPINBOX ||
           tag == TAG_LIST || tag == TAG_MENUBAR || tag == TAG_ACCORDION ||
           tag == TAG_TREE || tag == TAG_TEXTAREA || tag == TAG_KEYBOARD ||
           tag == TAG_ROLLER || tag == TAG_PAGEVIEW || tag == TAG_ARC ||
           tag == TAG_CHART || tag == TAG_COMBOBOX ||
           tag == TAG_DATEPICKER || tag == TAG_COLORPICKER ||
           tag == TAG_SEGMENTED || tag == TAG_CHIP ||
           tag == TAG_BREADCRUMB || tag == TAG_PAGINATION ||
           tag == TAG_GRIDVIEW || tag == TAG_RICHTEXT || tag == TAG_DOCVIEW;
}

/* nearest node at or above `idx` that reacts to touch (a button/control or a
 * node with a click handler); disabled controls block interaction underneath. */
/**
 * Walk up the parent chain from @p idx to find the nearest node
 * that reacts to touch: either a widget with an interactive tag or
 * a node with an on_click handler.  Disabled controls block the
 * walk (they return EGUI_NULL_IDX, preventing interaction with
 * nodes underneath them).
 *
 * @param ctx  Context.
 * @param idx  Starting node (typically the result of egui_hit_test).
 * @return     Pressable ancestor, or EGUI_NULL_IDX if none found or
 *             the node is disabled.
 */
static GuiIdx pressable_from(const GuiCtx *ctx, GuiIdx idx)
{
    while (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        const GuiNode *n = &ctx->nodes[idx];
        if (is_interactive_tag(n->tag) || n->on_click) {
            return (n->state & ST_DISABLED) ? EGUI_NULL_IDX : idx;
        }
        idx = n->parent;
    }
    return EGUI_NULL_IDX;
}

/* ------------------------- hover & press state ------------------------- */
/**
 * Update ctx->hovered_node to @p idx, clearing per-widget hover
 * state on the previously hovered node and setting ST_HOVERED on the
 * new one.  The old tooltip is hidden.  All widget-specific hover
 * state (tab hover, list hover row, menubar hover, accordion, tree,
 * keyboard, chart, datepicker, segmented, chip, breadcrumb,
 * pagination, gridview, richtext) is reset on the old node.
 *
 * @param ctx  Context.
 * @param idx  New hovered node, or EGUI_NULL_IDX to clear.
 * Side effects: invalidates old and new nodes; clears per-widget
 *   hover fields.
 */
static void set_hover(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->hovered_node == idx) return;
    egui__hide_active_tooltip(ctx);
    ctx->spin_hover_part = 0;
    ctx->list_hover_div = -1;
    if (ctx->hovered_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->hovered_node)) {
        GuiTabsSlot *old_ts = egui__tabs_find_slot(ctx, ctx->hovered_node);
        if (old_ts) {
            old_ts->hover_tab = -1;
            old_ts->hover_close = -1;
        }
        GuiListSlot *old_ls = egui__list_find_slot(ctx, ctx->hovered_node);
        if (old_ls) old_ls->hover_row = -1;
        GuiMenubarSlot *old_mb = egui__menubar_find_slot(ctx, ctx->hovered_node);
        if (old_mb) old_mb->hover_idx = -1;
        if (ctx->nodes[ctx->hovered_node].tag == TAG_ACCORDION) {
            egui__accordion_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_TREE) {
            egui__tree_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_KEYBOARD) {
            egui__keyboard_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_CHART) {
            egui__chart_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_DATEPICKER) {
            egui__datepicker_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_SEGMENTED) {
            egui__segmented_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_CHIP) {
            egui__chip_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_BREADCRUMB) {
            egui__breadcrumb_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_PAGINATION) {
            egui__pagination_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_GRIDVIEW) {
            egui__gridview_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_RICHTEXT) {
            egui__richtext_clear_hover(ctx, ctx->hovered_node);
        }
        if (ctx->nodes[ctx->hovered_node].tag == TAG_DOCVIEW) {
            egui__docview_clear_hover(ctx, ctx->hovered_node);
        }
        ctx->nodes[ctx->hovered_node].state &= (uint8_t)~ST_HOVERED;
        egui_invalidate_node(ctx, ctx->hovered_node);
    }
    ctx->hovered_node = idx;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        ctx->nodes[idx].state |= ST_HOVERED;
        egui_invalidate_node(ctx, idx);
    }
}


/* ------------------------- range / slider helpers ------------------------- */
/**
 * Determine which part of a SPINBOX is hit by a screen x coordinate:
 * -1 = left (decrement) button, 0 = value field, 1 = right
 * (increment) button.  The button width is clamped to [20, 32] px
 * and at most one-third of the inner width.
 *
 * @param ctx  Context.
 * @param idx  SPINBOX node.
 * @param x    Screen x.
 * @return     -1, 0, or 1.
 */
static int8_t spinbox_hit_part(const GuiCtx *ctx, GuiIdx idx, int16_t x)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPINBOX) return 0;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t bw_pad = (int16_t)st.border_w;
    int16_t x1 = (int16_t)(n->x + bw_pad);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - bw_pad);
    int16_t iw = (int16_t)(x2 - x1 + 1);
    int16_t ih = (int16_t)(n->h - bw_pad * 2);
    int16_t btn_w = ih;
    if (btn_w < 20) btn_w = 20;
    if (btn_w > 32) btn_w = 32;
    if (btn_w > iw / 3) btn_w = (int16_t)(iw / 3);
    if (btn_w <= 0) return 0;
    if (x >= x1 && x < x1 + btn_w) return -1;
    if (x <= x2 && x > x2 - btn_w) return 1;
    return 0;
}

static GuiRangeSlot *find_range_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (GuiRangeSlot *)0;
}

static const GuiRangeSlot *find_range_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (const GuiRangeSlot *)0;
}

static GuiRangeSlot *ensure_range_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiRangeSlot *s = find_range_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx)) return (GuiRangeSlot *)0;
    uint8_t tag = ctx->nodes[idx].tag;
    if (tag != TAG_PROGRESS && tag != TAG_SLIDER && tag != TAG_SPINBOX) return (GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == EGUI_NULL_IDX) {
            ctx->ranges[i].node = idx;
            ctx->ranges[i].min_val = 0;
            ctx->ranges[i].max_val = 100;
            ctx->ranges[i].value = 0;
            ctx->ranges[i].step = 1;
            ctx->ranges[i].high_value = 100;
            ctx->ranges[i].dual = 0u;
            ctx->ranges[i].active_thumb = 0u;
            ctx->ranges[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
            ctx->ranges[i].on_range_change = (void (*)(GuiIdx, int16_t, int16_t, void *))0;
            return &ctx->ranges[i];
        }
    }
    return (GuiRangeSlot *)0;
}

static GuiSelectSlot *find_select_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiSelectSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (GuiSelectSlot *)0;
}

static const GuiSelectSlot *find_select_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiSelectSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (const GuiSelectSlot *)0;
}

/**
 * Clamp @p v to the [s->min_val, s->max_val] range.
 * @param s  The range slot (read-only).
 * @param v  Value to clamp.
 * @return   Clamped value as int16_t.
 */
static int16_t clamp_range_val(const GuiRangeSlot *s, int32_t v)
{
    if (v < s->min_val) v = s->min_val;
    if (v > s->max_val) v = s->max_val;
    return (int16_t)v;
}

/**
 * Set the slider value to @p v (clamped), enforcing dual-thumb
 * constraints (low <= high).  Fires on_change (single) or
 * on_range_change (dual) when the value actually changes.
 *
 * @param ctx  Context.
 * @param idx  SLIDER node.
 * @param s    The range slot (mutable).
 * @param v    New value.
 * Side effects: invalidates node; fires the appropriate callback.
 */
static void slider_apply_value(GuiCtx *ctx, GuiIdx idx, GuiRangeSlot *s, int32_t v)
{
    int16_t nv = clamp_range_val(s, v);
    if (s->dual) {
        if (s->active_thumb == 0u) {
            if (nv > s->high_value) nv = s->high_value;
            if (nv == s->value) return;
            s->value = nv;
        } else {
            if (nv < s->value) nv = s->value;
            if (nv == s->high_value) return;
            s->high_value = nv;
        }
        egui_invalidate_node(ctx, idx);
        if (s->on_range_change) s->on_range_change(idx, s->value, s->high_value, ctx->user_data);
        return;
    }
    if (nv == s->value) return;
    s->value = nv;
    egui_invalidate_node(ctx, idx);
    if (s->on_change) s->on_change(idx, nv, ctx->user_data);
}

/**
 * Map a screen x coordinate to a slider value.  For dual-mode
 * sliders, @p pick_thumb selects which thumb to move (the one
 * closest to x).  The value is stepped to the nearest multiple of
 * s->step when step > 1.
 *
 * @param ctx        Context.
 * @param idx        SLIDER node.
 * @param x          Screen x coordinate.
 * @param pick_thumb true when starting a drag (pick closest thumb);
 *                   false when continuing a drag (use active_thumb).
 */
static void slider_update_from_x(GuiCtx *ctx, GuiIdx idx, int16_t x, bool pick_thumb)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return;
    GuiRangeSlot *s = ensure_range_slot(ctx, idx);
    if (!s || s->max_val <= s->min_val) return;

    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t tr = 8;
    int16_t tx1 = (int16_t)(n->x + inset + tr);
    int16_t tx2 = (int16_t)(n->x + n->w - 1 - inset - tr);
    if (tx2 <= tx1) {
        tx1 = (int16_t)(n->x + inset);
        tx2 = (int16_t)(n->x + n->w - 1 - inset);
    }
    int32_t span = (int32_t)tx2 - tx1;
    if (span <= 0) return;

    int32_t rng = (int32_t)s->max_val - s->min_val;
    if (s->dual && pick_thumb) {
        int32_t lo_x = (int32_t)tx1 + span * ((int32_t)s->value - s->min_val) / rng;
        int32_t hi_x = (int32_t)tx1 + span * ((int32_t)s->high_value - s->min_val) / rng;
        int32_t dlo = (x >= lo_x) ? (x - lo_x) : (lo_x - x);
        int32_t dhi = (x >= hi_x) ? (x - hi_x) : (hi_x - x);
        if (dlo < dhi) s->active_thumb = 0u;
        else if (dhi < dlo) s->active_thumb = 1u;
        else s->active_thumb = (x >= hi_x) ? 1u : 0u;
    }

    int32_t rel = (int32_t)x - tx1;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    int32_t raw = s->min_val + (rng * rel + span / 2) / span;
    if (s->step > 1) {
        int32_t off = raw - s->min_val;
        off = ((off + s->step / 2) / s->step) * s->step;
        raw = s->min_val + off;
    }
    slider_apply_value(ctx, idx, s, raw);
}


/* ------------------------- popup (select / combobox) helpers ------------------------- */
/**
 * @return true if a select popup or combobox popup is currently open.
 */
bool egui_has_open_popup(const GuiCtx *ctx)
{
    return ctx && ((ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) ||
                   egui__combobox_has_popup(ctx));
}

/**
 * Compute the screen-space rectangle of the open select dropdown
 * popup for @p idx.  The popup appears below the select box
 * (or above if there is not enough room below).  The item height
 * is the font line height + 12 px padding, minimum 24 px.
 *
 * @param ctx        Context.
 * @param idx        SELECT node with an open popup.
 * @param out_rect   Output: popup bounding box.
 * @param out_item_h Output: height of one dropdown item in px.
 * @return            true if a valid popup rect was computed.
 */
bool egui_select_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect, int16_t *out_item_h)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->tag != TAG_SELECT || n->w <= 0 || n->h <= 0) return false;
    const GuiSelectSlot *s = find_select_slot_c(ctx, idx);
    if (!s || s->count == 0) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t ih = (int16_t)(lh + 12);
    if (ih < 24) ih = 24;
    int32_t ph = (int32_t)s->count * ih + 8;

    int16_t x1 = n->x;
    int16_t x2 = (int16_t)(n->x + n->w - 1);
    int16_t y1 = (int16_t)(n->y + n->h + 4);
    int16_t y2 = (int16_t)(y1 + ph - 1);
    if (y2 >= ctx->hal.screen_h && (int32_t)n->y - 4 - ph >= 0) {
        y2 = (int16_t)(n->y - 4);
        y1 = (int16_t)(y2 - ph + 1);
    }
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= ctx->hal.screen_w) x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (y2 >= ctx->hal.screen_h) y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (x1 > x2 || y1 > y2) return false;

    if (out_rect) *out_rect = (GuiRect) { x1, y1, x2, y2 };
    if (out_item_h) *out_item_h = ih;
    return true;
}

/**
 * Close the currently open select popup, invalidating its rect and
 * the select node.  No-op if no popup is open.
 *
 * @param ctx  Context.
 * Side effects: ctx->open_select = NULL; ctx->select_hover_item = -1;
 *   popup rect invalidated.
 */
static void close_select_popup(GuiCtx *ctx)
{
    if (ctx->open_select == EGUI_NULL_IDX) return;
    GuiIdx old = ctx->open_select;
    GuiRect pr;
    if (egui_select_popup_rect(ctx, old, &pr, (int16_t *)0)) egui_invalidate(ctx, pr);
    egui_invalidate_node(ctx, old);
    ctx->open_select = EGUI_NULL_IDX;
    ctx->select_hover_item = -1;
}

/**
 * Public wrapper around close_select_popup for cross-TU access
 * (declared in egui_internal.h).
 */
void egui__close_select_popup(GuiCtx *ctx)
{
    close_select_popup(ctx);
}

/**
 * Close all open popups: select dropdown and combobox.
 *
 * @param ctx  Context.
 * Side effects: calls close_select_popup and egui_combobox_close.
 */
static void close_all_popups(GuiCtx *ctx)
{
    close_select_popup(ctx);
    egui_combobox_close(ctx);
}

/**
 * Public wrapper around close_all_popups for cross-TU access.
 */
void egui__close_all_popups(GuiCtx *ctx)
{
    close_all_popups(ctx);
}

/**
 * Clear the hovered node and all widget-specific hover state.
 * Public wrapper for cross-TU access.
 */
void egui__clear_hover(GuiCtx *ctx)
{
    set_hover(ctx, EGUI_NULL_IDX);
}

/**
 * Open the select dropdown for @p idx.  Closes any other open
 * popup first.  The hover item is initialised to the current
 * selection.
 *
 * @param ctx  Context.
 * @param idx  SELECT node.
 * Side effects: ctx->open_select = idx; popup and select node
 *   invalidated.
 */
static void open_select_popup(GuiCtx *ctx, GuiIdx idx)
{
    const GuiSelectSlot *s = find_select_slot_c(ctx, idx);
    if (!s || s->count == 0) return;
    egui_combobox_close(ctx);
    if (ctx->open_select != EGUI_NULL_IDX && ctx->open_select != idx) close_select_popup(ctx);
    ctx->open_select = idx;
    ctx->select_hover_item = (int16_t)s->selected;
    GuiRect pr;
    if (egui_select_popup_rect(ctx, idx, &pr, (int16_t *)0)) egui_invalidate(ctx, pr);
    egui_invalidate_node(ctx, idx);
}

/**
 * Set the select's chosen index to @p new_idx, close the popup,
 * invalidate the node, and fire on_change if the index changed.
 *
 * @param ctx    Context.
 * @param idx    SELECT node.
 * @param new_idx  New index; clamped to [0, count-1].
 * Side effects: closes popup; invalidates node; fires callback.
 */
static void commit_select_index(GuiCtx *ctx, GuiIdx idx, uint16_t new_idx)
{
    GuiSelectSlot *s = find_select_slot(ctx, idx);
    if (!s || s->count == 0) {
        close_select_popup(ctx);
        return;
    }
    if (new_idx >= s->count) new_idx = (uint16_t)(s->count - 1);
    bool changed = (s->selected != new_idx);
    s->selected = new_idx;
    close_select_popup(ctx);
    egui_invalidate_node(ctx, idx);
    if (changed && s->on_change) s->on_change(idx, new_idx, ctx->user_data);
}

/**
 * Inclusive point-in-rectangle test.
 * @return true if (x,y) is inside r (edges included).
 */
static bool pt_in_rect(GuiRect r, int16_t x, int16_t y)
{
    return x >= r.x1 && x <= r.x2 && y >= r.y1 && y <= r.y2;
}

/**
 * Map a screen y coordinate to a dropdown item index inside the
 * select popup rect.
 *
 * @param ctx     Context.
 * @param sel_idx SELECT node.
 * @param pr      Popup rect.
 * @param ih      Item height in px.
 * @param y       Screen y.
 * @return        Item index (0-based), or -1.
 */
static int16_t popup_item_at(const GuiCtx *ctx, GuiIdx sel_idx, GuiRect pr, int16_t ih, int16_t y)
{
    const GuiSelectSlot *s = find_select_slot_c(ctx, sel_idx);
    if (!s || s->count == 0 || ih <= 0) return -1;
    int32_t rel = (int32_t)y - (pr.y1 + 4);
    if (rel < 0) return -1;
    int32_t idx = rel / ih;
    if (idx < 0 || idx >= (int32_t)s->count) return -1;
    return (int16_t)idx;
}

/**
 * Return the pixel height of a menu item: 9 px for separators,
 * 26 px (desktop) / 20 px (MCU) otherwise.
 *
 * @param it  The menu item.
 * @return    Height in px.
 */
/* ------------------------- scrollbar helpers ------------------------- */
/**
 * Test whether (x,y) falls inside the vertical or horizontal
 * scrollbar of @p idx (track extended by 2 px).  If hit, fills
 * the output parameters.
 *
 * @param ctx       Context.
 * @param idx       Node that owns the scrollbar.
 * @param x         Screen x.
 * @param y         Screen y.
 * @param out_track Output: track rect.
 * @param out_thumb Output: thumb rect.
 * @param out_max_s Output: maximum scroll value.
 * @param out_axis  Output: 0 = vertical, 1 = horizontal.
 * @return           true if the point hit a scrollbar.
 */
static bool scrollbar_hit_check(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y,
                                GuiRect *out_track, GuiRect *out_thumb, int32_t *out_max_s,
                                uint8_t *out_axis)
{
    GuiRect tr, th;
    int32_t ms = 0;
    if (egui_scrollbar_rects(ctx, idx, &tr, &th, &ms)) {
        GuiRect hit_r = { (int16_t)(tr.x1 - 2), tr.y1, (int16_t)(tr.x2 + 1), tr.y2 };
        if (pt_in_rect(hit_r, x, y)) {
            if (out_track) *out_track = tr;
            if (out_thumb) *out_thumb = th;
            if (out_max_s) *out_max_s = ms;
            if (out_axis) *out_axis = 0u;
            return true;
        }
    }
    if (egui_scrollbar_h_rects(ctx, idx, &tr, &th, &ms)) {
        GuiRect hit_r = { tr.x1, (int16_t)(tr.y1 - 2), tr.x2, (int16_t)(tr.y2 + 1) };
        if (pt_in_rect(hit_r, x, y)) {
            if (out_track) *out_track = tr;
            if (out_thumb) *out_thumb = th;
            if (out_max_s) *out_max_s = ms;
            if (out_axis) *out_axis = 1u;
            return true;
        }
    }
    return false;
}

/**
 * Walk the ancestor chain from the topmost hit node to find the
 * first node whose scrollbar is hit by (x,y).
 *
 * @param ctx       Context.
 * @param x         Screen x.
 * @param y         Screen y.
 * @param out_track Output: track rect.
 * @param out_thumb Output: thumb rect.
 * @param out_max_s Output: max scroll.
 * @param out_axis  Output: axis.
 * @return           Node index, or EGUI_NULL_IDX.
 */
static GuiIdx hit_scrollbar(GuiCtx *ctx, int16_t x, int16_t y, GuiRect *out_track,
                            GuiRect *out_thumb, int32_t *out_max_s, uint8_t *out_axis)
{
    GuiIdx cur = egui_hit_test(ctx, x, y);
    while (cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur)) {
        if (scrollbar_hit_check(ctx, cur, x, y, out_track, out_thumb, out_max_s, out_axis)) {
            return cur;
        }
        cur = ctx->nodes[cur].parent;
    }
    return EGUI_NULL_IDX;
}

/**
 * Set the scroll position of @p idx's scrollbar to @p pos,
 * accounting for the drag offset (distance from the thumb's
 * leading edge where the drag started).  Dispatches to the
 * correct scroll setter for the node's widget type.
 *
 * @param ctx         Context.
 * @param idx         Node with a scrollbar.
 * @param axis        0 = vertical, 1 = horizontal.
 * @param pos         Screen coordinate along the drag axis.
 * @param drag_offset Offset from the thumb edge where the drag began.
 * Side effects: updates scroll position; invalidates the node.
 */
static void scrollbar_apply_pos(GuiCtx *ctx, GuiIdx idx, uint8_t axis, int16_t pos,
                                int16_t drag_offset)
{
    GuiRect tr, th;
    int32_t ms = 0;
    if (axis == 1u) {
#if EGUI_DESKTOP
        if (!egui_scrollbar_h_rects(ctx, idx, &tr, &th, &ms) || ms <= 0) return;
        int32_t track_w = (int32_t)tr.x2 - tr.x1 + 1;
        int32_t thumb_w = (int32_t)th.x2 - th.x1 + 1;
        int32_t span = track_w - thumb_w;
        if (span <= 0) return;
        int32_t rel = ((int32_t)pos - drag_offset) - tr.x1;
        if (rel < 0) rel = 0;
        if (rel > span) rel = span;
        int32_t scroll = (int32_t)((int64_t)rel * ms / span);
        if (scroll > 32767) scroll = 32767;
        GuiNode *n = &ctx->nodes[idx];
        if (n->scroll_x != (int16_t)scroll) {
            n->scroll_x = (int16_t)scroll;
            egui_layout_subtree(ctx, idx);
            egui_invalidate_node(ctx, idx);
        }
#else
        (void)ctx;
        (void)idx;
        (void)pos;
        (void)drag_offset;
#endif
        return;
    }
    if (!egui_scrollbar_rects(ctx, idx, &tr, &th, &ms) || ms <= 0) return;
    int32_t track_h = (int32_t)tr.y2 - tr.y1 + 1;
    int32_t thumb_h = (int32_t)th.y2 - th.y1 + 1;
    int32_t span = track_h - thumb_h;
    if (span <= 0) return;
    int32_t rel = ((int32_t)pos - drag_offset) - tr.y1;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    int32_t scroll = (int32_t)((int64_t)rel * ms / span);
    if (ctx->nodes[idx].tag == TAG_LIST) {
        egui_list_set_scroll(ctx, idx, scroll);
        return;
    }
    if (ctx->nodes[idx].tag == TAG_TREE) {
        egui_tree_set_scroll(ctx, idx, scroll);
        return;
    }
    if (ctx->nodes[idx].tag == TAG_TEXTAREA) {
        egui_textarea_set_scroll(ctx, idx, scroll);
        return;
    }
    if (ctx->nodes[idx].tag == TAG_GRIDVIEW) {
        egui_gridview_set_scroll(ctx, idx, scroll);
        return;
    }
    if (ctx->nodes[idx].tag == TAG_DOCVIEW) {
        egui_docview_set_scroll(ctx, idx, scroll);
        return;
    }
#if EGUI_DESKTOP
    GuiNode *n = &ctx->nodes[idx];
    if (scroll > 32767) scroll = 32767;
    if (n->scroll_y != (int16_t)scroll) {
        n->scroll_y = (int16_t)scroll;
        egui_layout_subtree(ctx, idx);
        egui_invalidate_node(ctx, idx);
    }
#endif
}

/**
 * Update the scrollbar-hover state (which node and which axis).
 * Invalidates the old and new scrollbar rects.
 *
 * @param ctx   Context.
 * @param idx   Node with a scrollbar, or EGUI_NULL_IDX.
 * @param axis  0 = vertical, 1 = horizontal.
 */
static void set_sb_hover(GuiCtx *ctx, GuiIdx idx, uint8_t axis)
{
    if (ctx->sb_hover_node == idx && ctx->sb_hover_axis == axis) return;
    if (ctx->sb_hover_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->sb_hover_node)) {
        egui_invalidate_node(ctx, ctx->sb_hover_node);
    }
    ctx->sb_hover_node = idx;
    ctx->sb_hover_axis = (idx == EGUI_NULL_IDX) ? 0u : axis;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
#if EGUI_DESKTOP
        egui__scrollbar_poke(ctx, idx);
#else
        egui_invalidate_node(ctx, idx);
#endif
    }
}

/**
 * Update which splitter sash is hovered.  Invalidates the old and
 * new sash rects.
 *
 * @param ctx   Context.
 * @param idx   Splitter node, or EGUI_NULL_IDX.
 */
static void set_split_hover(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->split_hover_node == idx) return;
    if (ctx->split_hover_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->split_hover_node)) {
        egui_invalidate_node(ctx, ctx->split_hover_node);
    }
    ctx->split_hover_node = idx;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        egui_invalidate_node(ctx, idx);
    }
}


/* ------------------------- pointer & cursor input ------------------------- */
/**
 * Handle a pointer-move (mouse or touch-drag) event at screen
 * coordinate (x,y).  The handler dispatches to the correct widget
 * based on the current interaction state:
 *   - open message box, menu, or combobox popup: handled there
 *   - list column resize: updates col_widths
 *   - splitter drag: moves the sash
 *   - scrollbar drag: updates scroll position
 *   - open select popup: updates hover item
 *   - otherwise: hit-test and update hover state for all widgets
 *
 * @param ctx  Context.
 * @param x    Screen x.
 * @param y    Screen y.
 * Side effects: updates hover, press, and scroll state; invalidates
 *   affected nodes.
 */
void egui_input_pointer_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    ctx->pointer_x = x;
    ctx->pointer_y = y;
    if (egui__msgbox_move(ctx, x, y)) return;
    if (egui__cmdpalette_move(ctx, x, y)) return;
    if (egui_menu_is_open(ctx)) {
        uint8_t depth = egui_menu_depth(ctx);
        bool in_any = false;
        for (int16_t lv = (int16_t)depth - 1; lv >= 0; lv--) {
            GuiRect mr;
            if (!egui_menu_level_rect(ctx, (uint8_t)lv, &mr) || !pt_in_rect(mr, x, y)) continue;
            in_any = true;
            int16_t item = egui__menu_item_at_level(ctx, (uint8_t)lv, mr, y);
            int16_t *hp = egui__menu_level_hover_ptr(ctx, (uint8_t)lv);
            if (hp && *hp != item) {
                *hp = item;
                egui_invalidate(ctx, mr);
            }
            const GuiMenuItem *items = egui__menu_level_items(ctx, (uint8_t)lv);
            uint16_t cnt = egui__menu_level_count(ctx, (uint8_t)lv);
            if (item >= 0 && (uint16_t)item < cnt && items[item].submenu &&
                items[item].submenu_count > 0u && (uint8_t)(lv + 1) < EGUI_MENU_MAX_DEPTH) {
                egui__menu_open_sub(ctx, (uint8_t)lv, (uint16_t)item);
            } else if ((uint8_t)(lv + 1) < ctx->menu.depth) {
                egui__menu_close_from(ctx, (uint8_t)(lv + 1));
            }
            break;
        }
        if (!in_any) {
            if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                int16_t bi = egui__menubar_hit_item(ctx, ctx->menu.owner_menubar, x, y);
                if (bi >= 0 && bi != ctx->menu.owner_bar_idx) {
                    egui__menu_open_bar_item(ctx, ctx->menu.owner_menubar, (uint16_t)bi);
                    set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
                    set_hover(ctx, ctx->menu.owner_menubar);
                    return;
                }
            }
            if (depth > 0u) {
                uint8_t top = (uint8_t)(depth - 1u);
                int16_t *hp = egui__menu_level_hover_ptr(ctx, top);
                GuiRect mr;
                if (hp && *hp != -1 && egui_menu_level_rect(ctx, top, &mr)) {
                    *hp = -1;
                    egui_invalidate(ctx, mr);
                }
            }
        }
        set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
        set_split_hover(ctx, EGUI_NULL_IDX);
        set_hover(ctx, EGUI_NULL_IDX);
        return;
    }
    if (egui__autocomplete_move(ctx, x, y)) {
        set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
        set_split_hover(ctx, EGUI_NULL_IDX);
        set_hover(ctx, EGUI_NULL_IDX);
        return;
    }
    if (ctx->list_resize_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->list_resize_node)) {
        egui__list_apply_resize(ctx, x);
        return;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->split_drag_node)) {
        egui__splitter_drag_move(ctx, x, y);
        return;
    }
    if (ctx->sb_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->sb_drag_node)) {
        scrollbar_apply_pos(ctx, ctx->sb_drag_node, ctx->sb_drag_axis,
                            ctx->sb_drag_axis ? x : y, ctx->sb_drag_offset);
        return;
    }
    if (egui__combobox_popup_move(ctx, x, y)) {
        set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
        set_split_hover(ctx, EGUI_NULL_IDX);
        set_hover(ctx, ctx->open_combo);
        return;
    }
    if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
        GuiRect pr;
        int16_t ih = 0;
        if (egui_select_popup_rect(ctx, ctx->open_select, &pr, &ih) && pt_in_rect(pr, x, y)) {
            int16_t item = popup_item_at(ctx, ctx->open_select, pr, ih, y);
            if (item != ctx->select_hover_item) {
                ctx->select_hover_item = item;
                egui_invalidate(ctx, pr);
            }
            set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
            set_split_hover(ctx, EGUI_NULL_IDX);
            set_hover(ctx, ctx->open_select);
            return;
        }
        if (ctx->select_hover_item != -1 &&
            egui_select_popup_rect(ctx, ctx->open_select, &pr, &ih)) {
            ctx->select_hover_item = -1;
            egui_invalidate(ctx, pr);
        }
    }
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    uint8_t sb_axis = 0u;
    GuiIdx sb_h = hit_scrollbar(ctx, x, y, &sb_tr, &sb_th, &sb_ms, &sb_axis);
    set_sb_hover(ctx, sb_h, sb_axis);
    GuiIdx leaf_hit = egui_hit_test(ctx, x, y);
    GuiIdx sp_h = (sb_h == EGUI_NULL_IDX) ? egui__splitter_hit_sash(ctx, leaf_hit, x, y) : EGUI_NULL_IDX;
    GuiIdx hit = pressable_from(ctx, leaf_hit);
    set_hover(ctx, hit);
    set_split_hover(ctx, sp_h);
    if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_TABS) {
        GuiTabsSlot *ts = egui__tabs_find_slot(ctx, hit);
        bool on_close = false;
        int16_t ti = egui__tabs_hit_at(ctx, hit, x, y, &on_close);
        int16_t hc = on_close ? ti : -1;
        if (ts && (ts->hover_tab != ti || ts->hover_close != hc)) {
            ts->hover_tab = ti;
            ts->hover_close = hc;
            egui_invalidate_node(ctx, hit);
        }
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SPINBOX) {
        int8_t sp = spinbox_hit_part(ctx, hit, x);
        if (ctx->spin_hover_part != sp) {
            ctx->spin_hover_part = sp;
            egui_invalidate_node(ctx, hit);
        }
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_LIST) {
        GuiListSlot *ls = egui__list_find_slot(ctx, hit);
        int32_t hr = ls ? egui__list_row_at_y(ctx, hit, ls, y) : -1;
        int8_t hd = egui__list_hit_header_div(ctx, hit, x, y);
        if (ctx->list_hover_div != hd) {
            ctx->list_hover_div = hd;
            egui_invalidate_node(ctx, hit);
        }
        if (ls && ls->hover_row != hr) {
            ls->hover_row = hr;
            egui_invalidate_node(ctx, hit);
        }
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_MENUBAR) {
        GuiMenubarSlot *mb = egui__menubar_find_slot(ctx, hit);
        int16_t bi = mb ? egui__menubar_hit_item(ctx, hit, x, y) : -1;
        if (mb && mb->hover_idx != bi) {
            mb->hover_idx = bi;
            egui_invalidate_node(ctx, hit);
        }
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ACCORDION) {
        egui__accordion_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_TREE) {
        egui__tree_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_KEYBOARD) {
        egui__keyboard_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_CHART) {
        egui__chart_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_DATEPICKER) {
        egui__datepicker_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SEGMENTED) {
        egui__segmented_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_CHIP) {
        egui__chip_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_BREADCRUMB) {
        egui__breadcrumb_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_PAGINATION) {
        egui__pagination_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_GRIDVIEW) {
        egui__gridview_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_RICHTEXT) {
        egui__richtext_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_DOCVIEW) {
        egui__docview_hover(ctx, hit, x, y);
    }
}

/**
 * Handle a pointer-leave event: clear all hover state and hide the
 * active tooltip.
 *
 * @param ctx  Context.
 * Side effects: resets ctx->hovered_node, ctx->sb_hover_node,
 *   ctx->split_hover_node, tooltip state.
 */
void egui_input_pointer_leave(GuiCtx *ctx)
{
    egui__hide_active_tooltip(ctx);
    set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
    set_split_hover(ctx, EGUI_NULL_IDX);
    ctx->list_hover_div = -1;
    set_hover(ctx, EGUI_NULL_IDX);
}

/**
 * Return the mouse cursor shape that should be shown based on the
 * current interaction state.  Priority order:
 *   1. Column resize in progress -> RESIZE_H
 *   2. Splitter drag in progress -> RESIZE_H / RESIZE_V
 *   3. Splitter sash hovered      -> RESIZE_H / RESIZE_V
 *   4. Hovered node disabled     -> NOT_ALLOWED or DEFAULT
 *   5. List divider hovered      -> RESIZE_H
 *   6. CSS cursor override       -> as set by stylesheet
 *   7. Widget-specific defaults  -> TEXT, POINTER, etc.
 *
 * @param ctx  Context.
 * @return     GuiCursor value.
 */
GuiCursor egui_get_cursor(const GuiCtx *ctx)
{
    if (egui_cmdpalette_is_open(ctx)) return egui__cmdpalette_cursor(ctx);
    if (egui_autocomplete_is_open(ctx)) {
        GuiCursor ac_cur = egui__autocomplete_cursor(ctx);
        if (ac_cur != EGUI_CURSOR_DEFAULT) return ac_cur;
    }
    if (ctx->list_resize_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->list_resize_node)) {
        return EGUI_CURSOR_RESIZE_H;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->split_drag_node)) {
        uint8_t orient = EGUI_SPLIT_HORIZONTAL;
        egui__splitter_defaults(ctx, ctx->split_drag_node, &orient, (int16_t *)0,
                                (int16_t *)0, (int16_t *)0, (int16_t *)0);
        return (orient == EGUI_SPLIT_VERTICAL) ? EGUI_CURSOR_RESIZE_V : EGUI_CURSOR_RESIZE_H;
    }
    if (ctx->split_hover_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->split_hover_node) &&
        !(ctx->nodes[ctx->split_hover_node].state & ST_DISABLED)) {
        uint8_t orient = EGUI_SPLIT_HORIZONTAL;
        egui__splitter_defaults(ctx, ctx->split_hover_node, &orient, (int16_t *)0,
                                (int16_t *)0, (int16_t *)0, (int16_t *)0);
        return (orient == EGUI_SPLIT_VERTICAL) ? EGUI_CURSOR_RESIZE_V : EGUI_CURSOR_RESIZE_H;
    }
    if (!egui__node_alive(ctx, ctx->hovered_node)) return EGUI_CURSOR_DEFAULT;
    const GuiNode *n = &ctx->nodes[ctx->hovered_node];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (n->state & ST_DISABLED) {
        return (st.cursor == EGUI_CURSOR_NOT_ALLOWED) ? EGUI_CURSOR_NOT_ALLOWED
                                                      : EGUI_CURSOR_DEFAULT;
    }
    if (n->tag == TAG_LIST && ctx->list_hover_div >= 0) return EGUI_CURSOR_RESIZE_H;
    if (st.cursor != EGUI_CURSOR_DEFAULT) return (GuiCursor)st.cursor;
    if (n->tag == TAG_INPUT) return EGUI_CURSOR_TEXT;
    if (n->tag == TAG_TEXTAREA) {
        return (ctx->sb_hover_node == ctx->hovered_node) ? EGUI_CURSOR_DEFAULT : EGUI_CURSOR_TEXT;
    }
    if (n->tag == TAG_GRIDVIEW) {
        return (ctx->sb_hover_node == ctx->hovered_node) ? EGUI_CURSOR_DEFAULT : EGUI_CURSOR_POINTER;
    }
    if (n->tag == TAG_RICHTEXT) {
        if (egui__richtext_has_hover_link(ctx, ctx->hovered_node)) return EGUI_CURSOR_POINTER;
        return egui__richtext_is_selectable(ctx, ctx->hovered_node) ? EGUI_CURSOR_TEXT
                                                                   : EGUI_CURSOR_DEFAULT;
    }
    if (n->tag == TAG_DOCVIEW) {
        return (ctx->sb_hover_node == ctx->hovered_node)
                   ? EGUI_CURSOR_DEFAULT
                   : egui__docview_cursor(ctx, ctx->hovered_node);
    }
    if (n->tag == TAG_ACCORDION) {
        return egui__accordion_is_header_hovered(ctx, ctx->hovered_node)
                   ? EGUI_CURSOR_POINTER
                   : EGUI_CURSOR_DEFAULT;
    }
    if (n->tag == TAG_ARC) {
        return egui__arc_is_readonly(ctx, ctx->hovered_node)
                   ? EGUI_CURSOR_DEFAULT
                   : EGUI_CURSOR_POINTER;
    }
    if (n->tag == TAG_COMBOBOX) return egui__combobox_cursor(ctx, ctx->hovered_node);
    if (is_interactive_tag(n->tag) || n->on_click) return EGUI_CURSOR_POINTER;
    return EGUI_CURSOR_DEFAULT;
}


/* ------------------------- focus management ------------------------- */
/**
 * Move keyboard focus to @p idx.  The previously focused node loses
 * ST_FOCUSED; the new node gains it.  Both nodes are invalidated.
 * Desktop: clears the IME composition buffer on focus change.
 *
 * @param ctx  Context.
 * @param idx  Node to focus, or EGUI_NULL_IDX to clear focus.
 * Side effects: updates ctx->focused_node; sets/clears ST_FOCUSED.
 */
static void set_focus(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->focused_node == idx) return;
    if (ctx->autocomplete.open && ctx->autocomplete.owner_node != EGUI_NULL_IDX &&
        idx != ctx->autocomplete.owner_node) {
        egui_autocomplete_close(ctx);
    }
#if EGUI_DESKTOP
    ctx->ime_comp[0] = '\0';
#endif
    if (ctx->focused_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->focused_node)) {
        ctx->nodes[ctx->focused_node].state &= (uint8_t)~ST_FOCUSED;
        egui_invalidate_node(ctx, ctx->focused_node);
    }
    ctx->focused_node = idx;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        ctx->nodes[idx].state |= ST_FOCUSED;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Public wrapper around set_focus for cross-TU access.
 */
void egui__set_focus(GuiCtx *ctx, GuiIdx idx)
{
    set_focus(ctx, idx);
}


/* ------------------------- byte & UTF-8 helpers ------------------------- */
/**
 * Copy @p n bytes from src to dst.  No overlap handling.
 * Used for non-overlapping string copies where memcpy is unavailable
 * on target platforms.
 */
static void bytes_copy(char *dst, const char *src, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) dst[i] = src[i];
}

/**
 * Memmove: copy @p n bytes from src to dst, handling overlapping
 * ranges correctly (forward or backward depending on dst vs src).
 */
static void bytes_move(char *dst, const char *src, uint16_t n)
{
    if (dst == src || n == 0) return;
    if (dst < src) {
        for (uint16_t i = 0; i < n; i++) dst[i] = src[i];
    } else {
        for (uint16_t i = n; i > 0; i--) dst[i - 1] = src[i - 1];
    }
}

/**
 * Return the length of @p s (up to the NUL terminator), capped at
 * @p max_len.  Returns 0 for NULL.
 */
static uint16_t cstr_len_cap(const char *s, uint16_t max_len)
{
    if (!s) return 0;
    uint16_t n = 0;
    while (n < max_len && s[n]) n++;
    return n;
}

/**
 * @return true if @p b is a UTF-8 continuation byte (0x80-0xBF).
 */
static bool utf8_is_cont(uint8_t b)
{
    return (b & 0xC0u) == 0x80u;
}

/**
 * Walk backward from @p pos to the start of the UTF-8 code point
 * that contains pos.  Returns the byte index of that code point.
 *
 * @param s    UTF-8 string (byte buffer).
 * @param pos  Byte index to walk back from (0-based).
 * @return      Byte index of the leading byte of the code point.
 */
static uint16_t utf8_prev(const char *s, uint16_t pos)
{
    if (pos == 0) return 0;
    pos--;
    while (pos > 0 && utf8_is_cont((uint8_t)s[pos])) pos--;
    return pos;
}

/**
 * Walk forward from @p pos to the end of the current UTF-8 code
 * point.  Returns the byte index of the next code point.
 *
 * @param s    UTF-8 string.
 * @param len  Length of s in bytes.
 * @param pos  Byte index of the current code point's leading byte.
 * @return      Byte index of the next code point (or len).
 */
static uint16_t utf8_next(const char *s, uint16_t len, uint16_t pos)
{
    if (pos >= len) return len;
    pos++;
    while (pos < len && utf8_is_cont((uint8_t)s[pos])) pos++;
    return pos;
}

/**
 * Decode the UTF-8 code point at byte offset @p pos.
 *
 * @param s      UTF-8 string.
 * @param len    Length in bytes.
 * @param pos    Byte index of the leading byte.
 * @param out_cp Output: decoded code point (may be NULL).
 * @return        Byte index of the next code point.
 */
static uint16_t utf8_decode_cp(const char *s, uint16_t len, uint16_t pos, uint32_t *out_cp)
{
    uint8_t b0 = (uint8_t)s[pos];
    if (b0 < 0x80u) {
        if (out_cp) *out_cp = b0;
        return (uint16_t)(pos + 1u);
    }
    uint16_t nxt = utf8_next(s, len, pos);
    uint16_t nbytes = (uint16_t)(nxt - pos);
    uint32_t cp = b0;
    if (nbytes == 2u && (b0 & 0xE0u) == 0xC0u) {
        cp = ((uint32_t)(b0 & 0x1Fu) << 6) | ((uint8_t)s[pos + 1u] & 0x3Fu);
    } else if (nbytes == 3u && (b0 & 0xF0u) == 0xE0u) {
        cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)((uint8_t)s[pos + 1u] & 0x3Fu) << 6) |
             ((uint8_t)s[pos + 2u] & 0x3Fu);
    } else if (nbytes == 4u && (b0 & 0xF8u) == 0xF0u) {
        cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)((uint8_t)s[pos + 1u] & 0x3Fu) << 12) |
             ((uint32_t)((uint8_t)s[pos + 2u] & 0x3Fu) << 6) | ((uint8_t)s[pos + 3u] & 0x3Fu);
    }
    if (out_cp) *out_cp = cp;
    return nxt;
}

/**
 * Public wrapper around utf8_prev for cross-TU access.
 */
uint16_t egui__utf8_prev(const char *s, uint16_t pos)
{
    return utf8_prev(s, pos);
}

/**
 * Public wrapper around utf8_next for cross-TU access.
 */
uint16_t egui__utf8_next(const char *s, uint16_t len, uint16_t pos)
{
    return utf8_next(s, len, pos);
}

/**
 * Public wrapper around utf8_decode_cp for cross-TU access.
 */
uint16_t egui__utf8_decode_cp(const char *s, uint16_t len, uint16_t pos, uint32_t *out_cp)
{
    return utf8_decode_cp(s, len, pos, out_cp);
}

/**
 * Find the byte offset of the UTF-8 character that is under
 * screen-relative x coordinate @p rel_x.  Uses the font backend
 * (desktop) or the bitmap font advance table (MCU) to measure
 * character widths.
 *
 * @param ctx        Context.
 * @param s          UTF-8 string.
 * @param len        Length in bytes.
 * @param rel_x      Relative x from the start of the string, in px.
 * @param font_size  Font size in px (used by backend).
 * @return           Byte index of the hit character.
 */
uint16_t egui__hit_byte(const GuiCtx *ctx, const char *s, uint16_t len,
                        int16_t rel_x, uint8_t font_size)
{
    if (!ctx || !s || len == 0u || rel_x <= 0) return 0u;
    int32_t cur_x = 0;
    uint16_t i = 0u;
    while (i < len && s[i]) {
        uint16_t nxt = utf8_next(s, len, i);
        uint16_t clen = (uint16_t)(nxt - i);
        if (clen > 7u) clen = 7u;
        char tmp[8];
        for (uint16_t k = 0u; k < clen; k++) tmp[k] = s[i + k];
        tmp[clen] = '\0';
        uint16_t dummy = 0u;
        int16_t adv = egui__cp_width(ctx, tmp, &dummy, font_size);
        if (rel_x < cur_x + (int32_t)adv / 2) return i;
        cur_x += adv;
        i = nxt;
    }
    return len;
}

static GuiInputSlot *get_input_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiInputSlot *)0;
#if EGUI_DESKTOP
    GuiIdx slot_idx = ctx->nodes[idx].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return (GuiInputSlot *)0;
    GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != idx || !slot->buf || slot->cap == 0) return (GuiInputSlot *)0;
    return slot;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            GuiInputSlot *slot = &ctx->inputs[i];
            return (slot->buf && slot->cap > 0) ? slot : (GuiInputSlot *)0;
        }
    }
    return (GuiInputSlot *)0;
#endif
}

static const GuiInputSlot *get_input_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiInputSlot *)0;
#if EGUI_DESKTOP
    GuiIdx slot_idx = ctx->nodes[idx].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return (const GuiInputSlot *)0;
    const GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != idx || !slot->buf || slot->cap == 0) return (const GuiInputSlot *)0;
    return slot;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            const GuiInputSlot *slot = &ctx->inputs[i];
            return (slot->buf && slot->cap > 0) ? slot : (const GuiInputSlot *)0;
        }
    }
    return (const GuiInputSlot *)0;
#endif
}

/**
 * Compute the pixel x offset of the caret at byte position
 * @p byte_pos in a UTF-8 string.  Uses the font backend (desktop)
 * or the bitmap font advance table (MCU).  Falls back to a
 * fixed 8-px-per-char estimate when no font is set.
 *
 * @param ctx       Context.
 * @param utf8      UTF-8 string.
 * @param byte_pos  Byte index of the caret.
 * @param font_size Font size (used by backend).
 * @return          Pixel x offset.
 */
static int16_t input_caret_x(const GuiCtx *ctx, const char *utf8, uint16_t byte_pos,
                             uint8_t font_size)
{
    if (!utf8 || byte_pos == 0) return 0;
#if EGUI_DESKTOP
    if (ctx->font_backend && ctx->font_backend->caret_x) {
        return ctx->font_backend->caret_x(ctx->font_backend->user, utf8, byte_pos, font_size);
    }
#else
    (void)font_size;
#endif
    if (ctx->font) {
        int32_t total = 0;
        for (uint16_t i = 0; i < byte_pos && utf8[i]; i++) {
            uint8_t ch = (uint8_t)utf8[i];
            if (utf8_is_cont(ch)) continue;
            uint16_t adv = ctx->font->max_width;
            if (ch >= ctx->font->first_code && ch <= ctx->font->last_code) {
                adv = ctx->font->adv[ch - ctx->font->first_code];
            }
            total += adv;
        }
        return (int16_t)(total > 32767 ? 32767 : total);
    }
    return (int16_t)(byte_pos * 8);
}

/**
 * Find the byte offset of the character under @p target_x in a
 * UTF-8 string (used for input-field click-to-position-caret).
 *
 * @param ctx       Context.
 * @param utf8      UTF-8 string.
 * @param target_x  Screen-relative x, in px.
 * @param font_size Font size.
 * @return          Byte index of the hit character.
 */
static uint16_t input_hit_byte(const GuiCtx *ctx, const char *utf8, int16_t target_x,
                               uint8_t font_size)
{
    if (!utf8 || target_x <= 0) return 0;
#if EGUI_DESKTOP
    if (ctx->font_backend && ctx->font_backend->hit_byte) {
        return ctx->font_backend->hit_byte(ctx->font_backend->user, utf8, target_x, font_size);
    }
#else
    (void)font_size;
#endif
    uint16_t len = cstr_len_cap(utf8, 0xFFFEu);
    if (ctx->font) {
        int32_t cur_x = 0;
        uint16_t i = 0;
        while (i < len) {
            uint16_t nxt = utf8_next(utf8, len, i);
            uint8_t ch = (uint8_t)utf8[i];
            uint16_t adv = ctx->font->max_width;
            if (ch >= ctx->font->first_code && ch <= ctx->font->last_code) {
                adv = ctx->font->adv[ch - ctx->font->first_code];
            }
            if (target_x < cur_x + (int32_t)adv / 2) return i;
            cur_x += adv;
            i = nxt;
        }
        return len;
    }
    uint16_t approx = (uint16_t)(target_x / 8);
    return approx > len ? len : approx;
}

/**
 * Return the pixel width of a single asterisk ('*') character,
 * used for password-field masking.  Falls back to 8 px if the font
 * does not have an entry.
 *
 * @param ctx       Context.
 * @param font_size Font size.
 * @return          Width in px.
 */
static int16_t input_star_w(const GuiCtx *ctx, uint8_t font_size)
{
    int16_t w = input_caret_x(ctx, "*", 1u, font_size);
    return w > 0 ? w : 8;
}

/**
 * Compute the caret x position for an input slot, accounting for
 * password masking (asterisk width x code-point count).
 *
 * @param ctx       Context.
 * @param slot      The input slot.
 * @param byte_pos  Byte index of the caret.
 * @param font_size Font size.
 * @return          Pixel x offset.
 */
static int16_t input_caret_x_slot(const GuiCtx *ctx, const GuiInputSlot *slot, uint16_t byte_pos,
                                  uint8_t font_size)
{
    if (!slot || !slot->buf || byte_pos == 0u) return 0;
    if (byte_pos > slot->len) byte_pos = slot->len;
    if ((slot->flags & EGUI_INPUT_PASSWORD) != 0u) {
        int32_t cps = 0;
        for (uint16_t i = 0u; i < byte_pos && slot->buf[i]; i++) {
            if (!utf8_is_cont((uint8_t)slot->buf[i])) cps++;
        }
        int32_t total = cps * (int32_t)input_star_w(ctx, font_size);
        return (int16_t)(total > 32767 ? 32767 : total);
    }
    return input_caret_x(ctx, slot->buf, byte_pos, font_size);
}

/**
 * Find the byte offset under a screen x in an input slot,
 * accounting for password masking.
 *
 * @param ctx       Context.
 * @param slot      The input slot.
 * @param target_x  Screen-relative x, in px.
 * @param font_size Font size.
 * @return          Byte index.
 */
static uint16_t input_hit_byte_slot(const GuiCtx *ctx, const GuiInputSlot *slot,
                                    int16_t target_x, uint8_t font_size)
{
    if (!slot || !slot->buf || target_x <= 0) return 0u;
    if ((slot->flags & EGUI_INPUT_PASSWORD) != 0u) {
        int16_t sw = input_star_w(ctx, font_size);
        int32_t cur_x = 0;
        uint16_t i = 0u;
        while (i < slot->len) {
            uint16_t nxt = utf8_next(slot->buf, slot->len, i);
            if (target_x < cur_x + (int32_t)sw / 2) return i;
            cur_x += sw;
            i = nxt;
        }
        return slot->len;
    }
    return input_hit_byte(ctx, slot->buf, target_x, font_size);
}

/**
 * Adjust the input slot's horizontal scroll so the caret is
 * visible within the inner content area.  Scrolls left if the
 * caret is off the left edge, scrolls right if off the right edge.
 *
 * @param ctx   Context.
 * @param n     The INPUT node.
 * @param slot  The input slot (mutable).
 */
static void input_sync_scroll(const GuiCtx *ctx, const GuiNode *n, GuiInputSlot *slot)
{
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    if (inner_w <= 4) return;
    int16_t cx = input_caret_x_slot(ctx, slot, slot->caret, st.font_size);
    if (cx - slot->scroll_x < 0) slot->scroll_x = cx;
    if (cx - slot->scroll_x > inner_w - 4) slot->scroll_x = (int16_t)(cx - (inner_w - 4));
    if (slot->scroll_x < 0) slot->scroll_x = 0;
}

/**
 * Delete bytes [a, b) from the input buffer, compacting the tail.
 * The caret and selection anchor are set to @p a.
 *
 * @param slot  The input slot (mutable).
 * @param a     Start byte index (inclusive).
 * @param b     End byte index (exclusive).
 * Side effects: rewrites slot->buf, slot->len, slot->caret,
 *   slot->sel_anchor.
 */
static void slot_delete_range(GuiInputSlot *slot, uint16_t a, uint16_t b)
{
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    if (b > slot->len) b = slot->len;
    if (a >= b) return;
    uint16_t tail = (uint16_t)(slot->len - b);
    bytes_move(slot->buf + a, slot->buf + b, (uint16_t)(tail + 1));
    slot->len = (uint16_t)(slot->len - (b - a));
    slot->caret = a;
    slot->sel_anchor = a;
}

#if EGUI_DESKTOP


/* ------------------------- desktop scroll helpers ------------------------- */
/**
 * [Desktop] Scroll a node's content by (dx, dy) pixels, clamped to
 * the maximum scrollable extent.  Only applies to nodes with
 * overflow: scroll or auto.  Triggers a relayout of the subtree.
 *
 * @param ctx  Context.
 * @param idx  Node to scroll.
 * @param dx   Horizontal delta, in px.
 * @param dy   Vertical delta, in px.
 * @return     true if the scroll position changed.
 */
static bool scroll_node_by(GuiCtx *ctx, GuiIdx idx, int16_t dx, int16_t dy)
{
    if (!egui__node_alive(ctx, idx)) return false;
    GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return false;
    if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;

    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;
    int16_t max_sx = (n->content_w > inner_w) ? (int16_t)(n->content_w - inner_w) : 0;
    int16_t max_sy = (n->content_h > inner_h) ? (int16_t)(n->content_h - inner_h) : 0;

    int32_t nsx = (int32_t)n->scroll_x + dx;
    int32_t nsy = (int32_t)n->scroll_y + dy;
    if (nsx < 0) nsx = 0;
    if (nsx > max_sx) nsx = max_sx;
    if (nsy < 0) nsy = 0;
    if (nsy > max_sy) nsy = max_sy;

    if (nsx == n->scroll_x && nsy == n->scroll_y) return false;
    n->scroll_x = (int16_t)nsx;
    n->scroll_y = (int16_t)nsy;
    egui_layout_subtree(ctx, idx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * [Desktop] Depth-first search for the first node under @p idx
 * that has overflow scroll/auto and content taller than its box.
 * Used as a fallback for Page-Up/Page-Down when the focused node
 * is not itself scrollable.
 *
 * @param ctx  Context.
 * @param idx  Node to start the search from.
 * @return     First scrollable node, or EGUI_NULL_IDX.
 */
static GuiIdx find_first_scrollable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return EGUI_NULL_IDX;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return EGUI_NULL_IDX;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return EGUI_NULL_IDX;
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if ((st.overflow == OVERFLOW_SCROLL || st.overflow == OVERFLOW_AUTO) &&
        n->content_h > inner_h) {
        return idx;
    }
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        GuiIdx found = find_first_scrollable(ctx, c);
        if (found != EGUI_NULL_IDX) return found;
    }
    return EGUI_NULL_IDX;
}
#endif


/* ------------------------- touch input ------------------------- */
/**
 * Handle a click on a CHECKBOX, SWITCH, or RADIO node:
 *   - CHECKBOX / SWITCH: toggle ST_CHECKED.
 *   - RADIO: uncheck all sibling RADIOs, then check this one.
 *
 * @param ctx  Context.
 * @param idx  Node that was clicked.
 */
static void activate_toggle_or_radio(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (n->tag == TAG_CHECKBOX || n->tag == TAG_SWITCH) {
        egui_toggle_state(ctx, idx, ST_CHECKED);
    } else if (n->tag == TAG_RADIO) {
        if (n->parent != EGUI_NULL_IDX && egui__node_alive(ctx, n->parent)) {
            for (GuiIdx sib = ctx->nodes[n->parent].first_child; sib != EGUI_NULL_IDX;
                 sib = ctx->nodes[sib].next_sibling) {
                if (sib != idx && ctx->nodes[sib].tag == TAG_RADIO) {
                    egui_set_state(ctx, sib, ST_CHECKED, false);
                }
            }
        }
        egui_set_state(ctx, idx, ST_CHECKED, true);
    }
}

/**
 * Handle a touch press/release event at (x,y).  This is the
 * primary interaction entry point for touch displays.  The handler
 * dispatches to the correct widget based on the current state:
 *   - open message box, menu, combobox, or select popup: handled
 *     in those subsystems
 *   - scrollbar / list-divider / splitter / pageview drag: updates
 *     the in-progress drag
 *   - otherwise: hit-test and route to the target widget's
 *     touch-down / touch-up handlers
 *
 * @param ctx      Context.
 * @param x        Screen x.
 * @param y        Screen y.
 * @param pressed  true for touch-down, false for touch-up.
 * Side effects: updates press/touch/hover/scroll state; fires
 *   widget callbacks; invalidates affected nodes.
 */
void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    if (egui__msgbox_touch(ctx, x, y, pressed)) return;
    if (egui__cmdpalette_touch(ctx, x, y, pressed)) return;
    if (egui_menu_is_open(ctx)) {
        uint8_t depth = egui_menu_depth(ctx);
        int16_t hit_lv = -1;
        GuiRect hit_mr = { 0, 0, -1, -1 };
        for (int16_t lv = (int16_t)depth - 1; lv >= 0; lv--) {
            GuiRect mr;
            if (egui_menu_level_rect(ctx, (uint8_t)lv, &mr) && pt_in_rect(mr, x, y)) {
                hit_lv = lv;
                hit_mr = mr;
                break;
            }
        }
        if (pressed) {
            if (!ctx->touch_active) {
                if (hit_lv >= 0) {
                    ctx->touch_active = true;
                    ctx->touch_node = EGUI_NULL_IDX;
                    int16_t item = egui__menu_item_at_level(ctx, (uint8_t)hit_lv, hit_mr, y);
                    int16_t *hp = egui__menu_level_hover_ptr(ctx, (uint8_t)hit_lv);
                    if (hp) *hp = item;
                    egui_invalidate(ctx, hit_mr);
                    return;
                }
                if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                    int16_t bi = egui__menubar_hit_item(ctx, ctx->menu.owner_menubar, x, y);
                    if (bi == ctx->menu.owner_bar_idx) {
                        egui_menu_close(ctx);
                        ctx->touch_active = true;
                        ctx->touch_node = EGUI_NULL_IDX;
                        return;
                    }
                    if (bi >= 0) {
                        egui__menu_open_bar_item(ctx, ctx->menu.owner_menubar, (uint16_t)bi);
                        ctx->touch_active = true;
                        ctx->touch_node = EGUI_NULL_IDX;
                        return;
                    }
                }
                egui_menu_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
            if (hit_lv >= 0) {
                int16_t item = egui__menu_item_at_level(ctx, (uint8_t)hit_lv, hit_mr, y);
                int16_t *hp = egui__menu_level_hover_ptr(ctx, (uint8_t)hit_lv);
                if (hp && *hp != item) {
                    *hp = item;
                    egui_invalidate(ctx, hit_mr);
                }
            }
            return;
        }
        ctx->touch_active = false;
        ctx->touch_node = EGUI_NULL_IDX;
        if (hit_lv >= 0) {
            int16_t pick = egui__menu_item_at_level(ctx, (uint8_t)hit_lv, hit_mr, y);
            if (pick >= 0) egui__menu_dispatch_pick(ctx, (uint8_t)hit_lv, (uint16_t)pick);
            return;
        }
        if (ctx->menu.owner_menubar != EGUI_NULL_IDX &&
            egui__menubar_hit_item(ctx, ctx->menu.owner_menubar, x, y) >= 0) {
            return;
        }
        egui_menu_close(ctx);
        return;
    }
    if (egui__autocomplete_touch(ctx, x, y, pressed)) return;
    if (egui__combobox_popup_touch(ctx, x, y, pressed)) return;
    if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
        GuiRect pr;
        int16_t ih = 0;
        if (egui_select_popup_rect(ctx, ctx->open_select, &pr, &ih)) {
            bool in_popup = pt_in_rect(pr, x, y);
            if (pressed) {
                if (!ctx->touch_active) {
                    if (in_popup) {
                        ctx->touch_active = true;
                        ctx->touch_node = ctx->open_select;
                        ctx->select_hover_item = popup_item_at(ctx, ctx->open_select, pr, ih, y);
                        egui_invalidate(ctx, pr);
                        return;
                    }
                    close_select_popup(ctx);
                    ctx->touch_active = true;
                    ctx->touch_node = EGUI_NULL_IDX;
                    return;
                }
                if (ctx->touch_node == ctx->open_select && in_popup) {
                    int16_t item = popup_item_at(ctx, ctx->open_select, pr, ih, y);
                    if (item != ctx->select_hover_item) {
                        ctx->select_hover_item = item;
                        egui_invalidate(ctx, pr);
                    }
                }
                return;
            }
            if (ctx->touch_node == ctx->open_select) {
                GuiIdx sel = ctx->open_select;
                int16_t item = in_popup ? popup_item_at(ctx, sel, pr, ih, y) : -1;
                ctx->touch_node = EGUI_NULL_IDX;
                ctx->touch_active = false;
                if (item >= 0) commit_select_index(ctx, sel, (uint16_t)item);
                return;
            }
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->touch_active = false;
            return;
        }
        close_select_popup(ctx);
    }

    GuiIdx leaf = egui_hit_test(ctx, x, y);
    GuiIdx hit = pressable_from(ctx, leaf);

    if (pressed) {
        egui__hide_active_tooltip(ctx);
        if (!ctx->touch_active && egui_popover_is_open(ctx)) {
            GuiRect pop_r;
            if (egui_popover_rect(ctx, &pop_r) && !pt_in_rect(pop_r, x, y)) {
                egui_popover_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        }
        if (!ctx->touch_active && egui_modal_is_open(ctx)) {
            const GuiNode *mn = &ctx->nodes[ctx->modal.node];
            GuiRect mrect = { mn->x, mn->y, (int16_t)(mn->x + mn->w - 1), (int16_t)(mn->y + mn->h - 1) };
            if (!pt_in_rect(mrect, x, y)) {
                if (ctx->modal.dismiss_backdrop) egui_modal_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        } else if (!ctx->touch_active && egui_drawer_is_open(ctx)) {
            GuiRect drw_r;
            if (egui_drawer_rect(ctx, &drw_r) && !pt_in_rect(drw_r, x, y)) {
                if (ctx->drawer.dismiss_backdrop) egui_drawer_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        }
        if (!ctx->touch_active) {
            GuiRect sb_tr, sb_th;
            int32_t sb_ms = 0;
            uint8_t sb_axis = 0u;
            GuiIdx sb = hit_scrollbar(ctx, x, y, &sb_tr, &sb_th, &sb_ms, &sb_axis);
            if (sb != EGUI_NULL_IDX) {
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                ctx->sb_drag_node = sb;
                ctx->sb_drag_axis = sb_axis;
                if (sb_axis == 1u) {
                    if (x >= sb_th.x1 && x <= sb_th.x2) {
                        ctx->sb_drag_offset = (int16_t)(x - sb_th.x1);
                    } else {
                        int16_t th_w = (int16_t)(sb_th.x2 - sb_th.x1 + 1);
                        ctx->sb_drag_offset = (int16_t)(th_w / 2);
                        scrollbar_apply_pos(ctx, sb, 1u, x, ctx->sb_drag_offset);
                    }
                } else {
                    if (y >= sb_th.y1 && y <= sb_th.y2) {
                        ctx->sb_drag_offset = (int16_t)(y - sb_th.y1);
                    } else {
                        int16_t th_h = (int16_t)(sb_th.y2 - sb_th.y1 + 1);
                        ctx->sb_drag_offset = (int16_t)(th_h / 2);
                        scrollbar_apply_pos(ctx, sb, 0u, y, ctx->sb_drag_offset);
                    }
                }
                egui_invalidate_node(ctx, sb);
                return;
            }
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_LIST) {
                int8_t hdiv = egui__list_hit_header_div(ctx, hit, x, y);
                if (hdiv >= 0) {
                    GuiListSlot *ls = egui__list_find_slot(ctx, hit);
                    int16_t cx[EGUI_LIST_MAX_COLS];
                    int16_t cw[EGUI_LIST_MAX_COLS];
                    uint8_t cols = ls ? egui_list_col_rects(ctx, hit, cx, cw) : 0u;
                    if (ls && (uint8_t)hdiv < cols) {
                        for (uint8_t c = 0u; c < cols; c++) {
                            ls->col_widths[c] = (uint16_t)(cw[c] < 24 ? 24 : cw[c]);
                        }
                        ctx->list_resize_node = hit;
                        ctx->list_resize_col = hdiv;
                        ctx->list_hover_div = hdiv;
                        ctx->list_resize_start_x = x;
                        ctx->list_resize_start_w = ls->col_widths[(uint8_t)hdiv];
                        ctx->touch_active = true;
                        ctx->touch_node = EGUI_NULL_IDX;
                        egui_invalidate_node(ctx, hit);
                        return;
                    }
                }
            }
            {
                GuiIdx sp = egui__splitter_hit_sash(ctx, egui_hit_test(ctx, x, y), x, y);
                if (sp != EGUI_NULL_IDX) {
                    egui__splitter_drag_start(ctx, sp, x, y);
                    ctx->touch_active = true;
                    ctx->touch_node = EGUI_NULL_IDX;
                    egui_invalidate_node(ctx, sp);
                    return;
                }
            }
            {
                GuiIdx pv = egui__pageview_find_ancestor(ctx, leaf);
                if (pv != EGUI_NULL_IDX) {
                    egui__pageview_drag_begin(ctx, pv, x, y);
                    ctx->pv_drag_node = pv;
                }
            }
            ctx->touch_active = true;
            ctx->touch_node = hit;
            if (ctx->pressed_node != hit) {
                if (ctx->pressed_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pressed_node)) {
                    ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                    egui_invalidate_node(ctx, ctx->pressed_node);
                }
                ctx->pressed_node = hit;
                if (hit != EGUI_NULL_IDX) {
                    ctx->nodes[hit].state |= ST_PRESSED;
                    egui_invalidate_node(ctx, hit);
                }
            }
            /* focus follows the finger on touch devices (virtual keyboard preserves target focus) */
            if (hit != EGUI_NULL_IDX && is_interactive_tag(ctx->nodes[hit].tag) &&
                ctx->nodes[hit].tag != TAG_KEYBOARD) {
                set_focus(ctx, hit);
            }
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SLIDER) {
                slider_update_from_x(ctx, hit, x, true);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SPINBOX) {
                ctx->spin_press_part = spinbox_hit_part(ctx, hit, x);
                egui_invalidate_node(ctx, hit);
            }
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_INPUT) {
                GuiInputSlot *slot = get_input_slot(ctx, hit);
                if (slot) {
                    const GuiNode *in = &ctx->nodes[hit];
                    CssComputed st;
                    egui_resolve_style(ctx, in, &st);
                    int16_t inset = (int16_t)(st.pad + st.border_w);
                    int16_t rel_x = (int16_t)(x - (in->x + inset) + slot->scroll_x);
                    uint16_t pos = input_hit_byte_slot(ctx, slot, rel_x, st.font_size);
                    slot->caret = pos;
                    slot->sel_anchor = pos;
#if EGUI_DESKTOP
                    ctx->ime_comp[0] = '\0';
#endif
                    input_sync_scroll(ctx, in, slot);
                    egui_invalidate_node(ctx, hit);
                }
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_TEXTAREA) {
                egui__textarea_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_KEYBOARD) {
                egui__keyboard_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ROLLER) {
                egui__roller_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_COMBOBOX) {
                egui__combobox_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_COLORPICKER) {
                egui__colorpicker_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_RICHTEXT) {
                egui__richtext_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_DOCVIEW) {
                egui__docview_touch_down(ctx, hit, x, y);
            }
        } else {
            if (ctx->list_resize_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->list_resize_node)) {
                egui__list_apply_resize(ctx, x);
                return;
            }
            if (ctx->split_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->split_drag_node)) {
                egui__splitter_drag_move(ctx, x, y);
                return;
            }
            if (ctx->sb_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->sb_drag_node)) {
                scrollbar_apply_pos(ctx, ctx->sb_drag_node, ctx->sb_drag_axis,
                                    ctx->sb_drag_axis ? x : y, ctx->sb_drag_offset);
                return;
            }
            if (ctx->pv_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pv_drag_node)) {
                if (egui__pageview_drag_move(ctx, ctx->pv_drag_node, x, y)) {
                    ctx->touch_node = EGUI_NULL_IDX;
                    if (ctx->pressed_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pressed_node)) {
                        ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                        egui_invalidate_node(ctx, ctx->pressed_node);
                    }
                    ctx->pressed_node = EGUI_NULL_IDX;
                    return;
                }
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_SLIDER) {
                slider_update_from_x(ctx, ctx->touch_node, x, false);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_COLORPICKER) {
                egui__colorpicker_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_INPUT) {
                GuiInputSlot *slot = get_input_slot(ctx, ctx->touch_node);
                if (slot) {
                    const GuiNode *in = &ctx->nodes[ctx->touch_node];
                    CssComputed st;
                    egui_resolve_style(ctx, in, &st);
                    int16_t inset = (int16_t)(st.pad + st.border_w);
                    int16_t rel_x = (int16_t)(x - (in->x + inset) + slot->scroll_x);
                    uint16_t pos = input_hit_byte_slot(ctx, slot, rel_x, st.font_size);
                    if (slot->caret != pos) {
                        slot->caret = pos;
#if EGUI_DESKTOP
                        ctx->ime_comp[0] = '\0';
#endif
                        input_sync_scroll(ctx, in, slot);
                        egui_invalidate_node(ctx, ctx->touch_node);
                    }
                }
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_TEXTAREA) {
                egui__textarea_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_RICHTEXT) {
                if (egui__richtext_touch_drag(ctx, ctx->touch_node, x, y)) {
                    return;
                }
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_DOCVIEW) {
                if (egui__docview_touch_drag(ctx, ctx->touch_node, x, y)) {
                    return;
                }
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_KEYBOARD) {
                egui__keyboard_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ROLLER) {
                egui__roller_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            GuiIdx want = (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                           !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                           hit == ctx->touch_node)
                              ? ctx->touch_node
                              : EGUI_NULL_IDX;
            if (ctx->pressed_node != want) {
                if (ctx->pressed_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pressed_node)) {
                    ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                    egui_invalidate_node(ctx, ctx->pressed_node);
                }
                ctx->pressed_node = want;
                if (want != EGUI_NULL_IDX) {
                    ctx->nodes[want].state |= ST_PRESSED;
                    egui_invalidate_node(ctx, want);
                }
            }
        }
        return;
    }

    if (ctx->list_resize_node != EGUI_NULL_IDX) {
        GuiIdx old_lr = ctx->list_resize_node;
        ctx->list_resize_node = EGUI_NULL_IDX;
        ctx->list_resize_col = -1;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (egui__node_alive(ctx, old_lr)) egui_invalidate_node(ctx, old_lr);
        return;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sp = ctx->split_drag_node;
        ctx->split_drag_node = EGUI_NULL_IDX;
        ctx->split_drag_offset = 0;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (egui__node_alive(ctx, old_sp)) egui_invalidate_node(ctx, old_sp);
        return;
    }
    if (ctx->sb_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sb = ctx->sb_drag_node;
        ctx->sb_drag_node = EGUI_NULL_IDX;
        ctx->sb_drag_axis = 0u;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (egui__node_alive(ctx, old_sb)) egui_invalidate_node(ctx, old_sb);
        return;
    }
    if (ctx->pv_drag_node != EGUI_NULL_IDX) {
        GuiIdx pv = ctx->pv_drag_node;
        ctx->pv_drag_node = EGUI_NULL_IDX;
        if (egui__node_alive(ctx, pv) && egui__pageview_drag_end(ctx, pv)) {
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->touch_active = false;
            if (ctx->pressed_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pressed_node)) {
                ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                egui_invalidate_node(ctx, ctx->pressed_node);
            }
            ctx->pressed_node = EGUI_NULL_IDX;
            return;
        }
    }
    GuiIdx target = ctx->touch_node;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    ctx->spin_press_part = 0;
    if (ctx->pressed_node != EGUI_NULL_IDX) {
        GuiIdx p = ctx->pressed_node;
        ctx->pressed_node = EGUI_NULL_IDX;
        if (egui__node_alive(ctx, p)) {
            ctx->nodes[p].state &= (uint8_t)~ST_PRESSED;
            egui_invalidate_node(ctx, p);
        }
    }
    if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        ctx->nodes[target].tag == TAG_KEYBOARD) {
        egui__keyboard_touch_up(ctx, target, x, y, hit == target);
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        ctx->nodes[target].tag == TAG_ROLLER) {
        egui__roller_touch_up(ctx, target, x, y, hit == target);
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        ctx->nodes[target].tag == TAG_COLORPICKER) {
        egui__colorpicker_touch_up(ctx, target);
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) && hit == target) {
        if (ctx->nodes[target].tag == TAG_SELECT) {
            open_select_popup(ctx, target);
        } else if (ctx->nodes[target].tag == TAG_TABS) {
            GuiTabsSlot *ts = egui__tabs_find_slot(ctx, target);
            GuiRect vp, prev_r, next_r;
            int16_t max_s = 0;
            bool handled_scroll = false;
            if (ts && egui_tabs_scroll_info(ctx, target, &vp, &prev_r, &next_r, &max_s) &&
                max_s > 0) {
                int16_t step = (ts->flags & EGUI_TABS_VERTICAL) ? 40 : 80;
                if (prev_r.x1 <= prev_r.x2 && pt_in_rect(prev_r, x, y)) {
                    egui_tabs_set_scroll(ctx, target, (int16_t)(ts->scroll_offset - step));
                    handled_scroll = true;
                } else if (next_r.x1 <= next_r.x2 && pt_in_rect(next_r, x, y)) {
                    egui_tabs_set_scroll(ctx, target, (int16_t)(ts->scroll_offset + step));
                    handled_scroll = true;
                }
            }
            if (!handled_scroll) {
                bool on_close = false;
                int16_t ti = egui__tabs_hit_at(ctx, target, x, y, &on_close);
                if (ti >= 0) {
                    if (on_close && ts && (ts->flags & EGUI_TABS_CLOSABLE)) {
                        if (ts->on_close) ts->on_close(target, (uint16_t)ti, ctx->user_data);
                    } else {
                        egui__tabs_commit_active(ctx, target, (uint16_t)ti);
                    }
                }
            }
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_SPINBOX) {
            int8_t sp = spinbox_hit_part(ctx, target, x);
            if (sp != 0) {
                GuiRangeSlot *rs = ensure_range_slot(ctx, target);
                if (rs) {
                    slider_apply_value(ctx, target, rs,
                                       (int32_t)rs->value + (int32_t)sp * rs->step);
                }
            }
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_LIST) {
            GuiListSlot *ls = egui__list_find_slot(ctx, target);
            if (ls) {
                int8_t hcol = egui__list_hit_header_col(ctx, target, x, y);
                if (hcol >= 0) {
                    if (ls->on_header_click) {
                        ls->on_header_click(target, (uint8_t)hcol, ctx->user_data);
                    }
                } else {
                    int32_t r = egui__list_row_at_y(ctx, target, ls, y);
                    if (r >= 0) {
                        if (ls->multi_select) {
                            egui__list_toggle_multi(ls, (uint32_t)r);
                            ls->selected_row = r;
                            egui_invalidate_node(ctx, target);
                            if (ls->on_select) {
                                ls->on_select(target, (uint32_t)r, ctx->user_data);
                            }
                        } else {
                            egui__list_commit_select(ctx, target, ls, r);
                        }
                    }
                }
            }
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_MENUBAR) {
            int16_t bi = egui__menubar_hit_item(ctx, target, x, y);
            if (bi >= 0) egui__menu_open_bar_item(ctx, target, (uint16_t)bi);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_ACCORDION) {
            egui__accordion_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_TREE) {
            egui__tree_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_PAGEVIEW) {
            egui__pageview_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_CHART) {
            egui__chart_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_DATEPICKER) {
            egui__datepicker_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_SEGMENTED) {
            egui__segmented_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_CHIP) {
            if (egui__chip_click(ctx, target, x, y) && ctx->nodes[target].on_click) {
                ctx->nodes[target].on_click(target, ctx->user_data);
            }
        } else if (ctx->nodes[target].tag == TAG_BREADCRUMB) {
            egui__breadcrumb_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_PAGINATION) {
            egui__pagination_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_GRIDVIEW) {
            egui__gridview_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_RICHTEXT) {
            egui__richtext_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_DOCVIEW) {
            egui__docview_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else {
            activate_toggle_or_radio(ctx, target);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        }
    }
}


/**
 * Check whether @p idx can receive keyboard focus.  A node is
 * focusable if it is a live, visible, enabled, interactive widget
 * that is not inside a hidden ancestor and (when an overlay is
 * open) belongs to the active overlay.
 *
 * @param ctx  Context.
 * @param idx  Node to check.
 * @return     true if the node is a valid focus target.
 */
static bool is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (!is_interactive_tag(n->tag)) return false;
    if (n->tag == TAG_KEYBOARD) return false;
    if (n->tag == TAG_ARC && egui__arc_is_readonly(ctx, idx)) return false;
    if (idx != ctx->root && n->parent == EGUI_NULL_IDX) return false;
    if (n->w <= 0 || n->h <= 0) return false;
    if (n->state & ST_DISABLED) return false;
    if (egui__ancestor_hidden(ctx, idx)) return false;
    GuiIdx ov = egui__node_overlay_ancestor(ctx, idx);
    if (egui_popover_is_open(ctx)) return ov == ctx->popover.node;
    if (egui_modal_is_open(ctx)) return ov == ctx->modal.node;
    if (egui_drawer_is_open(ctx)) return ov == ctx->drawer.node;
    return ov == EGUI_NULL_IDX;
}

/**
 * Public wrapper around is_focusable for cross-TU access.
 */
bool egui__is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    return is_focusable(ctx, idx);
}

/**
 * Find the next focusable node in pool order (wrapping around).
 *
 * @param ctx   Context.
 * @param from  Current focus index, or EGUI_NULL_IDX for the first
 *              focusable node overall.
 * @return      Next focusable node, or EGUI_NULL_IDX if none.
 */
GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from)
{
    /* focusable == visible, enabled TAG_BTN; walk in pool order, wrap around */
    GuiIdx first = EGUI_NULL_IDX, next = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!is_focusable(ctx, i)) continue;
        if (first == EGUI_NULL_IDX) first = i;
        if (from == EGUI_NULL_IDX) return first;
        if (i > from && next == EGUI_NULL_IDX) next = i;
    }
    return (next != EGUI_NULL_IDX) ? next : first;
}

/**
 * Move focus to the next focusable node (wrapping).  No-op if
 * there is only one focusable node or focus is already on it.
 *
 * @param ctx  Context.
 * Side effects: calls set_focus; invalidates old and new nodes.
 */
void egui_input_focus_next(GuiCtx *ctx)
{
    GuiIdx nxt = egui_focus_next_from(ctx, ctx->focused_node);
    if (nxt == EGUI_NULL_IDX || nxt == ctx->focused_node) return;
    set_focus(ctx, nxt);
}

/**
 * Find the previous focusable node in pool order (wrapping around).
 *
 * @param ctx   Context.
 * @param from  Current focus index.
 * @return      Previous focusable node, or EGUI_NULL_IDX.
 */
GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from)
{
    GuiIdx last = EGUI_NULL_IDX, prev = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!is_focusable(ctx, i)) continue;
        last = i;
        if (from != EGUI_NULL_IDX && i < from) prev = i;
    }
    return (prev != EGUI_NULL_IDX) ? prev : last;
}

/**
 * Move focus to the previous focusable node (wrapping).
 *
 * @param ctx  Context.
 * Side effects: calls set_focus; invalidates old and new nodes.
 */
void egui_input_focus_prev(GuiCtx *ctx)
{
    GuiIdx prv = egui_focus_prev_from(ctx, ctx->focused_node);
    if (prv == EGUI_NULL_IDX || prv == ctx->focused_node) return;
    set_focus(ctx, prv);
}


/* ------------------------- keyboard input ------------------------- */
/**
 * Handle a key press/release event.  The handler dispatches to:
 *   - message box, open menu: menu-specific key handling
 *   - focused SLIDER / SPINBOX: value stepping
 *   - focused TABS: tab navigation
 *   - focused ACCORDION / TREE / ROLLER / PAGEVIEW / ARC / CHART /
 *     COMBOBOX / DATEPICKER / COLORPICKER / SEGMENTED / CHIP /
 *     BREADCRUMB / PAGINATION / GRIDVIEW: widget-specific keys
 *   - focused LIST: row navigation and activation
 *   - focused SELECT: open/close popup, navigate items
 *   - focused INPUT: editing keys (backspace, delete, arrows,
 *     home, end, select-all, enter)
 *   - focused TEXTAREA: delegates to textarea handler
 *   - any other focusable node: Enter/Space activate it
 *
 * @param ctx     Context.
 * @param key     Key constant (EGUI_KEY_*).
 * @param pressed true on key-down, false on key-up.
 * Side effects: updates focus, selection, scroll, and value state;
 *   fires widget callbacks.
 */
static void dispatch_key_event(GuiCtx *ctx, GuiKey key, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    if (egui__msgbox_key(ctx, key, pressed)) return;
    if (egui__cmdpalette_key(ctx, key, pressed)) return;
    if (pressed && ctx->on_shortcut && ctx->on_shortcut(key, ctx->key_mods, ctx->user_data)) {
        return;
    }
    if (egui__autocomplete_key(ctx, key, pressed)) return;
    if (key == EGUI_KEY_ESCAPE) {
        if (pressed) {
            if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
            else if (egui_has_open_popup(ctx)) close_all_popups(ctx);
            else if (egui_popover_is_open(ctx)) egui_popover_close(ctx);
            else if (egui_modal_is_open(ctx)) egui_modal_close(ctx);
            else if (egui_drawer_is_open(ctx)) egui_drawer_close(ctx);
            else if (ctx->focused_node != EGUI_NULL_IDX && is_focusable(ctx, ctx->focused_node) &&
                     ctx->nodes[ctx->focused_node].tag == TAG_RICHTEXT) {
                egui__richtext_key(ctx, ctx->focused_node, key);
            } else if (ctx->focused_node != EGUI_NULL_IDX && is_focusable(ctx, ctx->focused_node) &&
                       ctx->nodes[ctx->focused_node].tag == TAG_DOCVIEW) {
                egui__docview_key(ctx, ctx->focused_node, key);
            }
        }
        return;
    }
    if (egui_menu_is_open(ctx)) {
        if (!pressed) return;
        uint8_t top = (uint8_t)(egui_menu_depth(ctx) - 1u);
        const GuiMenuItem *items = egui__menu_level_items(ctx, top);
        uint16_t cnt = egui__menu_level_count(ctx, top);
        int16_t *hp = egui__menu_level_hover_ptr(ctx, top);
        if (key == EGUI_KEY_DOWN) {
            egui__menu_step_hover_level(ctx, top, 1);
        } else if (key == EGUI_KEY_UP) {
            egui__menu_step_hover_level(ctx, top, -1);
        } else if (key == EGUI_KEY_HOME) {
            if (hp) *hp = -1;
            egui__menu_step_hover_level(ctx, top, 1);
        } else if (key == EGUI_KEY_END) {
            if (hp) *hp = (int16_t)cnt;
            egui__menu_step_hover_level(ctx, top, -1);
        } else if (key == EGUI_KEY_RIGHT) {
            int16_t hi = hp ? *hp : -1;
            if (items && hi >= 0 && (uint16_t)hi < cnt && items[hi].submenu &&
                items[hi].submenu_count > 0u && (uint8_t)(top + 1u) < EGUI_MENU_MAX_DEPTH) {
                egui__menu_open_sub(ctx, top, (uint16_t)hi);
                egui__menu_step_hover_level(ctx, (uint8_t)(top + 1u), 1);
            } else if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, ctx->menu.owner_menubar);
                if (mb && mb->count > 1u && ctx->menu.owner_bar_idx >= 0) {
                    uint16_t nxt = (uint16_t)((ctx->menu.owner_bar_idx + 1) % (int16_t)mb->count);
                    egui__menu_open_bar_item(ctx, ctx->menu.owner_menubar, nxt);
                }
            }
        } else if (key == EGUI_KEY_LEFT) {
            if (top > 0u) {
                egui__menu_close_from(ctx, top);
            } else if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, ctx->menu.owner_menubar);
                if (mb && mb->count > 1u && ctx->menu.owner_bar_idx >= 0) {
                    uint16_t prv = (uint16_t)((ctx->menu.owner_bar_idx + (int16_t)mb->count - 1) %
                                              (int16_t)mb->count);
                    egui__menu_open_bar_item(ctx, ctx->menu.owner_menubar, prv);
                }
            }
        } else if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
            int16_t hi = hp ? *hp : -1;
            if (items && hi >= 0 && (uint16_t)hi < cnt && egui__menu_item_interactive(&items[hi])) {
                if (items[hi].submenu && items[hi].submenu_count > 0u &&
                    (uint8_t)(top + 1u) < EGUI_MENU_MAX_DEPTH) {
                    egui__menu_open_sub(ctx, top, (uint16_t)hi);
                    egui__menu_step_hover_level(ctx, (uint8_t)(top + 1u), 1);
                } else {
                    egui__menu_dispatch_pick(ctx, top, (uint16_t)hi);
                }
            }
        } else if (key == EGUI_KEY_TAB || key == EGUI_KEY_ESCAPE) {
            egui_menu_close(ctx);
        }
        return;
    }
    if (key == EGUI_KEY_TAB) {
        if (pressed) {
            if (egui_has_open_popup(ctx)) close_all_popups(ctx);
            egui_input_focus_next(ctx);
        }
        return;
    }
    if (key == EGUI_KEY_SHIFT_TAB) {
        if (pressed) {
            if (egui_has_open_popup(ctx)) close_all_popups(ctx);
            egui_input_focus_prev(ctx);
        }
        return;
    }
    GuiIdx f = ctx->focused_node;
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) &&
        (ctx->nodes[f].tag == TAG_SLIDER || ctx->nodes[f].tag == TAG_SPINBOX)) {
        if (!pressed) return;
        GuiRangeSlot *rs = ensure_range_slot(ctx, f);
        if (!rs) return;
        if (rs->dual && ctx->nodes[f].tag == TAG_SLIDER &&
            (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE)) {
            rs->active_thumb ^= 1u;
            egui_invalidate_node(ctx, f);
            return;
        }
        int32_t base = (rs->dual && ctx->nodes[f].tag == TAG_SLIDER && rs->active_thumb == 1u)
                           ? rs->high_value
                           : rs->value;
        int32_t d = 0;
        if (key == EGUI_KEY_LEFT || key == EGUI_KEY_DOWN) d = -(int32_t)rs->step;
        else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_UP) d = (int32_t)rs->step;
        else if (key == EGUI_KEY_PAGE_DOWN) d = -(int32_t)rs->step * 5;
        else if (key == EGUI_KEY_PAGE_UP) d = (int32_t)rs->step * 5;
        else if (key == EGUI_KEY_HOME) {
            slider_apply_value(ctx, f, rs, rs->min_val);
            return;
        } else if (key == EGUI_KEY_END) {
            slider_apply_value(ctx, f, rs, rs->max_val);
            return;
        }
        if (d != 0) slider_apply_value(ctx, f, rs, base + d);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_TABS) {
        if (!pressed) return;
        GuiTabsSlot *ts = egui__tabs_find_slot(ctx, f);
        if (!ts || ts->count == 0) return;
        if (key == EGUI_KEY_LEFT || key == EGUI_KEY_UP) {
            uint16_t prev = (ts->active > 0) ? (uint16_t)(ts->active - 1) : 0;
            egui__tabs_commit_active(ctx, f, prev);
        } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_DOWN) {
            uint16_t next = (uint16_t)(ts->active + 1);
            if (next >= ts->count) next = (uint16_t)(ts->count - 1);
            egui__tabs_commit_active(ctx, f, next);
        } else if (key == EGUI_KEY_HOME) {
            egui__tabs_commit_active(ctx, f, 0);
        } else if (key == EGUI_KEY_END) {
            egui__tabs_commit_active(ctx, f, (uint16_t)(ts->count - 1));
        }
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_ACCORDION) {
        if (!pressed) return;
        egui__accordion_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_TREE) {
        if (!pressed) return;
        egui__tree_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_ROLLER) {
        if (!pressed) return;
        egui__roller_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_PAGEVIEW) {
        if (!pressed) return;
        egui__pageview_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_ARC) {
        if (!pressed) return;
        egui__arc_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_CHART) {
        if (!pressed) return;
        egui__chart_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_COMBOBOX) {
        if (!pressed) return;
        egui__combobox_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_DATEPICKER) {
        if (!pressed) return;
        egui__datepicker_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_COLORPICKER) {
        if (!pressed) return;
        egui__colorpicker_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_SEGMENTED) {
        if (!pressed) return;
        egui__segmented_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_CHIP) {
        if (!pressed) return;
        egui__chip_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_BREADCRUMB) {
        if (!pressed) return;
        egui__breadcrumb_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_PAGINATION) {
        if (!pressed) return;
        egui__pagination_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_GRIDVIEW) {
        if (!pressed) return;
        egui__gridview_key(ctx, f, key);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_LIST) {
        if (!pressed) return;
        GuiListSlot *ls = egui__list_find_slot(ctx, f);
        if (!ls || ls->row_count == 0u) return;
        if (key == EGUI_KEY_SPACE && ls->multi_select) {
            if (ls->selected_row >= 0 && (uint32_t)ls->selected_row < ls->row_count) {
                egui__list_toggle_multi(ls, (uint32_t)ls->selected_row);
                egui_invalidate_node(ctx, f);
            }
            return;
        }
        if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
            if (ls->selected_row >= 0 && (uint32_t)ls->selected_row < ls->row_count && ls->on_activate) {
                ls->on_activate(f, (uint32_t)ls->selected_row, ctx->user_data);
            }
            return;
        }
        GuiRect body;
        int32_t max_s = 0;
        int32_t page = 5;
        if (egui_list_viewport(ctx, f, &body, &max_s) && ls->row_height > 0) {
            page = (int32_t)(body.y2 - body.y1 + 1) / ls->row_height;
            if (page < 1) page = 1;
        }
        int32_t cur = ls->selected_row;
        int32_t last = (ls->row_count - 1u > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)(ls->row_count - 1u);
        int32_t next = cur;
        if (key == EGUI_KEY_UP) next = (cur < 0) ? 0 : (cur > 0 ? cur - 1 : 0);
        else if (key == EGUI_KEY_DOWN) next = (cur < 0) ? 0 : (cur < last ? cur + 1 : last);
        else if (key == EGUI_KEY_PAGE_UP) next = (cur < 0) ? 0 : (cur > page ? cur - page : 0);
        else if (key == EGUI_KEY_PAGE_DOWN) next = (cur < 0) ? 0 : (cur + page <= last ? cur + page : last);
        else if (key == EGUI_KEY_HOME) next = 0;
        else if (key == EGUI_KEY_END) next = last;
        else return;
        egui__list_commit_select(ctx, f, ls, next);
        if (next >= 0) egui_list_scroll_to_row(ctx, f, (uint32_t)next);
        return;
    }
    if (f != EGUI_NULL_IDX && is_focusable(ctx, f) && ctx->nodes[f].tag == TAG_SELECT) {
        if (!pressed) return;
        GuiSelectSlot *ss = find_select_slot(ctx, f);
        if (!ss || ss->count == 0) return;
        if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
            if (ctx->open_select == f) {
                uint16_t pick = (ctx->select_hover_item >= 0 &&
                                 (uint16_t)ctx->select_hover_item < ss->count)
                                    ? (uint16_t)ctx->select_hover_item
                                    : ss->selected;
                commit_select_index(ctx, f, pick);
            } else {
                open_select_popup(ctx, f);
            }
            return;
        }
        if (key == EGUI_KEY_UP || key == EGUI_KEY_DOWN) {
            int32_t step = (key == EGUI_KEY_DOWN) ? 1 : -1;
            if (ctx->open_select == f) {
                int32_t cur = ctx->select_hover_item >= 0 ? ctx->select_hover_item : (int32_t)ss->selected;
                cur += step;
                if (cur < 0) cur = 0;
                if (cur >= (int32_t)ss->count) cur = (int32_t)ss->count - 1;
                if (cur != ctx->select_hover_item) {
                    ctx->select_hover_item = (int16_t)cur;
                    GuiRect pr;
                    if (egui_select_popup_rect(ctx, f, &pr, (int16_t *)0)) egui_invalidate(ctx, pr);
                }
            } else {
                int32_t next = (int32_t)ss->selected + step;
                if (next < 0) next = 0;
                if (next >= (int32_t)ss->count) next = (int32_t)ss->count - 1;
                commit_select_index(ctx, f, (uint16_t)next);
            }
            return;
        }
        return;
    }
#if EGUI_DESKTOP
    if (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN) {
        if (!pressed) return;
        GuiIdx sc = EGUI_NULL_IDX;
        for (GuiIdx cur = ctx->focused_node; cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur);
             cur = ctx->nodes[cur].parent) {
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[cur], &cst);
            if (cst.overflow == OVERFLOW_SCROLL || cst.overflow == OVERFLOW_AUTO) {
                sc = cur;
                break;
            }
        }
        if (sc == EGUI_NULL_IDX) sc = find_first_scrollable(ctx, ctx->root);
        if (sc != EGUI_NULL_IDX) {
            int16_t step = (int16_t)(ctx->nodes[sc].h * 3 / 4);
            if (step < 40) step = 40;
            scroll_node_by(ctx, sc, 0, (key == EGUI_KEY_PAGE_DOWN) ? step : (int16_t)(-step));
        }
        return;
    }
#endif
    if (f == EGUI_NULL_IDX || !is_focusable(ctx, f)) return;
    if (ctx->nodes[f].tag == TAG_INPUT) {
        if (!pressed) return;
        GuiInputSlot *slot = get_input_slot(ctx, f);
        if (!slot) return;
        bool ro = (slot->flags & EGUI_INPUT_READONLY) != 0u;
        bool shift = (ctx->key_mods & EGUI_MOD_SHIFT) != 0u;
        bool changed = false;
        switch (key) {
        case EGUI_KEY_BACKSPACE:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            if (ro) return;
            if (slot->caret != slot->sel_anchor) {
                slot_delete_range(slot, slot->caret, slot->sel_anchor);
                changed = true;
            } else if (slot->caret > 0) {
                uint16_t prev = utf8_prev(slot->buf, slot->caret);
                slot_delete_range(slot, prev, slot->caret);
                changed = true;
            }
            break;
        case EGUI_KEY_DELETE:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            if (ro) return;
            if (slot->caret != slot->sel_anchor) {
                slot_delete_range(slot, slot->caret, slot->sel_anchor);
                changed = true;
            } else if (slot->caret < slot->len) {
                uint16_t nxt = utf8_next(slot->buf, slot->len, slot->caret);
                slot_delete_range(slot, slot->caret, nxt);
                changed = true;
            }
            break;
        case EGUI_KEY_LEFT:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            if (shift) {
                if (slot->caret > 0) slot->caret = utf8_prev(slot->buf, slot->caret);
            } else {
                if (slot->caret != slot->sel_anchor) {
                    slot->caret = (slot->caret < slot->sel_anchor) ? slot->caret : slot->sel_anchor;
                } else if (slot->caret > 0) {
                    slot->caret = utf8_prev(slot->buf, slot->caret);
                }
                slot->sel_anchor = slot->caret;
            }
            break;
        case EGUI_KEY_RIGHT:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            if (shift) {
                if (slot->caret < slot->len) slot->caret = utf8_next(slot->buf, slot->len, slot->caret);
            } else {
                if (slot->caret != slot->sel_anchor) {
                    slot->caret = (slot->caret > slot->sel_anchor) ? slot->caret : slot->sel_anchor;
                } else if (slot->caret < slot->len) {
                    slot->caret = utf8_next(slot->buf, slot->len, slot->caret);
                }
                slot->sel_anchor = slot->caret;
            }
            break;
        case EGUI_KEY_HOME:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            slot->caret = 0;
            if (!shift) slot->sel_anchor = 0;
            break;
        case EGUI_KEY_END:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            slot->caret = slot->len;
            if (!shift) slot->sel_anchor = slot->len;
            break;
        case EGUI_KEY_SELECT_ALL:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            slot->sel_anchor = 0;
            slot->caret = slot->len;
            break;
        case EGUI_KEY_ENTER:
#if EGUI_DESKTOP
            ctx->ime_comp[0] = '\0';
#endif
            if (slot->on_submit) slot->on_submit(f, slot->buf, ctx->user_data);
            return;
        default:
            return;
        }
        input_sync_scroll(ctx, &ctx->nodes[f], slot);
        egui_invalidate_node(ctx, f);
        if (changed && slot->on_change) slot->on_change(f, slot->buf, ctx->user_data);
        return;
    }
    if (ctx->nodes[f].tag == TAG_TEXTAREA) {
        if (!pressed) return;
        egui__textarea_key(ctx, f, key);
        return;
    }
    if (ctx->nodes[f].tag == TAG_RICHTEXT) {
        if (pressed && egui__richtext_key(ctx, f, key)) return;
    }
    if (ctx->nodes[f].tag == TAG_DOCVIEW) {
        if (pressed && egui__docview_key(ctx, f, key)) return;
    }
    if (key != EGUI_KEY_ENTER && key != EGUI_KEY_SPACE) return;
    if (pressed) {
        if (!(ctx->nodes[f].state & ST_PRESSED)) {
            ctx->nodes[f].state |= ST_PRESSED;
            egui_invalidate_node(ctx, f);
        }
    } else if (ctx->nodes[f].state & ST_PRESSED) {
        ctx->nodes[f].state &= (uint8_t)~ST_PRESSED;
        egui_invalidate_node(ctx, f);
        activate_toggle_or_radio(ctx, f);
        if (ctx->nodes[f].on_click) ctx->nodes[f].on_click(f, ctx->user_data);
    }
}

void egui_input_key_mod(GuiCtx *ctx, GuiKey key, uint8_t mods, bool pressed)
{
    if (!ctx || ctx->root == EGUI_NULL_IDX) return;
    uint8_t prev_mods = ctx->key_mods;
    ctx->key_mods = mods;
    dispatch_key_event(ctx, key, pressed);
    ctx->key_mods = prev_mods;
}

void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed)
{
    egui_input_key_mod(ctx, key, EGUI_MOD_NONE, pressed);
}

uint8_t egui_input_get_mods(const GuiCtx *ctx)
{
    return ctx ? ctx->key_mods : EGUI_MOD_NONE;
}

void egui_set_on_shortcut(GuiCtx *ctx, GuiShortcutFn cb)
{
    if (ctx) ctx->on_shortcut = cb;
}

#if EGUI_DESKTOP

/* ------------------------- wheel input ------------------------- */
/**
 * [Desktop] Handle a mouse wheel event at (x,y).  The wheel delta
 * is dispatched to the most specific scrollable widget under the
 * pointer: slider/spinbox step, tab scroll, list/tree/textarea/
 * gridview scroll, roller/arc step, or generic overflow scroll.
 *
 * @param ctx  Context.
 * @param x    Screen x (hover position).
 * @param y    Screen y (hover position).
 * @param dx   Horizontal wheel delta (in px, sign convention:
 *             positive = scroll right/down).
 * @param dy   Vertical wheel delta.
 */
void egui_input_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dx, int16_t dy)
{
    if (ctx->root == EGUI_NULL_IDX || (dx == 0 && dy == 0)) return;
    if (egui__cmdpalette_wheel(ctx, x, y, dy)) return;
    if (egui__autocomplete_wheel(ctx, x, y, dy)) return;
    if (egui__combobox_popup_wheel(ctx, x, y, dy)) return;
    GuiIdx cur = egui_hit_test(ctx, x, y);
    GuiIdx act = pressable_from(ctx, cur);
    if (act != EGUI_NULL_IDX &&
        (ctx->nodes[act].tag == TAG_SLIDER || ctx->nodes[act].tag == TAG_SPINBOX) &&
        dy != 0) {
        GuiRangeSlot *rs = ensure_range_slot(ctx, act);
        if (rs) {
            int32_t base = (rs->dual && ctx->nodes[act].tag == TAG_SLIDER && rs->active_thumb == 1u)
                               ? rs->high_value
                               : rs->value;
            int32_t d = (dy < 0) ? (int32_t)rs->step : -(int32_t)rs->step;
            slider_apply_value(ctx, act, rs, base + d);
            return;
        }
    }
    while (cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur)) {
        if (ctx->nodes[cur].tag == TAG_TABS) {
            GuiTabsSlot *ts = egui__tabs_find_slot(ctx, cur);
            if (ts && (ts->flags & EGUI_TABS_SCROLLABLE) != 0u) {
                int16_t d = (dy != 0) ? dy : dx;
                int16_t prev = ts->scroll_offset;
                egui_tabs_set_scroll(ctx, cur, (int16_t)(prev + d));
                if (ts->scroll_offset != prev) return;
            }
        }
        if (ctx->nodes[cur].tag == TAG_LIST && dy != 0) {
            GuiListSlot *ls = egui__list_find_slot(ctx, cur);
            if (ls) {
                int32_t prev = ls->scroll_y;
                egui_list_set_scroll(ctx, cur, prev + dy);
                if (ls->scroll_y != prev) { egui__scrollbar_poke(ctx, cur); return; }
            }
        }
        if (ctx->nodes[cur].tag == TAG_TREE && dy != 0) {
            int32_t prev = egui_tree_get_scroll(ctx, cur);
            egui_tree_set_scroll(ctx, cur, prev + dy);
            if (egui_tree_get_scroll(ctx, cur) != prev) { egui__scrollbar_poke(ctx, cur); return; }
        }
        if (ctx->nodes[cur].tag == TAG_TEXTAREA && dy != 0) {
            int32_t prev = egui_textarea_get_scroll(ctx, cur);
            egui_textarea_set_scroll(ctx, cur, prev + dy);
            if (egui_textarea_get_scroll(ctx, cur) != prev) { egui__scrollbar_poke(ctx, cur); return; }
        }
        if (ctx->nodes[cur].tag == TAG_GRIDVIEW && dy != 0) {
            int32_t prev = egui_gridview_get_scroll(ctx, cur);
            egui_gridview_set_scroll(ctx, cur, prev + dy);
            if (egui_gridview_get_scroll(ctx, cur) != prev) { egui__scrollbar_poke(ctx, cur); return; }
        }
        if (ctx->nodes[cur].tag == TAG_DOCVIEW && dy != 0) {
            int32_t prev = egui_docview_get_scroll(ctx, cur);
            GuiDocViewSlot *dvs = (GuiDocViewSlot *)0;
            for (uint16_t di = 0u; di < EGUI_MAX_DOCVIEWS; di++) {
                if (ctx->docviews[di].node == cur) { dvs = &ctx->docviews[di]; break; }
            }
            if (dvs && (dvs->flags & EGUI_DOCVIEW_SMOOTH_SCROLL) != 0u) {
                int32_t base = dvs->target_scroll_y;
                if (base < 0) base = prev;
                egui_docview_scroll_to(ctx, cur, base + dy);
                egui__scrollbar_poke(ctx, cur);
                return;
            }
            egui_docview_set_scroll(ctx, cur, prev + dy);
            if (egui_docview_get_scroll(ctx, cur) != prev) { egui__scrollbar_poke(ctx, cur); return; }
        }
        if (ctx->nodes[cur].tag == TAG_ROLLER && dy != 0) {
            if (egui__roller_wheel(ctx, cur, dy)) return;
        }
        if (ctx->nodes[cur].tag == TAG_ARC && dy != 0) {
            if (egui__arc_wheel(ctx, cur, dy)) return;
        }
        if (scroll_node_by(ctx, cur, dx, dy)) { egui__scrollbar_poke(ctx, cur); return; }
        cur = ctx->nodes[cur].parent;
    }
}
#endif


/* ------------------------- input (text) field API ------------------------- */
/**
 * Bind a caller-owned character buffer to an INPUT node.  The
 * buffer must remain valid for the lifetime of the node.  A new
 * input slot is allocated from the ctx->inputs[] pool if one is
 * not already associated with the node.
 *
 * @param ctx        Context.
 * @param idx        INPUT node.
 * @param buf        Caller-owned buffer (must outlive the node).
 * @param cap        Buffer capacity in bytes (>= 1).
 * @param placeholder  Placeholder text, or NULL.
 * @return           true on success, false on error.
 * Side effects: allocates a slot; sets n->text = buf; invalidates
 *   the node.
 */
bool egui_input_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap, const char *placeholder)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_INPUT || !buf || cap == 0) {
        return false;
    }
    GuiNode *n = &ctx->nodes[idx];
    uint16_t slot_idx = EGUI_MAX_INPUTS;
#if EGUI_DESKTOP
    slot_idx = n->input_slot;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            slot_idx = i;
            break;
        }
    }
#endif
    bool fresh = (slot_idx >= EGUI_MAX_INPUTS);
    if (fresh) {
        for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
            if (ctx->inputs[i].node == EGUI_NULL_IDX) {
                slot_idx = i;
                break;
            }
        }
    }
    if (slot_idx >= EGUI_MAX_INPUTS) return false;

    uint16_t len = cstr_len_cap(buf, (uint16_t)(cap - 1));
    buf[len] = '\0';
    GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (fresh) {
        slot->flags = 0u;
        slot->filter = (GuiInputFilterFn)0;
        slot->on_change = (void (*)(GuiIdx, const char *, void *))0;
        slot->on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    slot->node = idx;
    slot->buf = buf;
    slot->cap = cap;
    slot->len = len;
    slot->caret = len;
    slot->sel_anchor = len;
    slot->scroll_x = 0;
    slot->placeholder = placeholder;
#if EGUI_DESKTOP
    n->input_slot = (GuiIdx)slot_idx;
#endif
    n->text = buf;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Set the on_change and on_submit callbacks for an INPUT node.
 *
 * @param ctx       Context.
 * @param idx       INPUT node.
 * @param on_change Called after every content change.
 * @param on_submit Called on Enter.
 */
void egui_input_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, const char *text, void *user),
                              void (*on_submit)(GuiIdx node, const char *text, void *user))
{
    GuiInputSlot *slot = get_input_slot(ctx, idx);
    if (!slot) return;
    slot->on_change = on_change;
    slot->on_submit = on_submit;
}

/**
 * Set the flags (EGUI_INPUT_READONLY, EGUI_INPUT_PASSWORD, etc.)
 * on an input slot.  Invalidates the node when flags change.
 *
 * @param ctx    Context.
 * @param idx    INPUT node.
 * @param flags  New flag value.
 */
void egui_input_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiInputSlot *slot = get_input_slot(ctx, idx);
    if (!slot) return;
    if (slot->flags != flags) {
        slot->flags = flags;
        input_sync_scroll(ctx, &ctx->nodes[idx], slot);
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current flags of an input slot, or 0 if not found.
 */
uint8_t egui_input_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiInputSlot *slot = get_input_slot_c(ctx, idx);
    return slot ? slot->flags : 0u;
}

/**
 * Set a per-code-point filter on an input slot.  When set, only
 * code points for which the filter returns true are inserted.
 *
 * @param ctx     Context.
 * @param idx     INPUT node.
 * @param filter  Filter function, or NULL to clear.
 */
void egui_input_set_filter(GuiCtx *ctx, GuiIdx idx, GuiInputFilterFn filter)
{
    GuiInputSlot *slot = get_input_slot(ctx, idx);
    if (slot) slot->filter = filter;
}

/**
 * Insert a UTF-8 string into the focused input field at the
 * caret position.  Replaces any active selection.  Respects the
 * filter (if set) and the buffer capacity.  Fires on_change.
 *
 * @param ctx   Context.
 * @param utf8  UTF-8 string to insert (must be NUL-terminated).
 * Side effects: modifies the focused slot's buffer; fires on_change.
 */
void egui_input_text(GuiCtx *ctx, const char *utf8)
{
    if (!ctx || !utf8 || !utf8[0]) return;
    if (egui__cmdpalette_text(ctx, utf8)) return;
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !is_focusable(ctx, f)) return;
    if (ctx->nodes[f].tag == TAG_TEXTAREA) {
        egui__textarea_text(ctx, f, utf8);
        return;
    }
    if (ctx->nodes[f].tag == TAG_COMBOBOX) {
        egui__combobox_text(ctx, f, utf8);
        return;
    }
    if (ctx->nodes[f].tag != TAG_INPUT) return;
    GuiInputSlot *slot = get_input_slot(ctx, f);
    if (!slot || (slot->flags & EGUI_INPUT_READONLY) != 0u) return;

    uint16_t raw_len = cstr_len_cap(utf8, 0xFFFEu);
    if (slot->filter) {
        bool any_ok = false;
        uint16_t p = 0u;
        while (p < raw_len) {
            uint32_t cp = 0u;
            uint16_t nxt = utf8_decode_cp(utf8, raw_len, p, &cp);
            if (slot->filter(cp, ctx->user_data)) {
                any_ok = true;
                break;
            }
            p = nxt;
        }
        if (!any_ok) return;
    }

#if EGUI_DESKTOP
    ctx->ime_comp[0] = '\0';
#endif
    bool sel_deleted = (slot->caret != slot->sel_anchor);
    if (sel_deleted) slot_delete_range(slot, slot->caret, slot->sel_anchor);

    uint16_t avail = (uint16_t)((slot->cap - 1 > slot->len) ? (slot->cap - 1 - slot->len) : 0);
    uint16_t src_len = 0u;
    if (!slot->filter) {
        src_len = cstr_len_cap(utf8, avail);
        if (utf8[src_len] != '\0') {
            while (src_len > 0 && utf8_is_cont((uint8_t)utf8[src_len])) src_len--;
        }
        if (src_len > 0u) {
            uint16_t tail = (uint16_t)(slot->len - slot->caret);
            bytes_move(slot->buf + slot->caret + src_len, slot->buf + slot->caret, (uint16_t)(tail + 1));
            bytes_copy(slot->buf + slot->caret, utf8, src_len);
        }
    } else {
        uint16_t p = 0u;
        while (p < raw_len) {
            uint32_t cp = 0u;
            uint16_t nxt = utf8_decode_cp(utf8, raw_len, p, &cp);
            uint16_t clen = (uint16_t)(nxt - p);
            if (slot->filter(cp, ctx->user_data)) {
                if (src_len + clen > avail) break;
                src_len = (uint16_t)(src_len + clen);
            }
            p = nxt;
        }
        if (src_len > 0u) {
            uint16_t tail = (uint16_t)(slot->len - slot->caret);
            bytes_move(slot->buf + slot->caret + src_len, slot->buf + slot->caret, (uint16_t)(tail + 1));
            uint16_t wp = slot->caret;
            uint16_t rem = src_len;
            p = 0u;
            while (p < raw_len && rem > 0u) {
                uint32_t cp = 0u;
                uint16_t nxt = utf8_decode_cp(utf8, raw_len, p, &cp);
                uint16_t clen = (uint16_t)(nxt - p);
                if (slot->filter(cp, ctx->user_data)) {
                    if (clen > rem) break;
                    bytes_copy(slot->buf + wp, utf8 + p, clen);
                    wp = (uint16_t)(wp + clen);
                    rem = (uint16_t)(rem - clen);
                }
                p = nxt;
            }
        }
    }
    if (src_len == 0u && !sel_deleted) return;
    slot->len = (uint16_t)(slot->len + src_len);
    slot->caret = (uint16_t)(slot->caret + src_len);
    slot->sel_anchor = slot->caret;

    input_sync_scroll(ctx, &ctx->nodes[f], slot);
    egui_invalidate_node(ctx, f);
    if (slot->on_change) slot->on_change(f, slot->buf, ctx->user_data);
}

/**
 * Get the current text selection range in the input slot.
 *
 * @param ctx   Context.
 * @param idx   INPUT node.
 * @param start Output: start byte index (inclusive).
 * @param end   Output: end byte index (exclusive).
 * @return      true if there is a non-empty selection.
 */
bool egui_input_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end)
{
    const GuiInputSlot *slot = get_input_slot_c(ctx, idx);
    if (!slot || slot->caret == slot->sel_anchor) return false;
    uint16_t a = slot->sel_anchor < slot->caret ? slot->sel_anchor : slot->caret;
    uint16_t b = slot->sel_anchor > slot->caret ? slot->sel_anchor : slot->caret;
    if (start) *start = a;
    if (end) *end = b;
    return true;
}

#if EGUI_DESKTOP
/**
 * [Desktop] Set the IME composition string for the focused input.
 * The string is displayed above the caret while the user is
 * composing.  NULL or empty string clears the composition.
 *
 * @param ctx   Context.
 * @param utf8  Composition string, or NULL to clear.
 */
void egui_input_set_composition(GuiCtx *ctx, const char *utf8)
{
    uint16_t max_len = (uint16_t)(sizeof(ctx->ime_comp) - 1);
    uint16_t n = cstr_len_cap(utf8, max_len);
    if (utf8 && utf8[n] != '\0') {
        while (n > 0 && utf8_is_cont((uint8_t)utf8[n])) n--;
    }
    if (n > 0) bytes_copy(ctx->ime_comp, utf8, n);
    ctx->ime_comp[n] = '\0';
    if (ctx->focused_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->focused_node) &&
        (ctx->nodes[ctx->focused_node].tag == TAG_INPUT ||
         ctx->nodes[ctx->focused_node].tag == TAG_TEXTAREA ||
         ctx->nodes[ctx->focused_node].tag == TAG_COMBOBOX)) {
        egui_invalidate_node(ctx, ctx->focused_node);
    }
}

/**
 * [Desktop] Get the screen rect for the IME composition window
 * (positioned just above the caret in the focused input).
 *
 * @param ctx  Context.
 * @param out  Output: IME window rect.
 * @return     true if a valid rect was computed.
 */
bool egui_input_get_ime_rect(const GuiCtx *ctx, GuiRect *out)
{
    if (!out) return false;
    if (egui_cmdpalette_is_open(ctx)) return egui__cmdpalette_ime_rect(ctx, out);
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !egui__node_alive(ctx, f)) return false;
    if (ctx->nodes[f].tag == TAG_TEXTAREA) return egui__textarea_ime_rect(ctx, f, out);
    if (ctx->nodes[f].tag == TAG_COMBOBOX) return egui__combobox_ime_rect(ctx, f, out);
    if (ctx->nodes[f].tag != TAG_INPUT) return false;
    const GuiInputSlot *slot = get_input_slot_c(ctx, f);
    if (!slot) return false;

    const GuiNode *n = &ctx->nodes[f];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t cx = input_caret_x_slot(ctx, slot, slot->caret, st.font_size);
    int16_t x1 = (int16_t)(n->x + inset + cx - slot->scroll_x);
    int16_t y1 = (int16_t)(n->y + (n->h - lh) / 2);
    out->x1 = x1;
    out->y1 = y1;
    out->x2 = (int16_t)(x1 + 2);
    out->y2 = (int16_t)(y1 + lh);
    return true;
}
#endif


/* ------------------------- range / slider / select / image setters ------------------------- */
/**
 * Configure a single-value range widget (SLIDER, SPINBOX, or
 * PROGRESS).  Resets dual-mode state.  Values are clamped to
 * [min_val, max_val]; step is clamped to >= 1.
 *
 * @param ctx     Context.
 * @param idx     Range widget node.
 * @param min_val Minimum value.
 * @param max_val Maximum value (clamped to >= min_val).
 * @param value   Initial value (clamped to [min_val, max_val]).
 * @param step    Step size (clamped to >= 1).
 * @return         true on success.
 */
bool egui_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                    int16_t value, int16_t step)
{
    GuiRangeSlot *s = ensure_range_slot(ctx, idx);
    if (!s) return false;
    if (max_val < min_val) max_val = min_val;
    if (step < 1) step = 1;
    s->min_val = min_val;
    s->max_val = max_val;
    s->step = step;
    s->dual = 0u;
    s->active_thumb = 0u;
    s->value = clamp_range_val(s, value);
    s->high_value = s->max_val;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Set the value of a single-value range widget, clamped to range.
 *
 * @param ctx    Context.
 * @param idx    Range widget node.
 * @param value  New value.
 * Side effects: invalidates the node if the value changed.
 */
void egui_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value)
{
    GuiRangeSlot *s = ensure_range_slot(ctx, idx);
    if (!s) return;
    int16_t nv = clamp_range_val(s, value);
    if (nv != s->value) {
        s->value = nv;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current value of a range widget, or 0 if not found.
 */
int16_t egui_get_value(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRangeSlot *s = find_range_slot_c(ctx, idx);
    return s ? s->value : 0;
}

/**
 * Set the value-change callback on a range widget.
 *
 * @param ctx       Context.
 * @param idx       Range widget node.
 * @param on_change Callback, or NULL.
 */
void egui_set_on_value_change(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, int16_t value, void *user))
{
    GuiRangeSlot *s = ensure_range_slot(ctx, idx);
    if (s) s->on_change = on_change;
}

/**
 * Enable dual-thumb mode on a SLIDER.  The two thumbs represent
 * the low and high ends of a range; the constraint low <= high is
 * enforced.  @p low and @p high are clamped to the widget's
 * configured [min_val, max_val].
 *
 * @param ctx   Context.
 * @param idx   SLIDER node.
 * @param low   Initial low value.
 * @param high  Initial high value.
 * @return      true on success.
 */
bool egui_slider_set_dual(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return false;
    GuiRangeSlot *s = ensure_range_slot(ctx, idx);
    if (!s) return false;
    int16_t lo = clamp_range_val(s, low);
    int16_t hi = clamp_range_val(s, high);
    if (lo > hi) {
        int16_t t = lo;
        lo = hi;
        hi = t;
    }
    s->dual = 1u;
    s->value = lo;
    s->high_value = hi;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * @return true if the slider is in dual-thumb mode.
 */
bool egui_slider_is_dual(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRangeSlot *s = find_range_slot_c(ctx, idx);
    return s && s->dual != 0u;
}

/**
 * Update both thumb values of a dual-mode slider.  Values are
 * clamped and the constraint low <= high is enforced.
 *
 * @param ctx   Context.
 * @param idx   SLIDER node.
 * @param low   New low value.
 * @param high  New high value.
 * Side effects: invalidates the node if values changed.
 */
void egui_slider_set_values(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high)
{
    GuiRangeSlot *s = find_range_slot(ctx, idx);
    if (!s || !s->dual) return;
    int16_t lo = clamp_range_val(s, low);
    int16_t hi = clamp_range_val(s, high);
    if (lo > hi) {
        int16_t t = lo;
        lo = hi;
        hi = t;
    }
    if (s->value != lo || s->high_value != hi) {
        s->value = lo;
        s->high_value = hi;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Get the two thumb values of a slider.  For single-value sliders
 * both out_low and out_high are set to the same value.
 *
 * @param ctx      Context.
 * @param idx      SLIDER node.
 * @param out_low  Output: low value.
 * @param out_high Output: high value.
 * @return          true on success.
 */
bool egui_slider_get_values(const GuiCtx *ctx, GuiIdx idx, int16_t *out_low, int16_t *out_high)
{
    const GuiRangeSlot *s = find_range_slot_c(ctx, idx);
    if (!s) return false;
    if (out_low) *out_low = s->value;
    if (out_high) *out_high = s->dual ? s->high_value : s->value;
    return true;
}

/**
 * Set the dual-value change callback on a SLIDER.  Fired whenever
 * either thumb moves.
 *
 * @param ctx       Context.
 * @param idx       SLIDER node.
 * @param on_change Callback (node, low, high, user_data).
 */
void egui_slider_set_on_range_change(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_change)(GuiIdx node, int16_t low, int16_t high,
                                                       void *user))
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return;
    GuiRangeSlot *s = ensure_range_slot(ctx, idx);
    if (s) s->on_range_change = on_change;
}

/**
 * Configure the options array for a SELECT widget.  The options
 * array must outlive the node.  @p selected is the initial index
 * (clamped to [0, count-1]).
 *
 * @param ctx       Context.
 * @param idx       SELECT node.
 * @param options   Array of option strings (NUL-terminated).
 * @param count     Number of options.
 * @param selected  Initial selected index.
 * @return          true on success.
 */
bool egui_select_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                             uint16_t count, uint16_t selected)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SELECT) return false;
    GuiSelectSlot *s = find_select_slot(ctx, idx);
    if (!s) {
        for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
            if (ctx->selects[i].node == EGUI_NULL_IDX) {
                s = &ctx->selects[i];
                s->node = idx;
                s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (!s) return false;
    s->options = options;
    s->count = count;
    s->selected = (count > 0 && selected < count) ? selected : 0;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * @return the currently selected index, or 0 if not found.
 */
uint16_t egui_select_get_index(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiSelectSlot *s = find_select_slot_c(ctx, idx);
    return s ? s->selected : 0;
}

/**
 * Set the selected index of a SELECT widget (clamped to range).
 *
 * @param ctx    Context.
 * @param idx    SELECT node.
 * @param index  New index.
 * Side effects: invalidates the node if the index changed.
 */
void egui_select_set_index(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiSelectSlot *s = find_select_slot(ctx, idx);
    if (!s || s->count == 0) return;
    if (index >= s->count) index = (uint16_t)(s->count - 1);
    if (s->selected != index) {
        s->selected = index;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Set the change callback on a SELECT widget.
 *
 * @param ctx       Context.
 * @param idx       SELECT node.
 * @param on_change Callback (node, index, user_data).
 */
void egui_select_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SELECT) return;
    GuiSelectSlot *s = find_select_slot(ctx, idx);
    if (!s) {
        for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
            if (ctx->selects[i].node == EGUI_NULL_IDX) {
                s = &ctx->selects[i];
                s->node = idx;
                s->options = (const char *const *)0;
                s->count = 0;
                s->selected = 0;
                break;
            }
        }
    }
    if (s) s->on_change = on_change;
}

/**
 * Bind an image to an IMAGE node.  The image data must outlive
 * the node.
 *
 * @param ctx  Context.
 * @param idx  IMAGE node.
 * @param img  Pointer to the image description.
 * @return     true on success.
 */
bool egui_image_set(GuiCtx *ctx, GuiIdx idx, const GuiImage *img)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_IMAGE) return false;
    GuiImageSlot *slot = (GuiImageSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        if (ctx->images[i].node == idx) {
            slot = &ctx->images[i];
            break;
        }
        if (!slot && ctx->images[i].node == EGUI_NULL_IDX) slot = &ctx->images[i];
    }
    if (!slot) return false;
    slot->node = idx;
    slot->img = img;
    ctx->relayout = true;
    egui_invalidate_node(ctx, idx);
    return true;
}

const GuiImage *egui_image_get(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return (const GuiImage *)0;
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        if (ctx->images[i].node == idx) return ctx->images[i].img;
    }
    return (const GuiImage *)0;
}


/* ------------------------- scrollbar queries ------------------------- */
/**
 * Compute the screen-space rects of the vertical scrollbar for a
 * scrollable node.  Works for LIST, TREE, TEXTAREA, GRIDVIEW, and
 * (desktop) generic overflow-scroll nodes.  The thumb size is
 * proportional to the viewport / content ratio, clamped to a
 * minimum of 16 px (widget types) or 20 px (generic).
 *
 * @param ctx           Context.
 * @param idx           Node.
 * @param out_track     Output: track rect.
 * @param out_thumb     Output: thumb rect.
 * @param out_max_scroll Output: maximum scroll in px.
 * @return              true if a scrollbar is shown.
 */
bool egui_scrollbar_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track,
                          GuiRect *out_thumb, int32_t *out_max_scroll)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    int16_t tx1, ty1, tx2, ty2;
    int32_t max_s = 0;
    int32_t track_h = 0, thumb_h = 0, cur_scroll = 0;
    if (n->tag == TAG_LIST) {
        GuiRect body;
        if (!egui_list_viewport(ctx, idx, &body, &max_s) || max_s <= 0) return false;
        const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
        if (!ls) return false;
        tx2 = (int16_t)(body.x2 - 1);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(body.y1 + 2);
        ty2 = (int16_t)(body.y2 - 2);
        if (ty2 <= ty1 + 6) return false;
        int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
        int64_t total_h = (int64_t)ls->row_count * (ls->row_height > 0 ? ls->row_height : (EGUI_DESKTOP ? 28 : 20));
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = (int32_t)((int64_t)track_h * body_h / (total_h > 0 ? total_h : 1));
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
        cur_scroll = ls->scroll_y;
    } else if (n->tag == TAG_TREE) {
        GuiRect body;
        int64_t total_h = 0;
        if (!egui__tree_scrollbar_info(ctx, idx, &body, &max_s, &total_h, &cur_scroll) ||
            max_s <= 0) {
            return false;
        }
        tx2 = (int16_t)(body.x2 - 1);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(body.y1 + 2);
        ty2 = (int16_t)(body.y2 - 2);
        if (ty2 <= ty1 + 6) return false;
        int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = (int32_t)((int64_t)track_h * body_h / (total_h > 0 ? total_h : 1));
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
    } else if (n->tag == TAG_TEXTAREA) {
        GuiRect body;
        int64_t total_h = 0;
        if (!egui__textarea_scrollbar_info(ctx, idx, &body, &max_s, &total_h, &cur_scroll) ||
            max_s <= 0) {
            return false;
        }
        tx2 = (int16_t)(body.x2 - 1);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(body.y1 + 2);
        ty2 = (int16_t)(body.y2 - 2);
        if (ty2 <= ty1 + 6) return false;
        int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = (int32_t)((int64_t)track_h * body_h / (total_h > 0 ? total_h : 1));
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
    } else if (n->tag == TAG_GRIDVIEW) {
        GuiRect body;
        int64_t total_h = 0;
        if (!egui__gridview_scrollbar_info(ctx, idx, &body, &max_s, &total_h, &cur_scroll) ||
            max_s <= 0) {
            return false;
        }
        tx2 = (int16_t)(body.x2 - 1);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(body.y1 + 2);
        ty2 = (int16_t)(body.y2 - 2);
        if (ty2 <= ty1 + 6) return false;
        int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = (int32_t)((int64_t)track_h * body_h / (total_h > 0 ? total_h : 1));
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
    } else if (n->tag == TAG_DOCVIEW) {
        GuiRect body;
        int64_t total_h = 0;
        if (!egui__docview_scrollbar_info(ctx, idx, &body, &max_s, &total_h, &cur_scroll) ||
            max_s <= 0) {
            return false;
        }
        tx2 = (int16_t)(body.x2 - 1);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(body.y1 + 2);
        ty2 = (int16_t)(body.y2 - 2);
        if (ty2 <= ty1 + 6) return false;
        int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = (int32_t)((int64_t)track_h * body_h / (total_h > 0 ? total_h : 1));
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
    } else {
#if EGUI_DESKTOP
        CssComputed st;
        egui_resolve_style(ctx, n, &st);
        if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;
        int16_t inset = (int16_t)(st.pad + st.border_w);
        int16_t inner_w = (int16_t)(n->w - inset * 2);
        int16_t inner_h = (int16_t)(n->h - inset * 2);
        if (inner_w <= 8 || inner_h <= 12 || n->content_h <= inner_h) return false;
        tx2 = (int16_t)(n->x + n->w - 1 - st.border_w - 2);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(n->y + inset);
        ty2 = (int16_t)(n->y + n->h - 1 - inset);
        if (n->content_w > inner_w && inner_w > 12) ty2 = (int16_t)(ty2 - 8);
        if (ty2 <= ty1 + 6) return false;
        max_s = (int32_t)n->content_h - inner_h;
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = track_h * inner_h / n->content_h;
        if (thumb_h < 20) thumb_h = 20;
        if (thumb_h > track_h) thumb_h = track_h;
        cur_scroll = n->scroll_y;
#else
        return false;
#endif
    }

    if (cur_scroll < 0) cur_scroll = 0;
    if (cur_scroll > max_s) cur_scroll = max_s;
    int32_t thumb_y = ty1;
    if (max_s > 0 && track_h > thumb_h) {
        thumb_y = ty1 + (int32_t)((int64_t)(track_h - thumb_h) * cur_scroll / max_s);
    }
    if (out_track) *out_track = (GuiRect) { tx1, ty1, tx2, ty2 };
    if (out_thumb) *out_thumb = (GuiRect) { tx1, (int16_t)thumb_y, tx2, (int16_t)(thumb_y + thumb_h - 1) };
    if (out_max_scroll) *out_max_scroll = max_s;
    return true;
}

/**
 * [Desktop] Compute the screen-space rects of the horizontal
 * scrollbar for a generic overflow-scroll node.  Returns false for
 * widget types that manage their own horizontal scroll.
 *
 * @param ctx           Context.
 * @param idx           Node.
 * @param out_track     Output: track rect.
 * @param out_thumb     Output: thumb rect.
 * @param out_max_scroll Output: maximum horizontal scroll in px.
 * @return              true if a horizontal scrollbar is shown.
 */
bool egui_scrollbar_h_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track,
                            GuiRect *out_thumb, int32_t *out_max_scroll)
{
#if EGUI_DESKTOP
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || n->tag == TAG_LIST || n->tag == TAG_TREE ||
        n->tag == TAG_TEXTAREA || n->tag == TAG_GRIDVIEW || n->tag == TAG_DOCVIEW ||
        egui__ancestor_hidden(ctx, idx)) {
        return false;
    }

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;

    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if (inner_w <= 12 || inner_h <= 8 || n->content_w <= inner_w) return false;

    int16_t ty2 = (int16_t)(n->y + n->h - 1 - st.border_w - 2);
    int16_t ty1 = (int16_t)(ty2 - 4);
    int16_t tx1 = (int16_t)(n->x + inset);
    int16_t tx2 = (int16_t)(n->x + n->w - 1 - inset);
    if (n->content_h > inner_h && inner_h > 12) tx2 = (int16_t)(tx2 - 8);
    if (tx2 <= tx1 + 6) return false;

    int32_t max_s = (int32_t)n->content_w - inner_w;
    int32_t track_w = (int32_t)tx2 - tx1 + 1;
    int32_t thumb_w = track_w * inner_w / n->content_w;
    if (thumb_w < 20) thumb_w = 20;
    if (thumb_w > track_w) thumb_w = track_w;

    int32_t cur_scroll = n->scroll_x;
    if (cur_scroll < 0) cur_scroll = 0;
    if (cur_scroll > max_s) cur_scroll = max_s;

    int32_t thumb_x = tx1;
    if (max_s > 0 && track_w > thumb_w) {
        thumb_x = tx1 + (int32_t)((int64_t)(track_w - thumb_w) * cur_scroll / max_s);
    }
    if (out_track) *out_track = (GuiRect) { tx1, ty1, tx2, ty2 };
    if (out_thumb) *out_thumb = (GuiRect) { (int16_t)thumb_x, ty1, (int16_t)(thumb_x + thumb_w - 1), ty2 };
    if (out_max_scroll) *out_max_scroll = max_s;
    return true;
#else
    (void)ctx;
    (void)idx;
    (void)out_track;
    (void)out_thumb;
    (void)out_max_scroll;
    return false;
#endif
}