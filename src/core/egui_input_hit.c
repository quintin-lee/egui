/*
 * egui_input_hit.c - node hit-testing, hover/press state, and select popup helpers.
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
    GuiIdx mtop = egui_modal_top(ctx);
    if (mtop != EGUI_NULL_IDX) return hit_test_node(ctx, mtop, x, y, screen);
    if (egui_drawer_is_open(ctx)) return hit_test_node(ctx, ctx->drawer.node, x, y, screen);
    return hit_test_node(ctx, ctx->root, x, y, screen);
}


/* ------------------------- interaction helpers ------------------------- */
/**
 * @return true if @p tag is a widget tag that accepts pointer or
 *         keyboard interaction (buttons, inputs, lists, menus, etc.).
 */
bool egui__is_interactive_tag(uint8_t tag)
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
GuiIdx egui__pressable_from(const GuiCtx *ctx, GuiIdx idx)
{
    while (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        const GuiNode *n = &ctx->nodes[idx];
        if (egui__is_interactive_tag(n->tag) || n->on_click) {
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
void egui__set_hover(GuiCtx *ctx, GuiIdx idx)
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
#if EGUI_USE_TREE
        if (ctx->nodes[ctx->hovered_node].tag == TAG_TREE) {
            egui__tree_clear_hover(ctx, ctx->hovered_node);
        }
#endif
#if EGUI_USE_KEYBOARD
        if (ctx->nodes[ctx->hovered_node].tag == TAG_KEYBOARD) {
            egui__keyboard_clear_hover(ctx, ctx->hovered_node);
        }
#endif
#if EGUI_USE_CHART
        if (ctx->nodes[ctx->hovered_node].tag == TAG_CHART) {
            egui__chart_clear_hover(ctx, ctx->hovered_node);
        }
#endif
#if EGUI_USE_PICKERS
        if (ctx->nodes[ctx->hovered_node].tag == TAG_DATEPICKER) {
            egui__datepicker_clear_hover(ctx, ctx->hovered_node);
        }
#endif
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
#if EGUI_USE_GRIDVIEW
        if (ctx->nodes[ctx->hovered_node].tag == TAG_GRIDVIEW) {
            egui__gridview_clear_hover(ctx, ctx->hovered_node);
        }
#endif
#if EGUI_USE_RICHTEXT
        if (ctx->nodes[ctx->hovered_node].tag == TAG_RICHTEXT) {
            egui__richtext_clear_hover(ctx, ctx->hovered_node);
        }
#endif
#if EGUI_USE_DOCVIEW
        if (ctx->nodes[ctx->hovered_node].tag == TAG_DOCVIEW) {
            egui__docview_clear_hover(ctx, ctx->hovered_node);
        }
#endif
        ctx->nodes[ctx->hovered_node].state &= (uint8_t)~ST_HOVERED;
        egui_invalidate_node(ctx, ctx->hovered_node);
    }
    ctx->hovered_node = idx;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        ctx->nodes[idx].state |= ST_HOVERED;
        egui_invalidate_node(ctx, idx);
    }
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
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, idx);
    if (!s || s->count == 0) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t ih = (int16_t)(lh + 12);
    if (ih < 24) ih = 24;
    uint16_t vis = s->count;
    if (vis > (uint16_t)EGUI_SELECT_MAX_VISIBLE) vis = (uint16_t)EGUI_SELECT_MAX_VISIBLE;
    if (ctx->hal.screen_h > 12) {
        int32_t max_vis_scr = ((int32_t)ctx->hal.screen_h - 12) / ih;
        if (max_vis_scr < 1) max_vis_scr = 1;
        if ((int32_t)vis > max_vis_scr) vis = (uint16_t)max_vis_scr;
    }
    int32_t ph = (int32_t)vis * ih + 8;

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
/**
 * Public wrapper around close_select_popup for cross-TU access
 * (declared in egui_internal.h).
 */
void egui__close_select_popup(GuiCtx *ctx)
{
    if (ctx->open_select == EGUI_NULL_IDX) return;
    GuiIdx old = ctx->open_select;
    GuiRect pr;
    if (egui_select_popup_rect(ctx, old, &pr, (int16_t *)0)) egui_invalidate(ctx, pr);
    egui_invalidate_node(ctx, old);
    ctx->open_select = EGUI_NULL_IDX;
    ctx->select_hover_item = -1;
    ctx->select_scroll = 0u;
}

/**
 * Close all open popups: select dropdown and combobox.
 *
 * @param ctx  Context.
 * Side effects: calls egui__close_select_popup and egui_combobox_close.
 */
void egui__close_all_popups(GuiCtx *ctx)
{
    egui__close_select_popup(ctx);
    egui_combobox_close(ctx);
}

/**
 * Clear the hovered node and all widget-specific hover state.
 * Public wrapper for cross-TU access.
 */
