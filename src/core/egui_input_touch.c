/*
 * egui_input_touch.c - pointer/touch press, drag, and release routing.
 */
#include "core/egui_internal.h"

/**
 * Dispatch a pointer/touch press, drag-move (`pressed == true`), or release (`pressed == false`)
 * event at screen coordinates `(x, y)`.
 * Handles pending-to-active drag-and-drop promotion, modal/popover/menu/popup dismissal and
 * picking, scrollbar/splitter/slider/text-selection drags, multi-click tracking, and finally
 * widget click dispatch upon release over the pressed node.
 * @param ctx      Context.
 * @param x, y     Screen pixel coordinates.
 * @param pressed  true when button/finger is down, false on release.
 */
#if EGUI_USE_PAGEVIEW
static bool is_drag_consuming_tag(uint8_t tag)
{
    return tag == TAG_SLIDER || tag == TAG_INPUT || tag == TAG_TEXTAREA || tag == TAG_COMBOBOX ||
           tag == TAG_ARC || tag == TAG_COLORPICKER || tag == TAG_ROLLER || tag == TAG_CUSTOM;
}
#endif

/**
 * Cancel any active pointer/touch drag capture (scrollbar, splitter, list column resize,
 * pageview swipe, generic touch press) and clear `ST_PRESSED` on the pressed node.
 */
void egui__cancel_active_drags(GuiCtx *ctx)
{
    if (!ctx) return;
    if (ctx->pressed_node != EGUI_NULL_IDX) {
        GuiIdx p = ctx->pressed_node;
        ctx->pressed_node = EGUI_NULL_IDX;
        if (egui__node_alive(ctx, p)) {
            egui__set_node_state_bit(ctx, p, ST_PRESSED, false);
        }
    }
    ctx->touch_active = false;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->spin_press_part = 0;
    if (ctx->sb_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sb = ctx->sb_drag_node;
        ctx->sb_drag_node = EGUI_NULL_IDX;
        ctx->sb_drag_axis = 0u;
        if (egui__node_alive(ctx, old_sb)) egui_invalidate_node(ctx, old_sb);
    }
#if EGUI_USE_SPLITTER
    if (ctx->split_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sp = ctx->split_drag_node;
        ctx->split_drag_node = EGUI_NULL_IDX;
        ctx->split_drag_offset = 0;
        if (egui__node_alive(ctx, old_sp)) egui_invalidate_node(ctx, old_sp);
    }
#endif
#if EGUI_USE_LIST
    if (ctx->list_resize_node != EGUI_NULL_IDX) {
        GuiIdx old_lr = ctx->list_resize_node;
        ctx->list_resize_node = EGUI_NULL_IDX;
        ctx->list_resize_col = -1;
        if (egui__node_alive(ctx, old_lr)) egui_invalidate_node(ctx, old_lr);
    }
#endif
#if EGUI_USE_PAGEVIEW
    ctx->pv_drag_node = EGUI_NULL_IDX;
#endif
}

