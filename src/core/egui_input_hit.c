/*
 * egui_input_hit.c - node hit-testing, hover/press state, and select popup helpers.
 */
#include "core/egui_internal.h"
#include <stddef.h>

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
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX;
         c = ctx->nodes[c].next_sibling) {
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
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX;
         c = ctx->nodes[c].next_sibling) {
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

/**
 * Recursive hit-test through node `idx` clipped to `clip`.
 * Mirrors the reverse paint order: inspects `POS_ABS` children before normal in-flow
 * children, and returns `idx` itself only when no clipped child claimed `(x, y)`.
 * @param ctx   Context owning nodes and stylesheets.
 * @param idx   Root node index of the subtree to probe.
 * @param x, y  Screen-space pointer/touch coordinates.
 * @param clip  Effective viewport clip inherited from ancestor overflow/pageview containers.
 * @return      Deepest matching live visible node index, or `EGUI_NULL_IDX`.
 */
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
#if EGUI_USE_PAGEVIEW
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
    } else
#endif
        if (st.overflow != OVERFLOW_VISIBLE) {
        int16_t ins_x = (int16_t)(st.pad_x + st.border_w);
        int16_t ins_y = (int16_t)(st.pad + st.border_w);
        int16_t ix1 = egui__clamp_i16((int32_t)n->x + ins_x);
        int16_t iy1 = egui__clamp_i16((int32_t)n->y + ins_y);
        int16_t ix2 = egui__clamp_i16((int32_t)n->x + n->w - 1 - ins_x);
        int16_t iy2 = egui__clamp_i16((int32_t)n->y + n->h - 1 - ins_y);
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
    if (!ctx || ctx->root == EGUI_NULL_IDX || ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) {
        return EGUI_NULL_IDX;
    }
    GuiRect screen = {0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1)};
#if EGUI_USE_POPOVER_DRAWER
    if (egui_popover_is_open(ctx)) {
        GuiIdx ph = hit_test_node(ctx, ctx->popover.node, x, y, screen);
        if (ph != EGUI_NULL_IDX) return ph;
    }
#endif
    GuiIdx mtop = egui_modal_top(ctx);
    if (mtop != EGUI_NULL_IDX) return hit_test_node(ctx, mtop, x, y, screen);
#if EGUI_USE_POPOVER_DRAWER
    if (egui_drawer_is_open(ctx)) return hit_test_node(ctx, ctx->drawer.node, x, y, screen);
#endif
    return hit_test_node(ctx, ctx->root, x, y, screen);
}

/* ------------------------- interaction helpers ------------------------- */
/**
 * @return true if @p tag is a widget tag that accepts pointer or
 *         keyboard interaction (buttons, inputs, lists, menus, etc.).
 */
#if EGUI_USE_TABS
/**
 * Update hovered tab index and close-button index on `TAG_TABS` when pointer moves.
 */
static void ops_tabs_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    bool on_close = false;
    int16_t ti = egui__tabs_hit_at(ctx, idx, x, y, &on_close);
    int16_t hc = on_close ? ti : -1;
    if (ts && (ts->hover_tab != ti || ts->hover_close != hc)) {
        ts->hover_tab = ti;
        ts->hover_close = hc;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Clear tab and close-button hover highlights when pointer leaves `TAG_TABS`.
 */
static void ops_tabs_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (ts) {
        ts->hover_tab = -1;
        ts->hover_close = -1;
    }
}

/**
 * Handle click on `TAG_TABS`: scroll arrows first if scrollable, otherwise tab close button or
 * tab activation (`egui__tabs_commit_active`). Returns true to suppress generic `on_click`.
 */
