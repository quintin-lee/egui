/*
 * egui_input_pointer.c - desktop pointer hover and leave handling.
 */
#include "core/egui_internal.h"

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
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_move(ctx, x, y)) return;
#endif
    if (egui_menu_is_open(ctx)) {
        uint8_t depth = egui_menu_depth(ctx);
        bool in_any = false;
        for (int16_t lv = (int16_t)depth - 1; lv >= 0; lv--) {
            GuiRect mr;
            if (!egui_menu_level_rect(ctx, (uint8_t)lv, &mr) || !egui__pt_in_rect(mr, x, y)) continue;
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
                    egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
                    egui__set_hover(ctx, ctx->menu.owner_menubar);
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
        egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
        egui__set_split_hover(ctx, EGUI_NULL_IDX);
        egui__set_hover(ctx, EGUI_NULL_IDX);
        return;
    }
#if EGUI_USE_OVERLAYS
    if (egui__autocomplete_move(ctx, x, y)) {
        egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
        egui__set_split_hover(ctx, EGUI_NULL_IDX);
        egui__set_hover(ctx, EGUI_NULL_IDX);
        return;
    }
#endif
    if (ctx->list_resize_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->list_resize_node)) {
        egui__list_apply_resize(ctx, x);
        return;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->split_drag_node)) {
        egui__splitter_drag_move(ctx, x, y);
        return;
    }
    if (ctx->sb_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->sb_drag_node)) {
        egui__scrollbar_apply_pos(ctx, ctx->sb_drag_node, ctx->sb_drag_axis,
                            ctx->sb_drag_axis ? x : y, ctx->sb_drag_offset);
        return;
    }
    if (egui__combobox_popup_move(ctx, x, y)) {
        egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
        egui__set_split_hover(ctx, EGUI_NULL_IDX);
        egui__set_hover(ctx, ctx->open_combo);
        return;
    }
    if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
        GuiRect pr;
        int16_t ih = 0;
        if (egui_select_popup_rect(ctx, ctx->open_select, &pr, &ih) && egui__pt_in_rect(pr, x, y)) {
            int16_t item = egui__popup_item_at(ctx, ctx->open_select, pr, ih, y);
            if (item != ctx->select_hover_item) {
                ctx->select_hover_item = item;
                egui_invalidate(ctx, pr);
            }
            egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
            egui__set_split_hover(ctx, EGUI_NULL_IDX);
            egui__set_hover(ctx, ctx->open_select);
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
    GuiIdx sb_h = egui__hit_scrollbar(ctx, x, y, &sb_tr, &sb_th, &sb_ms, &sb_axis);
    egui__set_sb_hover(ctx, sb_h, sb_axis);
    GuiIdx leaf_hit = egui_hit_test(ctx, x, y);
    GuiIdx sp_h = (sb_h == EGUI_NULL_IDX) ? egui__splitter_hit_sash(ctx, leaf_hit, x, y) : EGUI_NULL_IDX;
    GuiIdx hit = egui__pressable_from(ctx, leaf_hit);
    egui__set_hover(ctx, hit);
    egui__set_split_hover(ctx, sp_h);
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
        int8_t sp = egui__spinbox_hit_part(ctx, hit, x);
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
#if EGUI_USE_TREE
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_TREE) {
        egui__tree_hover(ctx, hit, x, y);
#endif
#if EGUI_USE_KEYBOARD
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_KEYBOARD) {
        egui__keyboard_hover(ctx, hit, x, y);
#endif
#if EGUI_USE_CHART
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_CHART) {
        egui__chart_hover(ctx, hit, x, y);
#endif
#if EGUI_USE_PICKERS
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_DATEPICKER) {
        egui__datepicker_hover(ctx, hit, x, y);
#endif
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SEGMENTED) {
        egui__segmented_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_CHIP) {
        egui__chip_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_BREADCRUMB) {
        egui__breadcrumb_hover(ctx, hit, x, y);
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_PAGINATION) {
        egui__pagination_hover(ctx, hit, x, y);
#if EGUI_USE_GRIDVIEW
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_GRIDVIEW) {
        egui__gridview_hover(ctx, hit, x, y);
#endif
#if EGUI_USE_RICHTEXT
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_RICHTEXT) {
        egui__richtext_hover(ctx, hit, x, y);
#endif
#if EGUI_USE_DOCVIEW
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_DOCVIEW) {
        egui__docview_hover(ctx, hit, x, y);
#endif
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
    egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
    egui__set_split_hover(ctx, EGUI_NULL_IDX);
    ctx->list_hover_div = -1;
    egui__set_hover(ctx, EGUI_NULL_IDX);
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
#if EGUI_USE_OVERLAYS
    if (egui_cmdpalette_is_open(ctx)) return egui__cmdpalette_cursor(ctx);
    if (egui_autocomplete_is_open(ctx)) {
        GuiCursor ac_cur = egui__autocomplete_cursor(ctx);
        if (ac_cur != EGUI_CURSOR_DEFAULT) return ac_cur;
    }
#endif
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
#if EGUI_USE_RICHTEXT
    if (n->tag == TAG_RICHTEXT) {
        if (egui__richtext_has_hover_link(ctx, ctx->hovered_node)) return EGUI_CURSOR_POINTER;
        return egui__richtext_is_selectable(ctx, ctx->hovered_node) ? EGUI_CURSOR_TEXT
                                                                   : EGUI_CURSOR_DEFAULT;
    }
#endif
#if EGUI_USE_DOCVIEW
    if (n->tag == TAG_DOCVIEW) {
        return (ctx->sb_hover_node == ctx->hovered_node)
                   ? EGUI_CURSOR_DEFAULT
                   : egui__docview_cursor(ctx, ctx->hovered_node);
    }
#endif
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
    if (egui__is_interactive_tag(n->tag) || n->on_click) return EGUI_CURSOR_POINTER;
    return EGUI_CURSOR_DEFAULT;
}