void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (!ctx || ctx->root == EGUI_NULL_IDX) return;
    ctx->pointer_x = x;
    ctx->pointer_y = y;
    if (pressed) {
        if (ctx->dnd.pending && !ctx->touch_active) {
            ctx->dnd.start_x = x;
            ctx->dnd.start_y = y;
        } else if (ctx->dnd.pending && ctx->touch_active) {
            int32_t dx_d = (int32_t)x - (int32_t)ctx->dnd.start_x;
            int32_t dy_d = (int32_t)y - (int32_t)ctx->dnd.start_y;
            if (dx_d < 0) dx_d = -dx_d;
            if (dy_d < 0) dy_d = -dy_d;
            if (dx_d >= EGUI_DND_THRESHOLD || dy_d >= EGUI_DND_THRESHOLD) {
                ctx->dnd.active = true;
                ctx->dnd.pending = false;
                if (ctx->pressed_node != EGUI_NULL_IDX &&
                    egui__node_alive(ctx, ctx->pressed_node)) {
                    egui__set_node_state_bit(ctx, ctx->pressed_node, ST_PRESSED, false);
                }
                ctx->pressed_node = EGUI_NULL_IDX;
                ctx->touch_node = EGUI_NULL_IDX;
#if EGUI_USE_PAGEVIEW
                ctx->pv_drag_node = EGUI_NULL_IDX;
#endif
                if (ctx->dnd.on_dnd) {
                    (void)ctx->dnd.on_dnd(ctx->dnd.source, EGUI_NULL_IDX, EGUI_DND_START, x, y,
                                          ctx->dnd.payload_id, ctx->dnd.payload_ptr,
                                          ctx->user_data);
                }
            }
        }
        if (ctx->dnd.active) {
            GuiIdx tgt = egui_hit_test(ctx, x, y);
            ctx->dnd.cur_x = x;
            ctx->dnd.cur_y = y;
            ctx->dnd.target = tgt;
            bool acc = ctx->dnd.on_dnd ? ctx->dnd.on_dnd(ctx->dnd.source, tgt, EGUI_DND_MOVE, x, y,
                                                         ctx->dnd.payload_id, ctx->dnd.payload_ptr,
                                                         ctx->user_data)
                                       : false;
            if (ctx->dnd.active) ctx->dnd.accepted = acc;
            if (ctx->hal.screen_w > 0 && ctx->hal.screen_h > 0) {
                egui_invalidate(ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                               (int16_t)(ctx->hal.screen_h - 1)});
            }
            return;
        }
    } else {
        if (ctx->dnd.active) {
            GuiIdx src = ctx->dnd.source;
            GuiIdx tgt = egui_hit_test(ctx, x, y);
            uint32_t pid = ctx->dnd.payload_id;
            void *pptr = ctx->dnd.payload_ptr;
            GuiDndFn cb = ctx->dnd.on_dnd;
            bool acc = cb ? cb(src, tgt, EGUI_DND_MOVE, x, y, pid, pptr, ctx->user_data) : false;
            if (!ctx->dnd.active || ctx->dnd.source != src || !egui__node_alive(ctx, src)) {
                ctx->touch_active = false;
                ctx->touch_node = EGUI_NULL_IDX;
                ctx->pressed_node = EGUI_NULL_IDX;
                return;
            }
            bool do_drop = acc && tgt != EGUI_NULL_IDX && egui__node_alive(ctx, tgt);
            pid = ctx->dnd.payload_id;
            pptr = ctx->dnd.payload_ptr;
            cb = ctx->dnd.on_dnd;
            ctx->dnd.active = false;
            ctx->dnd.pending = false;
            ctx->dnd.accepted = false;
            ctx->dnd.source = EGUI_NULL_IDX;
            ctx->dnd.target = EGUI_NULL_IDX;
            ctx->dnd.payload_id = 0u;
            ctx->dnd.payload_ptr = (void *)0;
            ctx->dnd.label[0] = '\0';
            ctx->touch_active = false;
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->pressed_node = EGUI_NULL_IDX;
            if (ctx->hal.screen_w > 0 && ctx->hal.screen_h > 0) {
                egui_invalidate(ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                               (int16_t)(ctx->hal.screen_h - 1)});
            }
            if (cb) {
                (void)cb(src, tgt, do_drop ? EGUI_DND_DROP : EGUI_DND_CANCEL, x, y, pid, pptr,
                         ctx->user_data);
            }
            return;
        }
        if (ctx->dnd.pending) {
            ctx->dnd.pending = false;
            ctx->dnd.source = EGUI_NULL_IDX;
            ctx->dnd.payload_id = 0u;
            ctx->dnd.payload_ptr = (void *)0;
            ctx->dnd.label[0] = '\0';
        }
    }
    if (egui__msgbox_touch(ctx, x, y, pressed)) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_touch(ctx, x, y, pressed)) return;