static bool ops_tabs_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    GuiRect vp, prev_r, next_r;
    int16_t max_s = 0;
    bool handled_scroll = false;
    if (ts && egui_tabs_scroll_info(ctx, idx, &vp, &prev_r, &next_r, &max_s) && max_s > 0) {
        int16_t step = (ts->flags & EGUI_TABS_VERTICAL) ? 40 : 80;
        if (prev_r.x1 <= prev_r.x2 && egui__pt_in_rect(prev_r, x, y)) {
            egui_tabs_set_scroll(ctx, idx, (int16_t)(ts->scroll_offset - step));
            handled_scroll = true;
        } else if (next_r.x1 <= next_r.x2 && egui__pt_in_rect(next_r, x, y)) {
            egui_tabs_set_scroll(ctx, idx, (int16_t)(ts->scroll_offset + step));
            handled_scroll = true;
        }
    }
    if (!handled_scroll) {
        bool on_close = false;
        int16_t ti = egui__tabs_hit_at(ctx, idx, x, y, &on_close);
        if (ti >= 0) {
            if (on_close && ts && (ts->flags & EGUI_TABS_CLOSABLE)) {
                if (ts->on_close) ts->on_close(idx, (uint16_t)ti, ctx->user_data);
            } else {
                egui__tabs_commit_active(ctx, idx, (uint16_t)ti);
            }
        }
    }
    return true;
}
#endif

/** Track hovered +/- stepper button part on `TAG_SPINBOX` (`-1` dec, `0` body, `+1` inc). */
static void ops_spinbox_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)y;
    int8_t sp = egui__spinbox_hit_part(ctx, idx, x);
    if (ctx->spin_hover_part != sp) {
        ctx->spin_hover_part = sp;
        egui_invalidate_node(ctx, idx);
    }
}

/** Step spinbox value by `+/- step` when clicking its left/right stepper zone. */
static bool ops_spinbox_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)y;
    int8_t sp = egui__spinbox_hit_part(ctx, idx, x);
    if (sp != 0) {
        GuiRangeSlot *rs = egui__ensure_range_slot(ctx, idx);
        if (rs) {
            egui__slider_apply_value(ctx, idx, rs, (int32_t)rs->value + (int32_t)sp * rs->step);
        }
    }
    return true;
}

#if EGUI_USE_LIST
/** Update hovered row and column-resize divider state for `TAG_LIST`. */
static void ops_list_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    int32_t hr = ls ? egui__list_row_at_y(ctx, idx, ls, y) : -1;
    int8_t hd = egui__list_hit_header_div(ctx, idx, x, y);
    if (ctx->list_hover_div != hd) {
        ctx->list_hover_div = hd;
        egui_invalidate_node(ctx, idx);
    }
    if (ls && ls->hover_row != hr) {
        ls->hover_row = hr;
        egui_invalidate_node(ctx, idx);
    }
}

/** Clear row hover index when pointer exits `TAG_LIST`. */
static void ops_list_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (ls) ls->hover_row = -1;
}

/**
 * Dispatch `TAG_LIST` click to column header callback or row selection/multi-toggle +
 * double-click row activation (`ctx->click_count == 2u`).
 */
static bool ops_list_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls) return true;
    int8_t hcol = egui__list_hit_header_col(ctx, idx, x, y);
    if (hcol >= 0) {
        if (ls->on_header_click) ls->on_header_click(idx, (uint8_t)hcol, ctx->user_data);
    } else {
        int32_t r = egui__list_row_at_y(ctx, idx, ls, y);
        if (r >= 0) {
            if (ls->multi_select) {
                egui__list_toggle_multi(ls, (uint32_t)r);
                ls->selected_row = r;
                egui_invalidate_node(ctx, idx);
                if (ls->on_select) ls->on_select(idx, (uint32_t)r, ctx->user_data);
            } else {
                egui__list_commit_select(ctx, idx, ls, r);
            }
            if (ctx->click_count == 2u && egui__node_alive(ctx, idx) &&
                ctx->nodes[idx].tag == TAG_LIST) {
                ls = egui__list_find_slot(ctx, idx);
                if (ls && (uint32_t)r < ls->row_count && ls->on_activate) {
                    ls->on_activate(idx, (uint32_t)r, ctx->user_data);
                }
            }
        }
    }
    return true;
}
#endif

