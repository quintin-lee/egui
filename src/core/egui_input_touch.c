/*
 * egui_input_touch.c - pointer/touch press, drag, and release routing.
 */
#include "core/egui_internal.h"

void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    if (egui__msgbox_touch(ctx, x, y, pressed)) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_touch(ctx, x, y, pressed)) return;
#endif
    if (egui_menu_is_open(ctx)) {
        uint8_t depth = egui_menu_depth(ctx);
        int16_t hit_lv = -1;
        GuiRect hit_mr = { 0, 0, -1, -1 };
        for (int16_t lv = (int16_t)depth - 1; lv >= 0; lv--) {
            GuiRect mr;
            if (egui_menu_level_rect(ctx, (uint8_t)lv, &mr) && egui__pt_in_rect(mr, x, y)) {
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
#if EGUI_USE_OVERLAYS
    if (egui__autocomplete_touch(ctx, x, y, pressed)) return;
#endif
    if (egui__combobox_popup_touch(ctx, x, y, pressed)) return;
    if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
        GuiRect pr;
        int16_t ih = 0;
        if (egui_select_popup_rect(ctx, ctx->open_select, &pr, &ih)) {
            bool in_popup = egui__pt_in_rect(pr, x, y);
            if (pressed) {
                if (!ctx->touch_active) {
                    if (in_popup) {
                        ctx->touch_active = true;
                        ctx->touch_node = ctx->open_select;
                        ctx->select_hover_item = egui__popup_item_at(ctx, ctx->open_select, pr, ih, y);
                        egui_invalidate(ctx, pr);
                        return;
                    }
                    egui__close_select_popup(ctx);
                    ctx->touch_active = true;
                    ctx->touch_node = EGUI_NULL_IDX;
                    return;
                }
                if (ctx->touch_node == ctx->open_select && in_popup) {
                    int16_t item = egui__popup_item_at(ctx, ctx->open_select, pr, ih, y);
                    if (item != ctx->select_hover_item) {
                        ctx->select_hover_item = item;
                        egui_invalidate(ctx, pr);
                    }
                }
                return;
            }
            if (ctx->touch_node == ctx->open_select) {
                GuiIdx sel = ctx->open_select;
                int16_t item = in_popup ? egui__popup_item_at(ctx, sel, pr, ih, y) : -1;
                ctx->touch_node = EGUI_NULL_IDX;
                ctx->touch_active = false;
                if (item >= 0) egui__commit_select_index(ctx, sel, (uint16_t)item);
                return;
            }
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->touch_active = false;
            return;
        }
        egui__close_select_popup(ctx);
    }

    GuiIdx leaf = egui_hit_test(ctx, x, y);
    GuiIdx hit = egui__pressable_from(ctx, leaf);

    if (pressed) {
        egui__hide_active_tooltip(ctx);
        if (!ctx->touch_active && egui_popover_is_open(ctx)) {
            GuiRect pop_r;
            if (egui_popover_rect(ctx, &pop_r) && !egui__pt_in_rect(pop_r, x, y)) {
                egui_popover_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        }
        if (!ctx->touch_active && egui_modal_is_open(ctx)) {
            GuiIdx mtop = egui_modal_top(ctx);
            const GuiNode *mn = &ctx->nodes[mtop];
            GuiRect mrect = { mn->x, mn->y, (int16_t)(mn->x + mn->w - 1), (int16_t)(mn->y + mn->h - 1) };
            if (!egui__pt_in_rect(mrect, x, y)) {
                bool dismiss = true;
                uint8_t d = ctx->modal_depth;
                if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
                for (uint8_t mi = d; mi > 0u; mi--) {
                    if (ctx->modal_stack[mi - 1u].node == mtop) {
                        dismiss = ctx->modal_stack[mi - 1u].dismiss_backdrop;
                        break;
                    }
                }
                if (dismiss) egui_modal_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        } else if (!ctx->touch_active && egui_drawer_is_open(ctx)) {
            GuiRect drw_r;
            if (egui_drawer_rect(ctx, &drw_r) && !egui__pt_in_rect(drw_r, x, y)) {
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
            GuiIdx sb = egui__hit_scrollbar(ctx, x, y, &sb_tr, &sb_th, &sb_ms, &sb_axis);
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
                        egui__scrollbar_apply_pos(ctx, sb, 1u, x, ctx->sb_drag_offset);
                    }
                } else {
                    if (y >= sb_th.y1 && y <= sb_th.y2) {
                        ctx->sb_drag_offset = (int16_t)(y - sb_th.y1);
                    } else {
                        int16_t th_h = (int16_t)(sb_th.y2 - sb_th.y1 + 1);
                        ctx->sb_drag_offset = (int16_t)(th_h / 2);
                        egui__scrollbar_apply_pos(ctx, sb, 0u, y, ctx->sb_drag_offset);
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
            if (hit != EGUI_NULL_IDX) {
                int32_t dx = (int32_t)x - ctx->last_click_x;
                int32_t dy = (int32_t)y - ctx->last_click_y;
                if (dx < 0) dx = -dx;
                if (dy < 0) dy = -dy;
                if (ctx->last_click_node == hit &&
                    ctx->click_age_ms <= (uint32_t)EGUI_DBLCLICK_MS &&
                    dx <= (int32_t)EGUI_DBLCLICK_DIST && dy <= (int32_t)EGUI_DBLCLICK_DIST) {
                    if (ctx->click_count >= 3u) ctx->click_count = 1u;
                    else ctx->click_count = (uint8_t)(ctx->click_count + 1u);
                } else {
                    ctx->click_count = 1u;
                }
                ctx->click_age_ms = 0u;
                ctx->last_click_x = x;
                ctx->last_click_y = y;
                ctx->last_click_node = hit;
            } else {
                ctx->click_count = 0u;
                ctx->click_age_ms = 0u;
                ctx->last_click_node = EGUI_NULL_IDX;
            }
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
            if (hit != EGUI_NULL_IDX && egui__is_interactive_tag(ctx->nodes[hit].tag) &&
                ctx->nodes[hit].tag != TAG_KEYBOARD) {
                egui__set_focus(ctx, hit);
            }
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SLIDER) {
                egui__slider_update_from_x(ctx, hit, x, true);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SPINBOX) {
                ctx->spin_press_part = egui__spinbox_hit_part(ctx, hit, x);
                egui_invalidate_node(ctx, hit);
            }
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_INPUT) {
                GuiInputSlot *slot = egui__get_input_slot(ctx, hit);
                if (slot) {
                    const GuiNode *in = &ctx->nodes[hit];
                    CssComputed st;
                    egui_resolve_style(ctx, in, &st);
                    int16_t inset = (int16_t)(st.pad + st.border_w);
                    int16_t rel_x = (int16_t)(x - (in->x + inset) + slot->scroll_x);
                    uint16_t pos = egui__input_hit_byte_slot(ctx, slot, rel_x, st.font_size);
                    if (ctx->click_count == 2u) {
                        uint16_t wa = pos, wb = pos;
                        egui__utf8_word_bounds(slot->buf, slot->len, pos, &wa, &wb);
                        slot->sel_anchor = wa;
                        slot->caret = wb;
                    } else if (ctx->click_count == 3u) {
                        slot->sel_anchor = 0u;
                        slot->caret = slot->len;
                    } else {
                        slot->caret = pos;
                        slot->sel_anchor = pos;
                    }
#if EGUI_DESKTOP
                    egui__ime_clear(ctx);
#endif
                    egui__input_sync_scroll(ctx, in, slot);
                    egui_invalidate_node(ctx, hit);
                }
#if EGUI_USE_TEXTAREA
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_TEXTAREA) {
                egui__textarea_touch_down(ctx, hit, x, y);
#endif
#if EGUI_USE_KEYBOARD
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_KEYBOARD) {
                egui__keyboard_touch_down(ctx, hit, x, y);
#endif
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ROLLER) {
                egui__roller_touch_down(ctx, hit, x, y);
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_COMBOBOX) {
                egui__combobox_touch_down(ctx, hit, x, y);
#if EGUI_USE_PICKERS
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_COLORPICKER) {
                egui__colorpicker_touch_down(ctx, hit, x, y);
#endif
#if EGUI_USE_RICHTEXT
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_RICHTEXT) {
                egui__richtext_touch_down(ctx, hit, x, y);
#endif
#if EGUI_USE_DOCVIEW
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_DOCVIEW) {
                egui__docview_touch_down(ctx, hit, x, y);
#endif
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
                egui__scrollbar_apply_pos(ctx, ctx->sb_drag_node, ctx->sb_drag_axis,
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
                egui__slider_update_from_x(ctx, ctx->touch_node, x, false);
                return;
            }
#if EGUI_USE_PICKERS
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_COLORPICKER) {
                egui__colorpicker_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
#endif
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_INPUT) {
                if (ctx->click_count <= 1u) {
                    GuiInputSlot *slot = egui__get_input_slot(ctx, ctx->touch_node);
                    if (slot) {
                        const GuiNode *in = &ctx->nodes[ctx->touch_node];
                        CssComputed st;
                        egui_resolve_style(ctx, in, &st);
                        int16_t inset = (int16_t)(st.pad + st.border_w);
                        int16_t rel_x = (int16_t)(x - (in->x + inset) + slot->scroll_x);
                        uint16_t pos = egui__input_hit_byte_slot(ctx, slot, rel_x, st.font_size);
                        if (slot->caret != pos) {
                            slot->caret = pos;
#if EGUI_DESKTOP
                            egui__ime_clear(ctx);
#endif
                            egui__input_sync_scroll(ctx, in, slot);
                            egui_invalidate_node(ctx, ctx->touch_node);
                        }
                    }
                }
                return;
            }
#if EGUI_USE_TEXTAREA
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_TEXTAREA) {
                egui__textarea_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
#endif
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_COMBOBOX) {
                egui__combobox_touch_drag(ctx, ctx->touch_node, x);
                return;
            }
#if EGUI_USE_RICHTEXT
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_RICHTEXT) {
                if (egui__richtext_touch_drag(ctx, ctx->touch_node, x, y)) {
                    return;
                }
            }
#endif
#if EGUI_USE_DOCVIEW
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_DOCVIEW) {
                if (egui__docview_touch_drag(ctx, ctx->touch_node, x, y)) {
                    return;
                }
            }
#endif
#if EGUI_USE_KEYBOARD
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_KEYBOARD) {
                egui__keyboard_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
#endif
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
#if EGUI_USE_KEYBOARD
        egui__keyboard_touch_up(ctx, target, x, y, hit == target);
#endif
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
#if EGUI_USE_PICKERS
        egui__colorpicker_touch_up(ctx, target);
#endif
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) && hit == target) {
        if (ctx->nodes[target].tag == TAG_SELECT) {
            egui__open_select_popup(ctx, target);
        } else if (ctx->nodes[target].tag == TAG_TABS) {
            GuiTabsSlot *ts = egui__tabs_find_slot(ctx, target);
            GuiRect vp, prev_r, next_r;
            int16_t max_s = 0;
            bool handled_scroll = false;
            if (ts && egui_tabs_scroll_info(ctx, target, &vp, &prev_r, &next_r, &max_s) &&
                max_s > 0) {
                int16_t step = (ts->flags & EGUI_TABS_VERTICAL) ? 40 : 80;
                if (prev_r.x1 <= prev_r.x2 && egui__pt_in_rect(prev_r, x, y)) {
                    egui_tabs_set_scroll(ctx, target, (int16_t)(ts->scroll_offset - step));
                    handled_scroll = true;
                } else if (next_r.x1 <= next_r.x2 && egui__pt_in_rect(next_r, x, y)) {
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
            int8_t sp = egui__spinbox_hit_part(ctx, target, x);
            if (sp != 0) {
                GuiRangeSlot *rs = egui__ensure_range_slot(ctx, target);
                if (rs) {
                    egui__slider_apply_value(ctx, target, rs,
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
                        if (ctx->click_count == 2u && ls->on_activate) {
                            ls->on_activate(target, (uint32_t)r, ctx->user_data);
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
#if EGUI_USE_TREE
        } else if (ctx->nodes[target].tag == TAG_TREE) {
            egui__tree_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#endif
        } else if (ctx->nodes[target].tag == TAG_PAGEVIEW) {
            egui__pageview_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#if EGUI_USE_CHART
        } else if (ctx->nodes[target].tag == TAG_CHART) {
            egui__chart_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#endif
#if EGUI_USE_PICKERS
        } else if (ctx->nodes[target].tag == TAG_DATEPICKER) {
            egui__datepicker_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#endif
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
#if EGUI_USE_GRIDVIEW
        } else if (ctx->nodes[target].tag == TAG_GRIDVIEW) {
            egui__gridview_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#endif
#if EGUI_USE_RICHTEXT
        } else if (ctx->nodes[target].tag == TAG_RICHTEXT) {
            egui__richtext_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#endif
#if EGUI_USE_DOCVIEW
        } else if (ctx->nodes[target].tag == TAG_DOCVIEW) {
            egui__docview_click(ctx, target, x, y);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
#endif
        } else {
            egui__activate_toggle_or_radio(ctx, target);
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        }
    }
}

uint8_t egui_input_click_count(const GuiCtx *ctx)
{
    return ctx ? ctx->click_count : 0u;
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