#endif
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) {
        uint8_t depth = egui_menu_depth(ctx);
        int16_t hit_lv = -1;
        GuiRect hit_mr = {0, 0, -1, -1};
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
#endif
#if EGUI_USE_OVERLAYS
    if (egui__autocomplete_touch(ctx, x, y, pressed)) return;
#endif
#if EGUI_USE_COMBOBOX
    if (egui__combobox_popup_touch(ctx, x, y, pressed)) return;
#endif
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
                        ctx->select_hover_item =
                            egui__popup_item_at(ctx, ctx->open_select, pr, ih, y);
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
#if EGUI_USE_POPOVER_DRAWER
        if (!ctx->touch_active && egui_popover_is_open(ctx)) {
            GuiRect pop_r;
            if (egui_popover_rect(ctx, &pop_r) && !egui__pt_in_rect(pop_r, x, y)) {
                egui_popover_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        }
#endif
        if (!ctx->touch_active && egui_modal_is_open(ctx)) {
            GuiIdx mtop = egui_modal_top(ctx);
            const GuiNode *mn = &ctx->nodes[mtop];
            GuiRect mrect = {mn->x, mn->y, (int16_t)(mn->x + mn->w - 1),
                             (int16_t)(mn->y + mn->h - 1)};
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
        }
#if EGUI_USE_POPOVER_DRAWER
        else if (!ctx->touch_active && egui_drawer_is_open(ctx)) {
            GuiRect drw_r;
            if (egui_drawer_rect(ctx, &drw_r) && !egui__pt_in_rect(drw_r, x, y)) {
                if (ctx->drawer.dismiss_backdrop) egui_drawer_close(ctx);
                ctx->touch_active = true;
                ctx->touch_node = EGUI_NULL_IDX;
                return;
            }
        }
#endif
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
#if EGUI_USE_LIST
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
#endif
#if EGUI_USE_SPLITTER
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
#endif
#if EGUI_USE_PAGEVIEW
            {
                bool skip_pv = (hit != EGUI_NULL_IDX && is_drag_consuming_tag(ctx->nodes[hit].tag));
                GuiIdx pv = skip_pv ? EGUI_NULL_IDX : egui__pageview_find_ancestor(ctx, leaf);
                if (pv != EGUI_NULL_IDX) {
                    egui__pageview_drag_begin(ctx, pv, x, y);
                    ctx->pv_drag_node = pv;
                }
            }
#else
            (void)leaf;
#endif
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
                    if (ctx->click_count >= 3u)
                        ctx->click_count = 1u;
                    else
                        ctx->click_count = (uint8_t)(ctx->click_count + 1u);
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
                if (ctx->pressed_node != EGUI_NULL_IDX &&
                    egui__node_alive(ctx, ctx->pressed_node)) {
                    egui__set_node_state_bit(ctx, ctx->pressed_node, ST_PRESSED, false);
                }
                ctx->pressed_node = hit;
                if (hit != EGUI_NULL_IDX) {
                    egui__set_node_state_bit(ctx, hit, ST_PRESSED, true);
                }
            }
            /* focus follows the finger on touch devices (virtual keyboard preserves target focus)
             */
            if (hit != EGUI_NULL_IDX && egui__is_focusable(ctx, hit)) {
                egui__set_focus(ctx, hit);
            }
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_SLIDER) {
                egui__slider_update_from_x(ctx, hit, x, true);
#if EGUI_USE_ARC_LED
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, hit, x, y);
#endif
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
                    int16_t inset = (int16_t)(st.pad_x + st.border_w);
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
#if EGUI_USE_ROLLER
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_ROLLER) {
                egui__roller_touch_down(ctx, hit, x, y);
#endif
#if EGUI_USE_COMBOBOX
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_COMBOBOX) {
                egui__combobox_touch_down(ctx, hit, x, y);
#endif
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
#if EGUI_USE_CUSTOM_WIDGETS
            } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_CUSTOM) {
                (void)egui__custom_touch(ctx, hit, x, y, EGUI_TOUCH_DOWN);
#endif
            }
        } else {
#if EGUI_USE_LIST
            if (ctx->list_resize_node != EGUI_NULL_IDX) {
                if (egui__node_alive(ctx, ctx->list_resize_node) &&
                    !(ctx->nodes[ctx->list_resize_node].state & ST_DISABLED) &&
                    !egui__ancestor_hidden_in_overlay(ctx, ctx->list_resize_node)) {
                    egui__list_apply_resize(ctx, x);
                    return;
                }
                egui__cancel_active_drags(ctx);
                return;
            }
#endif
#if EGUI_USE_SPLITTER
            if (ctx->split_drag_node != EGUI_NULL_IDX) {
                if (egui__node_alive(ctx, ctx->split_drag_node) &&
                    !(ctx->nodes[ctx->split_drag_node].state & ST_DISABLED) &&
                    !egui__ancestor_hidden_in_overlay(ctx, ctx->split_drag_node)) {
                    egui__splitter_drag_move(ctx, x, y);
                    return;
                }
                egui__cancel_active_drags(ctx);
                return;
            }
#endif
            if (ctx->sb_drag_node != EGUI_NULL_IDX) {
                if (egui__node_alive(ctx, ctx->sb_drag_node) &&
                    !(ctx->nodes[ctx->sb_drag_node].state & ST_DISABLED) &&
                    !egui__ancestor_hidden_in_overlay(ctx, ctx->sb_drag_node)) {
                    egui__scrollbar_apply_pos(ctx, ctx->sb_drag_node, ctx->sb_drag_axis,
                                              ctx->sb_drag_axis ? x : y, ctx->sb_drag_offset);
                    return;
                }
                egui__cancel_active_drags(ctx);
                return;
            }
#if EGUI_USE_PAGEVIEW
            if (ctx->pv_drag_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pv_drag_node) &&
                !(ctx->nodes[ctx->pv_drag_node].state & ST_DISABLED) &&
                !egui__ancestor_hidden_in_overlay(ctx, ctx->pv_drag_node)) {
                if (egui__pageview_drag_move(ctx, ctx->pv_drag_node, x, y)) {
                    ctx->touch_node = EGUI_NULL_IDX;
                    if (ctx->pressed_node != EGUI_NULL_IDX &&
                        egui__node_alive(ctx, ctx->pressed_node)) {
                        egui__set_node_state_bit(ctx, ctx->pressed_node, ST_PRESSED, false);
                    }
                    ctx->pressed_node = EGUI_NULL_IDX;
                    return;
                }
            }
