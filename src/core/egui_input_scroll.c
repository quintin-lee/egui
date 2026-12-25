/*
 * egui_input_scroll.c - scrollbar hit-testing, wheel scrolling, and rect queries.
 */
#include "core/egui_internal.h"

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
        GuiRect hit_r = {(int16_t)(tr.x1 - 2), tr.y1, (int16_t)(tr.x2 + 1), tr.y2};
        if (egui__pt_in_rect(hit_r, x, y)) {
            if (out_track) *out_track = tr;
            if (out_thumb) *out_thumb = th;
            if (out_max_s) *out_max_s = ms;
            if (out_axis) *out_axis = 0u;
            return true;
        }
    }
    if (egui_scrollbar_h_rects(ctx, idx, &tr, &th, &ms)) {
        GuiRect hit_r = {tr.x1, (int16_t)(tr.y1 - 2), tr.x2, (int16_t)(tr.y2 + 1)};
        if (egui__pt_in_rect(hit_r, x, y)) {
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
static bool is_overlay_barrier_tag(uint8_t tag)
{
    return tag == TAG_MODAL || tag == TAG_POPOVER || tag == TAG_DRAWER;
}

GuiIdx egui__hit_scrollbar(GuiCtx *ctx, int16_t x, int16_t y, GuiRect *out_track,
                           GuiRect *out_thumb, int32_t *out_max_s, uint8_t *out_axis)
{
    GuiIdx cur = egui_hit_test(ctx, x, y);
    while (cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur)) {
        if (!(ctx->nodes[cur].state & ST_DISABLED) &&
            scrollbar_hit_check(ctx, cur, x, y, out_track, out_thumb, out_max_s, out_axis)) {
            return cur;
        }
        if (is_overlay_barrier_tag(ctx->nodes[cur].tag)) break;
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
void egui__scrollbar_apply_pos(GuiCtx *ctx, GuiIdx idx, uint8_t axis, int16_t pos,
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
#if EGUI_USE_LIST
    if (ctx->nodes[idx].tag == TAG_LIST) {
        egui_list_set_scroll(ctx, idx, scroll);
        return;
    }
#endif
#if EGUI_USE_TREE
    if (ctx->nodes[idx].tag == TAG_TREE) {
        egui_tree_set_scroll(ctx, idx, scroll);
        return;
    }
#endif
#if EGUI_USE_TEXTAREA
    if (ctx->nodes[idx].tag == TAG_TEXTAREA) {
        egui_textarea_set_scroll(ctx, idx, scroll);
        return;
    }
#endif
#if EGUI_USE_GRIDVIEW
    if (ctx->nodes[idx].tag == TAG_GRIDVIEW) {
        egui_gridview_set_scroll(ctx, idx, scroll);
        return;
    }
#endif
#if EGUI_USE_DOCVIEW
    if (ctx->nodes[idx].tag == TAG_DOCVIEW) {
        egui_docview_set_scroll(ctx, idx, scroll);
        return;
    }
#endif
#if EGUI_DESKTOP
    GuiNode *n = &ctx->nodes[idx];
    if (scroll > 32767) scroll = 32767;
    if (n->scroll_y != (int16_t)scroll) {
        n->scroll_y = (int16_t)scroll;
        egui_layout_subtree(ctx, idx);
        egui_invalidate_node(ctx, idx);
    }
#else
    (void)scroll;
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
void egui__set_sb_hover(GuiCtx *ctx, GuiIdx idx, uint8_t axis)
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
#if EGUI_USE_SPLITTER
void egui__set_split_hover(GuiCtx *ctx, GuiIdx idx)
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
#endif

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
bool egui__scroll_node_by(GuiCtx *ctx, GuiIdx idx, int16_t dx, int16_t dy)
{
    if (!egui__node_alive(ctx, idx)) return false;
    GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return false;
    if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;

    int16_t ins_x = (int16_t)(st.pad_x + st.border_w);
    int16_t ins_y = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - ins_x * 2);
    int16_t inner_h = (int16_t)(n->h - ins_y * 2);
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
GuiIdx egui__find_first_scrollable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return EGUI_NULL_IDX;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return EGUI_NULL_IDX;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return EGUI_NULL_IDX;
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if (inner_h < 0) inner_h = 0;
    if ((st.overflow == OVERFLOW_SCROLL || st.overflow == OVERFLOW_AUTO) &&
        n->content_h > inner_h) {
        return idx;
    }
    for (GuiIdx c = n->first_child; c < EGUI_MAX_NODES; c = ctx->nodes[c].next_sibling) {
        GuiIdx found = egui__find_first_scrollable(ctx, c);
        if (found != EGUI_NULL_IDX) return found;
    }
    return EGUI_NULL_IDX;
}
#endif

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
    if (!ctx || ctx->root == EGUI_NULL_IDX || (dx == 0 && dy == 0)) return;
    if (egui_msgbox_is_open(ctx)) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_wheel(ctx, x, y, dy)) return;
    if (egui__autocomplete_wheel(ctx, x, y, dy)) return;
#endif
#if EGUI_USE_MENU
    if (egui__menu_wheel(ctx, x, y, dy)) return;
#endif
#if EGUI_USE_COMBOBOX
    if (egui__combobox_popup_wheel(ctx, x, y, dy)) return;
#endif
    if (egui__select_popup_wheel(ctx, x, y, dy)) return;
    GuiIdx cur = egui_hit_test(ctx, x, y);
    GuiIdx act = egui__pressable_from(ctx, cur);
    if (act != EGUI_NULL_IDX &&
        (ctx->nodes[act].tag == TAG_SLIDER || ctx->nodes[act].tag == TAG_SPINBOX) && dy != 0) {
        GuiRangeSlot *rs = egui__ensure_range_slot(ctx, act);
        if (rs) {
            int32_t base = (rs->dual && ctx->nodes[act].tag == TAG_SLIDER && rs->active_thumb == 1u)
                               ? rs->high_value
                               : rs->value;
            int32_t d = (dy < 0) ? (int32_t)rs->step : -(int32_t)rs->step;
            egui__slider_apply_value(ctx, act, rs, base + d);
            return;
        }
    }
    while (cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur)) {
        if ((ctx->nodes[cur].state & ST_DISABLED) != 0u) {
            if (is_overlay_barrier_tag(ctx->nodes[cur].tag)) break;
            cur = ctx->nodes[cur].parent;
            continue;
        }
#if EGUI_USE_TABS
        if (ctx->nodes[cur].tag == TAG_TABS) {
            GuiTabsSlot *ts = egui__tabs_find_slot(ctx, cur);
            if (ts && (ts->flags & EGUI_TABS_SCROLLABLE) != 0u) {
                int16_t d = (dy != 0) ? dy : dx;
                int16_t prev = ts->scroll_offset;
                int32_t next_s = (int32_t)prev + d;
                if (next_s < 0) next_s = 0;
                if (next_s > 32767) next_s = 32767;
                egui_tabs_set_scroll(ctx, cur, (int16_t)next_s);
                if (ts->scroll_offset != prev) return;
            }
        }
#endif
#if EGUI_USE_LIST
        if (ctx->nodes[cur].tag == TAG_LIST) {
            if (dy != 0) {
                GuiListSlot *ls = egui__list_find_slot(ctx, cur);
                if (ls) {
                    int32_t prev = ls->scroll_y;
                    egui_list_set_scroll(ctx, cur, prev + dy);
                    if (ls->scroll_y != prev) {
                        egui__scrollbar_poke(ctx, cur);
                        return;
                    }
                }
            }
            if (dx != 0) {
                int32_t prev_x = egui_list_get_scroll_x(ctx, cur);
                egui_list_set_scroll_x(ctx, cur, prev_x + dx);
                if (egui_list_get_scroll_x(ctx, cur) != prev_x) {
                    egui__scrollbar_poke(ctx, cur);
                    return;
                }
            }
        }
#endif
#if EGUI_USE_TREE
        if (ctx->nodes[cur].tag == TAG_TREE) {
            if (dy != 0) {
                int32_t prev = egui_tree_get_scroll(ctx, cur);
                egui_tree_set_scroll(ctx, cur, prev + dy);
                if (egui_tree_get_scroll(ctx, cur) != prev) {
                    egui__scrollbar_poke(ctx, cur);
                    return;
                }
            }
            if (dx != 0) {
                int32_t prev_x = egui_tree_get_scroll_x(ctx, cur);
                egui_tree_set_scroll_x(ctx, cur, prev_x + dx);
                if (egui_tree_get_scroll_x(ctx, cur) != prev_x) {
                    egui__scrollbar_poke(ctx, cur);
                    return;
                }
            }
        }
#endif
#if EGUI_USE_TEXTAREA
        if (ctx->nodes[cur].tag == TAG_TEXTAREA) {
            if (dy != 0) {
                int32_t prev = egui_textarea_get_scroll(ctx, cur);
                egui_textarea_set_scroll(ctx, cur, prev + dy);
                if (egui_textarea_get_scroll(ctx, cur) != prev) {
                    egui__scrollbar_poke(ctx, cur);
                    return;
                }
            }
            if (dx != 0) {
                int16_t prev_x = egui_textarea_get_scroll_x(ctx, cur);
                int32_t next_x = (int32_t)prev_x + dx;
                if (next_x < 0) next_x = 0;
                if (next_x > 32767) next_x = 32767;
                egui_textarea_set_scroll_x(ctx, cur, (int16_t)next_x);
                if (egui_textarea_get_scroll_x(ctx, cur) != prev_x) {
                    egui__scrollbar_poke(ctx, cur);
                    return;
                }
            }
        }
#endif
#if EGUI_USE_GRIDVIEW
        if (ctx->nodes[cur].tag == TAG_GRIDVIEW && dy != 0) {
            int32_t prev = egui_gridview_get_scroll(ctx, cur);
            egui_gridview_set_scroll(ctx, cur, prev + dy);
            if (egui_gridview_get_scroll(ctx, cur) != prev) {
                egui__scrollbar_poke(ctx, cur);
                return;
            }
        }
#endif
#if EGUI_USE_DOCVIEW
        if (ctx->nodes[cur].tag == TAG_DOCVIEW && dy != 0) {
            int32_t prev = egui_docview_get_scroll(ctx, cur);
            GuiDocViewSlot *dvs = (GuiDocViewSlot *)0;
            for (uint16_t di = 0u; di < EGUI_MAX_DOCVIEWS; di++) {
                if (ctx->docviews[di].node == cur) {
                    dvs = &ctx->docviews[di];
                    break;
                }
            }
            if (dvs && (dvs->flags & EGUI_DOCVIEW_SMOOTH_SCROLL) != 0u) {
                int32_t base = dvs->target_scroll_y;
                if (base < 0) base = prev;
                egui_docview_scroll_to(ctx, cur, base + dy);
                egui__scrollbar_poke(ctx, cur);
                return;
            }
            egui_docview_set_scroll(ctx, cur, prev + dy);
            if (egui_docview_get_scroll(ctx, cur) != prev) {
                egui__scrollbar_poke(ctx, cur);
                return;
            }
        }
#endif
#if EGUI_USE_ROLLER
        if (ctx->nodes[cur].tag == TAG_ROLLER && dy != 0) {
            if (egui__roller_wheel(ctx, cur, dy)) return;
        }
#endif
#if EGUI_USE_ARC_LED
        if (ctx->nodes[cur].tag == TAG_ARC && dy != 0) {
            if (egui__arc_wheel(ctx, cur, dy)) return;
        }
#endif
        if (egui__scroll_node_by(ctx, cur, dx, dy)) {
            egui__scrollbar_poke(ctx, cur);
            return;
        }
        if (is_overlay_barrier_tag(ctx->nodes[cur].tag)) break;
        cur = ctx->nodes[cur].parent;
    }
}
#endif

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
bool egui_scrollbar_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track, GuiRect *out_thumb,
                          int32_t *out_max_scroll)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden_in_overlay(ctx, idx)) return false;

    int16_t tx1, ty1, tx2, ty2;
    int32_t max_s = 0;
    int32_t track_h = 0, thumb_h = 0, cur_scroll = 0;
    if (0) {
#if EGUI_USE_LIST
    } else if (n->tag == TAG_LIST) {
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
        int64_t total_h =
            (int64_t)ls->row_count * (ls->row_height > 0 ? ls->row_height : EGUI_LAYOUT_LIST_ROW_H);
        track_h = (int32_t)ty2 - ty1 + 1;
        thumb_h = (int32_t)((int64_t)track_h * body_h / (total_h > 0 ? total_h : 1));
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
        cur_scroll = ls->scroll_y;
#endif
#if EGUI_USE_TREE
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
#endif
#if EGUI_USE_TEXTAREA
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
#endif
#if EGUI_USE_GRIDVIEW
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
#endif
#if EGUI_USE_DOCVIEW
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
#endif
    } else {
#if EGUI_DESKTOP
        CssComputed st;
        egui_resolve_style(ctx, n, &st);
        if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;
        int16_t ins_x = (int16_t)(st.pad_x + st.border_w);
        int16_t ins_y = (int16_t)(st.pad + st.border_w);
        int16_t inner_w = (int16_t)(n->w - ins_x * 2);
        int16_t inner_h = (int16_t)(n->h - ins_y * 2);
        if (inner_w <= 8 || inner_h <= 12 || n->content_h <= inner_h) return false;
        tx2 = (int16_t)(n->x + n->w - 1 - st.border_w - 2);
        tx1 = (int16_t)(tx2 - 4);
        ty1 = (int16_t)(n->y + ins_y);
        ty2 = (int16_t)(n->y + n->h - 1 - ins_y);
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
    if (out_track) *out_track = (GuiRect){tx1, ty1, tx2, ty2};
    if (out_thumb)
        *out_thumb = (GuiRect){tx1, (int16_t)thumb_y, tx2, (int16_t)(thumb_y + thumb_h - 1)};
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
bool egui_scrollbar_h_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track, GuiRect *out_thumb,
                            int32_t *out_max_scroll) /* NOLINT(readability-non-const-parameter) */
{
#if EGUI_DESKTOP
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || n->tag == TAG_LIST || n->tag == TAG_TREE ||
        n->tag == TAG_TEXTAREA || n->tag == TAG_GRIDVIEW || n->tag == TAG_DOCVIEW ||
        egui__ancestor_hidden_in_overlay(ctx, idx)) {
        return false;
    }

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;

    int16_t ins_x = (int16_t)(st.pad_x + st.border_w);
    int16_t ins_y = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - ins_x * 2);
    int16_t inner_h = (int16_t)(n->h - ins_y * 2);
    if (inner_w <= 12 || inner_h <= 8 || n->content_w <= inner_w) return false;

    int16_t ty2 = (int16_t)(n->y + n->h - 1 - st.border_w - 2);
    int16_t ty1 = (int16_t)(ty2 - 4);
    int16_t tx1 = (int16_t)(n->x + ins_x);
    int16_t tx2 = (int16_t)(n->x + n->w - 1 - ins_x);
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
    if (out_track) *out_track = (GuiRect){tx1, ty1, tx2, ty2};
    if (out_thumb)
        *out_thumb = (GuiRect){(int16_t)thumb_x, ty1, (int16_t)(thumb_x + thumb_w - 1), ty2};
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