#if EGUI_USE_MENU
/** Highlight the top-level menu item currently under `(x, y)` inside `TAG_MENUBAR`. */
static void ops_menubar_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiMenubarSlot *mb = egui__menubar_find_slot(ctx, idx);
    int16_t bi = mb ? egui__menubar_hit_item(ctx, idx, x, y) : -1;
    if (mb && mb->hover_idx != bi) {
        mb->hover_idx = bi;
        egui_invalidate_node(ctx, idx);
    }
}

/** Clear top-level menubar item hover highlight. */
static void ops_menubar_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiMenubarSlot *mb = egui__menubar_find_slot(ctx, idx);
    if (mb) mb->hover_idx = -1;
}

/** Open the dropdown menu for whichever top-level `TAG_MENUBAR` item was clicked. */
static bool ops_menubar_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    int16_t bi = egui__menubar_hit_item(ctx, idx, x, y);
    if (bi >= 0) egui__menu_open_bar_item(ctx, idx, (uint16_t)bi);
    return true;
}
#endif

/** Open the dropdown popup for `TAG_SELECT` and allow optional user `on_click`. */
static bool ops_select_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)x;
    (void)y;
    egui__open_select_popup(ctx, idx);
    return false;
}

/** Return I-beam text cursor for single-line `TAG_INPUT`. */
static GuiCursor ops_input_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    (void)ctx;
    (void)idx;
    return EGUI_CURSOR_TEXT;
}

/** Return default pointer over overlay scrollbars, or I-beam text cursor inside `TAG_TEXTAREA`. */
static GuiCursor ops_textarea_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    return (ctx->sb_hover_node == idx) ? EGUI_CURSOR_DEFAULT : EGUI_CURSOR_TEXT;
}

#if EGUI_USE_ACCORDION
/** Forward click to `egui__accordion_click` to toggle accordion section expansion. */
static bool ops_accordion_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__accordion_click(ctx, idx, x, y);
    return true;
}

/** Return hand pointer cursor only when hovering an accordion section header bar. */
static GuiCursor ops_accordion_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    return egui__accordion_is_header_hovered(ctx, idx) ? EGUI_CURSOR_POINTER : EGUI_CURSOR_DEFAULT;
}
#endif

#if EGUI_USE_PAGEVIEW
/** Forward click to pageview pagination/tab controls. */
static bool ops_pageview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__pageview_click(ctx, idx, x, y);
    return true;
}
#endif

#if EGUI_USE_ARC_LED
/** Return pointer cursor only for interactive (non-readonly) circular `TAG_ARC` sliders. */
static GuiCursor ops_arc_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    return egui__arc_is_readonly(ctx, idx) ? EGUI_CURSOR_DEFAULT : EGUI_CURSOR_POINTER;
}
#endif

#if EGUI_USE_NAV
/** Forward click to `TAG_SEGMENTED` segment selector. */
static bool ops_segmented_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__segmented_click(ctx, idx, x, y);
    return true;
}

/** Forward click to `TAG_CHIP` (handles close icon vs selectable pill). */
static bool ops_chip_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    return egui__chip_click(ctx, idx, x, y);
}

/** Forward click to `TAG_BREADCRUMB` path segment activation. */
static bool ops_breadcrumb_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__breadcrumb_click(ctx, idx, x, y);
    return true;
}

/** Forward click to `TAG_PAGINATION` prev/page/next controls. */
static bool ops_pagination_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__pagination_click(ctx, idx, x, y);
    return true;
}
#endif

#if EGUI_USE_TREE
/** Forward click to `TAG_TREE` expand chevron or node selection. */
static bool ops_tree_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__tree_click(ctx, idx, x, y);
    return true;
}
#endif

#if EGUI_USE_CHART
/** Forward click to `TAG_CHART` point/bar hit-testing. */
static bool ops_chart_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__chart_click(ctx, idx, x, y);
    return true;
}
#endif