#endif
            if (ctx->touch_node != EGUI_NULL_IDX &&
                (!egui__node_alive(ctx, ctx->touch_node) ||
                 (ctx->nodes[ctx->touch_node].state & ST_DISABLED) ||
                 egui__ancestor_hidden_in_overlay(ctx, ctx->touch_node))) {
                egui__cancel_active_drags(ctx);
                return;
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
#if EGUI_USE_ARC_LED
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, ctx->touch_node, x, y);
                return;
            }
#endif
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_INPUT) {
                if (ctx->click_count <= 1u) {
                    GuiInputSlot *slot = egui__get_input_slot(ctx, ctx->touch_node);
                    if (slot) {
                        const GuiNode *in = &ctx->nodes[ctx->touch_node];
                        CssComputed st;
                        egui_resolve_style(ctx, in, &st);
                        int16_t inset = (int16_t)(st.pad_x + st.border_w);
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
#if EGUI_USE_COMBOBOX
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_COMBOBOX) {
                egui__combobox_touch_drag(ctx, ctx->touch_node, x);
                return;
            }
#endif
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
#if EGUI_USE_CUSTOM_WIDGETS
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_CUSTOM) {
                if (egui__custom_touch(ctx, ctx->touch_node, x, y, EGUI_TOUCH_DRAG)) {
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
#if EGUI_USE_ROLLER
            if (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ROLLER) {
                egui__roller_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
#endif
            GuiIdx want =
                (ctx->touch_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->touch_node) &&
                 !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) && hit == ctx->touch_node)
                    ? ctx->touch_node
                    : EGUI_NULL_IDX;
            if (ctx->pressed_node != want) {
                if (ctx->pressed_node != EGUI_NULL_IDX &&
                    egui__node_alive(ctx, ctx->pressed_node)) {
                    egui__set_node_state_bit(ctx, ctx->pressed_node, ST_PRESSED, false);
                }
                ctx->pressed_node = want;
                if (want != EGUI_NULL_IDX) {
                    egui__set_node_state_bit(ctx, want, ST_PRESSED, true);
                }
            }
        }
        return;
    }

#if EGUI_USE_LIST
    if (ctx->list_resize_node != EGUI_NULL_IDX) {
        GuiIdx old_lr = ctx->list_resize_node;
        ctx->list_resize_node = EGUI_NULL_IDX;
        ctx->list_resize_col = -1;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (egui__node_alive(ctx, old_lr)) egui_invalidate_node(ctx, old_lr);
        return;
    }