void egui__clear_hover(GuiCtx *ctx)
{
    egui__set_hover(ctx, EGUI_NULL_IDX);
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
void egui__open_select_popup(GuiCtx *ctx, GuiIdx idx)
{
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, idx);
    if (!s || s->count == 0) return;
    egui_combobox_close(ctx);
    if (ctx->open_select != EGUI_NULL_IDX && ctx->open_select != idx) egui__close_select_popup(ctx);
    ctx->open_select = idx;
    ctx->select_hover_item = (int16_t)s->selected;
    ctx->select_scroll = 0u;
    egui__select_ensure_visible(ctx, idx, s->selected);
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
void egui__commit_select_index(GuiCtx *ctx, GuiIdx idx, uint16_t new_idx)
{
    GuiSelectSlot *s = egui__find_select_slot(ctx, idx);
    if (!s || s->count == 0) {
        egui__close_select_popup(ctx);
        return;
    }
    if (new_idx >= s->count) new_idx = (uint16_t)(s->count - 1);
    bool changed = (s->selected != new_idx);
    s->selected = new_idx;
    egui__close_select_popup(ctx);
    egui_invalidate_node(ctx, idx);
    if (changed && s->on_change) s->on_change(idx, new_idx, ctx->user_data);
}

/**
 * Inclusive point-in-rectangle test.
 * @return true if (x,y) is inside r (edges included).
 */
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
uint16_t egui__select_popup_vis_count(const GuiCtx *ctx, GuiIdx idx, GuiRect pr, int16_t ih)
{
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, idx);
    if (!s || s->count == 0u || ih <= 0) return 0u;
    int32_t inner = (int32_t)pr.y2 - pr.y1 + 1 - 8;
    int32_t vis = (inner > 0) ? (inner / ih) : 1;
    if (vis < 1) vis = 1;
    if (vis > (int32_t)s->count) vis = (int32_t)s->count;
    return (uint16_t)vis;
}

void egui__select_ensure_visible(GuiCtx *ctx, GuiIdx idx, uint16_t item)
{
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, idx);
    if (!s || s->count == 0u) {
        if (ctx) ctx->select_scroll = 0u;
        return;
    }
    GuiRect pr;
    int16_t ih = 0;
    if (!egui_select_popup_rect(ctx, idx, &pr, &ih)) return;
    uint16_t vis = egui__select_popup_vis_count(ctx, idx, pr, ih);
    if (vis == 0u || vis >= s->count) {
        ctx->select_scroll = 0u;
        return;
    }
    if (item >= s->count) item = (uint16_t)(s->count - 1u);
    uint16_t max_sc = (uint16_t)(s->count - vis);
    if (ctx->select_scroll > max_sc) ctx->select_scroll = max_sc;
    if (item < ctx->select_scroll) ctx->select_scroll = item;
    if (item >= (uint16_t)(ctx->select_scroll + vis)) {
        ctx->select_scroll = (uint16_t)(item - vis + 1u);
    }
}

bool egui__select_popup_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy)
{
    if (!ctx || ctx->open_select == EGUI_NULL_IDX || dy == 0) return false;
    GuiIdx idx = ctx->open_select;
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, idx);
    GuiRect pr;
    int16_t ih = 0;
    if (!s || !egui_select_popup_rect(ctx, idx, &pr, &ih) || !egui__pt_in_rect(pr, x, y)) {
        return false;
    }
    uint16_t vis = egui__select_popup_vis_count(ctx, idx, pr, ih);
    if (vis == 0u || s->count <= vis) return true;
    uint16_t max_sc = (uint16_t)(s->count - vis);
    int32_t next = (int32_t)ctx->select_scroll + ((dy > 0) ? 1 : -1);
    if (next < 0) next = 0;
    if (next > (int32_t)max_sc) next = (int32_t)max_sc;
    if ((uint16_t)next != ctx->select_scroll) {
        ctx->select_scroll = (uint16_t)next;
        egui_invalidate(ctx, pr);
    }
    return true;
}

int16_t egui__popup_item_at(const GuiCtx *ctx, GuiIdx sel_idx, GuiRect pr, int16_t ih, int16_t y)
{
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, sel_idx);
    if (!s || s->count == 0 || ih <= 0) return -1;
    int32_t rel = (int32_t)y - (pr.y1 + 4);
    if (rel < 0) return -1;
    uint16_t vis = egui__select_popup_vis_count(ctx, sel_idx, pr, ih);
    int32_t row = rel / ih;
    if (row < 0 || row >= (int32_t)vis) return -1;
    int32_t idx = (int32_t)ctx->select_scroll + row;
    if (idx < 0 || idx >= (int32_t)s->count) return -1;
    return (int16_t)idx;
}

/**
 * @param ctx  Context.
 * @param idx  Node that was clicked.
 */
void egui__activate_toggle_or_radio(GuiCtx *ctx, GuiIdx idx)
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