#if EGUI_USE_PICKERS
/** Forward click to `TAG_DATEPICKER` month nav / day selection. */
static bool ops_datepicker_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__datepicker_click(ctx, idx, x, y);
    return true;
}
#endif

#if EGUI_USE_GRIDVIEW
/** Forward click to `TAG_GRIDVIEW` cell selection/activation. */
static bool ops_gridview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__gridview_click(ctx, idx, x, y);
    return true;
}

/** Return default cursor over `TAG_GRIDVIEW` scrollbar, or pointer over grid cells. */
static GuiCursor ops_gridview_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    return (ctx->sb_hover_node == idx) ? EGUI_CURSOR_DEFAULT : EGUI_CURSOR_POINTER;
}
#endif

#if EGUI_USE_RICHTEXT
/** Forward click to `TAG_RICHTEXT` link/selection handler. */
static bool ops_richtext_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__richtext_click(ctx, idx, x, y);
    return true;
}

/** Return pointer over links, I-beam over selectable text, or default otherwise. */
static GuiCursor ops_richtext_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    if (egui__richtext_has_hover_link(ctx, idx)) return EGUI_CURSOR_POINTER;
    return egui__richtext_is_selectable(ctx, idx) ? EGUI_CURSOR_TEXT : EGUI_CURSOR_DEFAULT;
}
#endif

#if EGUI_USE_DOCVIEW
/** Forward click to `TAG_DOCVIEW` link/copy/selection handler. */
static bool ops_docview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    egui__docview_click(ctx, idx, x, y);
    return true;
}

/** Return default cursor on scrollbar, otherwise delegate to docview link/text/default query. */
static GuiCursor ops_docview_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    return (ctx->sb_hover_node == idx) ? EGUI_CURSOR_DEFAULT : egui__docview_cursor(ctx, idx);
}
#endif