#endif
#if EGUI_USE_SPLITTER
    if (ctx->split_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sp = ctx->split_drag_node;
        ctx->split_drag_node = EGUI_NULL_IDX;
        ctx->split_drag_offset = 0;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (egui__node_alive(ctx, old_sp)) egui_invalidate_node(ctx, old_sp);
        return;
    }
#endif
    if (ctx->sb_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sb = ctx->sb_drag_node;
        ctx->sb_drag_node = EGUI_NULL_IDX;
        ctx->sb_drag_axis = 0u;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (egui__node_alive(ctx, old_sb)) egui_invalidate_node(ctx, old_sb);
        return;
    }
#if EGUI_USE_PAGEVIEW
    if (ctx->pv_drag_node != EGUI_NULL_IDX) {
        GuiIdx pv = ctx->pv_drag_node;
        ctx->pv_drag_node = EGUI_NULL_IDX;
        if (egui__node_alive(ctx, pv) && egui__pageview_drag_end(ctx, pv)) {
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->touch_active = false;
            if (ctx->pressed_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->pressed_node)) {
                egui__set_node_state_bit(ctx, ctx->pressed_node, ST_PRESSED, false);
            }
            ctx->pressed_node = EGUI_NULL_IDX;
            return;
        }
    }
#endif
    GuiIdx target = ctx->touch_node;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    ctx->spin_press_part = 0;
    if (ctx->pressed_node != EGUI_NULL_IDX) {
        GuiIdx p = ctx->pressed_node;
        ctx->pressed_node = EGUI_NULL_IDX;
        if (egui__node_alive(ctx, p)) {
            egui__set_node_state_bit(ctx, p, ST_PRESSED, false);
        }
    }
    if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        !egui__ancestor_hidden_in_overlay(ctx, target) && ctx->nodes[target].tag == TAG_KEYBOARD) {
#if EGUI_USE_KEYBOARD
        egui__keyboard_touch_up(ctx, target, x, y, hit == target);
#endif
        if (hit == target && egui__node_alive(ctx, target) && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
#if EGUI_USE_ROLLER
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
               !(ctx->nodes[target].state & ST_DISABLED) &&
               !egui__ancestor_hidden_in_overlay(ctx, target) &&
               ctx->nodes[target].tag == TAG_ROLLER) {
        egui__roller_touch_up(ctx, target, x, y, hit == target);
        if (hit == target && egui__node_alive(ctx, target) && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
#endif
#if EGUI_USE_PICKERS
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
               !(ctx->nodes[target].state & ST_DISABLED) &&
               !egui__ancestor_hidden_in_overlay(ctx, target) &&
               ctx->nodes[target].tag == TAG_COLORPICKER) {
        egui__colorpicker_touch_up(ctx, target);
        if (hit == target && egui__node_alive(ctx, target) && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
               !(ctx->nodes[target].state & ST_DISABLED) &&
               !egui__ancestor_hidden_in_overlay(ctx, target) &&
               ctx->nodes[target].tag == TAG_CUSTOM) {
        bool consumed = egui__custom_touch(ctx, target, x, y, EGUI_TOUCH_UP);
        if (!consumed && hit == target && egui__node_alive(ctx, target) &&
            ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
#endif
    } else if (target != EGUI_NULL_IDX && egui__node_alive(ctx, target) &&
               !(ctx->nodes[target].state & ST_DISABLED) &&
               !egui__ancestor_hidden_in_overlay(ctx, target) && hit == target) {
        const EguiWidgetOps *ops = egui__widget_ops(ctx->nodes[target].tag);
        bool fire_user = true;
        if (ops && ops->on_click) {
            fire_user = ops->on_click(ctx, target, x, y);
        } else {
            egui__activate_toggle_or_radio(ctx, target);
        }
        if (fire_user && egui__node_alive(ctx, target) && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    }
}

/**
 * Return the consecutive multi-click count detected on the latest press (`1` single, `2` double,
 * `3` triple click).
 * @param ctx  Context.
 * @return     Click streak count, or `0` if `ctx` is NULL.
 */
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