static const EguiWidgetOps k_widget_ops[TAG_CUSTOM + 1u] = {
    [TAG_BTN] = {true, NULL, NULL, NULL, NULL},
    [TAG_INPUT] = {true, NULL, NULL, NULL, ops_input_cursor},
    [TAG_CHECKBOX] = {true, NULL, NULL, NULL, NULL},
    [TAG_SWITCH] = {true, NULL, NULL, NULL, NULL},
    [TAG_RADIO] = {true, NULL, NULL, NULL, NULL},
    [TAG_SLIDER] = {true, NULL, NULL, NULL, NULL},
    [TAG_SELECT] = {true, NULL, NULL, ops_select_click, NULL},
#if EGUI_USE_TABS
    [TAG_TABS] = {true, ops_tabs_hover, ops_tabs_clear_hover, ops_tabs_click, NULL},
#else
    [TAG_TABS] = {true, NULL, NULL, NULL, NULL},
#endif
    [TAG_SPINBOX] = {true, ops_spinbox_hover, NULL, ops_spinbox_click, NULL},
#if EGUI_USE_LIST
    [TAG_LIST] = {true, ops_list_hover, ops_list_clear_hover, ops_list_click, NULL},
#else
    [TAG_LIST] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_MENU
    [TAG_MENUBAR] = {true, ops_menubar_hover, ops_menubar_clear_hover, ops_menubar_click, NULL},
#else
    [TAG_MENUBAR] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_ACCORDION
    [TAG_ACCORDION] = {true, egui__accordion_hover, egui__accordion_clear_hover,
                       ops_accordion_click, ops_accordion_cursor},
#else
    [TAG_ACCORDION] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_TREE
    [TAG_TREE] = {true, egui__tree_hover, egui__tree_clear_hover, ops_tree_click, NULL},
#else
    [TAG_TREE] = {true, NULL, NULL, NULL, NULL},
#endif
    [TAG_TEXTAREA] = {true, NULL, NULL, NULL, ops_textarea_cursor},
#if EGUI_USE_KEYBOARD
    [TAG_KEYBOARD] = {true, egui__keyboard_hover, egui__keyboard_clear_hover, NULL, NULL},
#else
    [TAG_KEYBOARD] = {true, NULL, NULL, NULL, NULL},
#endif
    [TAG_ROLLER] = {true, NULL, NULL, NULL, NULL},
#if EGUI_USE_PAGEVIEW
    [TAG_PAGEVIEW] = {true, NULL, NULL, ops_pageview_click, NULL},
#else
    [TAG_PAGEVIEW] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_ARC_LED
    [TAG_ARC] = {true, NULL, NULL, NULL, ops_arc_cursor},
#else
    [TAG_ARC] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_CHART
    [TAG_CHART] = {true, egui__chart_hover, egui__chart_clear_hover, ops_chart_click, NULL},
#else
    [TAG_CHART] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_COMBOBOX
    [TAG_COMBOBOX] = {true, NULL, NULL, NULL, egui__combobox_cursor},
#else
    [TAG_COMBOBOX] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_PICKERS
    [TAG_DATEPICKER] = {true, egui__datepicker_hover, egui__datepicker_clear_hover,
                        ops_datepicker_click, NULL},
#else
    [TAG_DATEPICKER] = {true, NULL, NULL, NULL, NULL},
#endif
    [TAG_COLORPICKER] = {true, NULL, NULL, NULL, NULL},
#if EGUI_USE_NAV
    [TAG_SEGMENTED] = {true, egui__segmented_hover, egui__segmented_clear_hover,
                       ops_segmented_click, NULL},
    [TAG_CHIP] = {true, egui__chip_hover, egui__chip_clear_hover, ops_chip_click, NULL},
    [TAG_BREADCRUMB] = {true, egui__breadcrumb_hover, egui__breadcrumb_clear_hover,
                        ops_breadcrumb_click, NULL},
    [TAG_PAGINATION] = {true, egui__pagination_hover, egui__pagination_clear_hover,
                        ops_pagination_click, NULL},
#else
    [TAG_SEGMENTED] = {true, NULL, NULL, NULL, NULL},
    [TAG_CHIP] = {true, NULL, NULL, NULL, NULL},
    [TAG_BREADCRUMB] = {true, NULL, NULL, NULL, NULL},
    [TAG_PAGINATION] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_GRIDVIEW
    [TAG_GRIDVIEW] = {true, egui__gridview_hover, egui__gridview_clear_hover, ops_gridview_click,
                      ops_gridview_cursor},
#else
    [TAG_GRIDVIEW] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_RICHTEXT
    [TAG_RICHTEXT] = {true, egui__richtext_hover, egui__richtext_clear_hover, ops_richtext_click,
                      ops_richtext_cursor},
#else
    [TAG_RICHTEXT] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_DOCVIEW
    [TAG_DOCVIEW] = {true, egui__docview_hover, egui__docview_clear_hover, ops_docview_click,
                     ops_docview_cursor},
#else
    [TAG_DOCVIEW] = {true, NULL, NULL, NULL, NULL},
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    [TAG_CUSTOM] = {true, egui__custom_hover, egui__custom_clear_hover, NULL, egui__custom_cursor},
#else
    [TAG_CUSTOM] = {false, NULL, NULL, NULL, NULL},
#endif
};

EGUI_STATIC_ASSERT(TAG_CUSTOM + 1u == TAG_COUNT, "TAG_CUSTOM must remain the last tag or update "
                                                 "k_widget_ops");
EGUI_STATIC_ASSERT(sizeof(k_widget_ops) / sizeof(k_widget_ops[0]) == TAG_COUNT, "k_widget_ops size "
                                                                                "must match "
                                                                                "TAG_COUNT");

/** Look up the O(1) interaction ops vtable entry for widget `tag`. */
const EguiWidgetOps *egui__widget_ops(uint8_t tag)
{
    return (tag <= TAG_CUSTOM) ? &k_widget_ops[tag] : (const EguiWidgetOps *)0;
}

/** Return true if `tag` inherently accepts pointer/keyboard interaction even without `on_click`. */
bool egui__is_interactive_tag(uint8_t tag)
{
    const EguiWidgetOps *ops = egui__widget_ops(tag);
    return ops && ops->interactive;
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
        bool hit_interactive = egui__is_interactive_tag(n->tag);
#if EGUI_USE_CUSTOM_WIDGETS
        if (n->tag == TAG_CUSTOM) hit_interactive = egui__custom_is_interactive(ctx, idx);
#endif
        if (hit_interactive || n->on_click) {
            return (n->state & ST_DISABLED) ? EGUI_NULL_IDX : idx;
        }
        if (n->tag == TAG_MODAL || n->tag == TAG_POPOVER || n->tag == TAG_DRAWER) {
            return EGUI_NULL_IDX;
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
#if EGUI_USE_LIST
    ctx->list_hover_div = -1;
#endif
    if (ctx->hovered_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->hovered_node)) {
        const EguiWidgetOps *old_ops = egui__widget_ops(ctx->nodes[ctx->hovered_node].tag);
        if (old_ops && old_ops->on_clear_hover) {
            old_ops->on_clear_hover(ctx, ctx->hovered_node);
        }
        egui__set_node_state_bit(ctx, ctx->hovered_node, ST_HOVERED, false);
    }
    ctx->hovered_node = idx;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        egui__set_node_state_bit(ctx, idx, ST_HOVERED, true);
    }
}

/* ------------------------- popup (select / combobox) helpers ------------------------- */
/**
 * @return true if a select popup or combobox popup is currently open.
 */
bool egui_has_open_popup(const GuiCtx *ctx)
{
    return ctx && ((ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select))
#if EGUI_USE_COMBOBOX
                   || egui__combobox_has_popup(ctx)
#endif
                  );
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

    int32_t x1 = (int32_t)n->x;
    int32_t x2 = (int32_t)n->x + n->w - 1;
    int32_t y1 = (int32_t)n->y + n->h + 4;
    int32_t y2 = y1 + ph - 1;
    if (y2 >= ctx->hal.screen_h && (int32_t)n->y - 4 - ph >= 0) {
        y2 = (int32_t)n->y - 4;
        y1 = y2 - ph + 1;
    }
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= ctx->hal.screen_w) x2 = (int32_t)ctx->hal.screen_w - 1;
    if (y2 >= ctx->hal.screen_h) y2 = (int32_t)ctx->hal.screen_h - 1;
    if (x1 > x2 || y1 > y2) return false;

    if (out_rect) *out_rect = (GuiRect){(int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2};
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
#if EGUI_USE_COMBOBOX
    egui_combobox_close(ctx);
#endif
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
#if EGUI_USE_COMBOBOX
    egui_combobox_close(ctx);
#endif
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

/**
 * Adjust `ctx->select_scroll` so option `item` is visible inside the open select popup.
 * @param ctx   Context owning `select_scroll`.
 * @param idx   Owning `TAG_SELECT` node index.
 * @param item  Option index to keep within the visible popup window.
 */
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

/**
 * Scroll the open `TAG_SELECT` dropdown popup by 1 row when mouse wheel fires inside `pr`.
 * @param ctx   Context.
 * @param x, y  Pointer screen coordinates.
 * @param dy    Signed wheel delta (positive = scroll down).
 * @return      true if `(x, y)` fell inside the open select popup (consuming the wheel event).
 */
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

/**
 * Map screen coordinate `y` inside select popup `pr` to the underlying option index.
 * Accounts for the 4px top popup padding and `ctx->select_scroll` offset.
 * @param ctx      Context.
 * @param sel_idx  Open `TAG_SELECT` node index.
 * @param pr       Popup rect computed by `egui_select_popup_rect`.
 * @param ih       Item row height in pixels.
 * @param y        Screen Y coordinate to hit-test.
 * @return         Option index `[0, count)`, or `-1` if out of bounds.
 */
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
