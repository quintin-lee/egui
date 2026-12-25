/*
 * egui_input_pointer.c - Desktop pointer hover tracking, cursor selection,
 *                        and zero-malloc drag-and-drop (DnD) state machine.
 */
#include "core/egui_internal.h"

/** Reset all drag-and-drop runtime state fields (preserves registered `on_dnd` handler). */
static void dnd_reset(GuiCtx *ctx)
{
    ctx->dnd.active = false;
    ctx->dnd.pending = false;
    ctx->dnd.accepted = false;
    ctx->dnd.source = EGUI_NULL_IDX;
    ctx->dnd.target = EGUI_NULL_IDX;
    ctx->dnd.payload_id = 0u;
    ctx->dnd.payload_ptr = (void *)0;
    ctx->dnd.label[0] = '\0';
}

/** Invalidate the full viewport so drag ghost badges / drop highlights repaint cleanly. */
static void dnd_invalidate_all(GuiCtx *ctx)
{
    if (!ctx || ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) return;
    egui_invalidate(ctx, (GuiRect){ 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                    (int16_t)(ctx->hal.screen_h - 1) });
}

/**
 * Register the global drag-and-drop lifecycle callback (`EGUI_DND_START`/`MOVE`/`DROP`/`CANCEL`).
 * @param ctx     Context.
 * @param on_dnd  Callback pointer, or NULL to clear.
 */
void egui_dnd_set_handler(GuiCtx *ctx, GuiDndFn on_dnd)
{
    if (ctx) ctx->dnd.on_dnd = on_dnd;
}

/**
 * Initiate or arm a drag-and-drop session from `source`.
 * When `immediate` is true, enters active drag at once and fires `EGUI_DND_START` + initial
 * `EGUI_DND_MOVE`; otherwise stays pending until pointer motion crosses `EGUI_DND_THRESHOLD`.
 * @param ctx          Context.
 * @param source       Dragging source node index (must be alive).
 * @param payload_id   Application-defined payload type/item ID.
 * @param payload_ptr  Opaque application payload pointer.
 * @param label        Optional drag badge label copied into fixed `dnd.label` buffer.
 * @param immediate    true to start immediately, false to wait for drag threshold.
 * @return             true on success; false if `ctx` or `source` is invalid.
 */
bool egui_dnd_begin(GuiCtx *ctx, GuiIdx source, uint32_t payload_id, void *payload_ptr,
                    const char *label, bool immediate)
{
    if (!ctx || !egui__node_alive(ctx, source)) return false;
    if (ctx->dnd.active) {
        egui_dnd_cancel(ctx);
        if (!egui__node_alive(ctx, source)) return false;
    }

    ctx->dnd.source = source;
    ctx->dnd.target = EGUI_NULL_IDX;
    ctx->dnd.accepted = false;
    ctx->dnd.start_x = ctx->pointer_x;
    ctx->dnd.start_y = ctx->pointer_y;
    ctx->dnd.cur_x = ctx->pointer_x;
    ctx->dnd.cur_y = ctx->pointer_y;
    ctx->dnd.payload_id = payload_id;
    ctx->dnd.payload_ptr = payload_ptr;
    uint16_t pos = 0u;
    if (label) {
        while (pos + 1u < (uint16_t)EGUI_DND_LABEL_CAP && label[pos] != '\0') {
            ctx->dnd.label[pos] = label[pos];
            pos++;
        }
    }
    ctx->dnd.label[pos] = '\0';

    if (immediate) {
        egui__cancel_active_drags(ctx);
        ctx->dnd.active = true;
        ctx->dnd.pending = false;
        if (ctx->dnd.on_dnd) {
            (void)ctx->dnd.on_dnd(source, EGUI_NULL_IDX, EGUI_DND_START,
                                  ctx->dnd.cur_x, ctx->dnd.cur_y,
                                  payload_id, payload_ptr, ctx->user_data);
            if (ctx->dnd.active && ctx->dnd.on_dnd) {
                GuiIdx tgt = egui_hit_test(ctx, ctx->dnd.cur_x, ctx->dnd.cur_y);
                ctx->dnd.target = tgt;
                ctx->dnd.accepted = ctx->dnd.on_dnd(source, tgt, EGUI_DND_MOVE,
                                                    ctx->dnd.cur_x, ctx->dnd.cur_y,
                                                    payload_id, payload_ptr, ctx->user_data);
            }
        }
        dnd_invalidate_all(ctx);
    } else {
        ctx->dnd.pending = true;
        ctx->dnd.active = false;
    }
    return true;
}

/**
 * Cancel any active or pending drag-and-drop operation, resetting state before dispatching
 * `EGUI_DND_CANCEL` so callbacks never observe stale DnD state.
 * @param ctx  Context.
 */
void egui_dnd_cancel(GuiCtx *ctx)
{
    if (!ctx) return;
    if (ctx->dnd.active) {
        GuiIdx src = ctx->dnd.source;
        GuiIdx tgt = ctx->dnd.target;
        int16_t x = ctx->dnd.cur_x;
        int16_t y = ctx->dnd.cur_y;
        uint32_t pid = ctx->dnd.payload_id;
        void *pptr = ctx->dnd.payload_ptr;
        GuiDndFn cb = ctx->dnd.on_dnd;
        dnd_reset(ctx);
        dnd_invalidate_all(ctx);
        if (cb) (void)cb(src, tgt, EGUI_DND_CANCEL, x, y, pid, pptr, ctx->user_data);
    } else if (ctx->dnd.pending) {
        dnd_reset(ctx);
    }
}

/**
 * Clean up DnD state when node `idx` is removed; queues a deferred `EGUI_DND_CANCEL`
 * callback on `def` if the freed node was the active drag source.
 * @param ctx  Context.
 * @param idx  Node being freed.
 * @param def  Deferred callback collector invoked after tree mutations finish.
 */
void egui__dnd_on_node_free(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def)
{
    if (!ctx) return;
    if (ctx->dnd.source == idx) {
        if (ctx->dnd.active) {
            if (def && ctx->dnd.on_dnd) {
                def->has_dnd_cancel = true;
                def->dnd_src = ctx->dnd.source;
                def->dnd_tgt = ctx->dnd.target;
                def->dnd_x = ctx->dnd.cur_x;
                def->dnd_y = ctx->dnd.cur_y;
                def->dnd_pid = ctx->dnd.payload_id;
                def->dnd_pptr = ctx->dnd.payload_ptr;
                def->dnd_cb = ctx->dnd.on_dnd;
            }
            dnd_reset(ctx);
            dnd_invalidate_all(ctx);
        } else if (ctx->dnd.pending) {
            dnd_reset(ctx);
        }
    } else if (ctx->dnd.target == idx) {
        ctx->dnd.target = EGUI_NULL_IDX;
        ctx->dnd.accepted = false;
    }
}

/** Return true if a drag-and-drop gesture is actively underway from a live source node. */
bool egui_dnd_is_active(const GuiCtx *ctx)
{
    return ctx && ctx->dnd.active && egui__node_alive(ctx, ctx->dnd.source);
}

/** Return the source node index of the active DnD session, or `EGUI_NULL_IDX`. */
GuiIdx egui_dnd_source(const GuiCtx *ctx)
{
    return egui_dnd_is_active(ctx) ? ctx->dnd.source : EGUI_NULL_IDX;
}

/** Return the current hovered drop-target node index, or `EGUI_NULL_IDX`. */
GuiIdx egui_dnd_target(const GuiCtx *ctx)
{
    return egui_dnd_is_active(ctx) ? ctx->dnd.target : EGUI_NULL_IDX;
}

/** Return the application `payload_id` of the active DnD session, or `0`. */
uint32_t egui_dnd_payload_id(const GuiCtx *ctx)
{
    return egui_dnd_is_active(ctx) ? ctx->dnd.payload_id : 0u;
}

/** Return the opaque `payload_ptr` of the active DnD session, or `NULL`. */
void *egui_dnd_payload_ptr(const GuiCtx *ctx)
{
    return egui_dnd_is_active(ctx) ? ctx->dnd.payload_ptr : (void *)0;
}

/**
 * Process desktop pointer hover movement at screen coordinates `(x, y)`.
 * Routes active drags (DnD, active overlays/menus, list dividers, splitters, scrollbars)
 * before hit-testing widgets to update `ST_HOVERED`, widget sub-hover state, tooltips, and cursor.
 * @param ctx   Context.
 * @param x, y  Screen pixel coordinates.
 */
void egui_input_pointer_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (!ctx || ctx->root == EGUI_NULL_IDX) return;
    ctx->pointer_x = x;
    ctx->pointer_y = y;
    if (ctx->dnd.active) {
        GuiIdx tgt = egui_hit_test(ctx, x, y);
        GuiDndFn cb = ctx->dnd.on_dnd;
        GuiIdx src = ctx->dnd.source;
        uint32_t pid = ctx->dnd.payload_id;
        void *pptr = ctx->dnd.payload_ptr;
        ctx->dnd.cur_x = x;
        ctx->dnd.cur_y = y;
        ctx->dnd.target = tgt;
        bool acc = cb ? cb(src, tgt, EGUI_DND_MOVE, x, y, pid, pptr, ctx->user_data) : false;
        if (ctx->dnd.active) ctx->dnd.accepted = acc;
        dnd_invalidate_all(ctx);
        return;
    }
    if (egui__msgbox_move(ctx, x, y)) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_move(ctx, x, y)) return;
#endif
#if EGUI_USE_MENU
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
#if EGUI_USE_SPLITTER
        egui__set_split_hover(ctx, EGUI_NULL_IDX);
#endif
        egui__set_hover(ctx, EGUI_NULL_IDX);
        return;
    }
#endif
#if EGUI_USE_OVERLAYS
    if (egui__autocomplete_move(ctx, x, y)) {
        egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
#if EGUI_USE_SPLITTER
        egui__set_split_hover(ctx, EGUI_NULL_IDX);
#endif
        egui__set_hover(ctx, EGUI_NULL_IDX);
        return;
    }
#endif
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
#if EGUI_USE_COMBOBOX
    if (egui__combobox_popup_move(ctx, x, y)) {
        egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
#if EGUI_USE_SPLITTER
        egui__set_split_hover(ctx, EGUI_NULL_IDX);
#endif
        egui__set_hover(ctx, ctx->open_combo);
        return;
    }
#endif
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
#if EGUI_USE_SPLITTER
            egui__set_split_hover(ctx, EGUI_NULL_IDX);
#endif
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
#if EGUI_USE_SPLITTER
    GuiIdx sp_h = (sb_h == EGUI_NULL_IDX) ? egui__splitter_hit_sash(ctx, leaf_hit, x, y) : EGUI_NULL_IDX;
#endif
    GuiIdx hit = egui__pressable_from(ctx, leaf_hit);
    egui__set_hover(ctx, hit);
#if EGUI_USE_SPLITTER
    egui__set_split_hover(ctx, sp_h);
#endif
    if (hit != EGUI_NULL_IDX) {
        const EguiWidgetOps *ops = egui__widget_ops(ctx->nodes[hit].tag);
        if (ops && ops->on_hover) ops->on_hover(ctx, hit, x, y);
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
    if (!ctx) return;
    egui__hide_active_tooltip(ctx);
    egui__set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
#if EGUI_USE_SPLITTER
    egui__set_split_hover(ctx, EGUI_NULL_IDX);
#endif
#if EGUI_USE_LIST
    ctx->list_hover_div = -1;
#endif
    if (ctx->open_select != EGUI_NULL_IDX && ctx->select_hover_item != -1 &&
        egui__node_alive(ctx, ctx->open_select)) {
        GuiRect pr;
        int16_t ih = 0;
        ctx->select_hover_item = -1;
        if (egui_select_popup_rect(ctx, ctx->open_select, &pr, &ih)) {
            egui_invalidate(ctx, pr);
        }
    }
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) {
        uint8_t depth = egui_menu_depth(ctx);
        for (uint8_t lv = 0u; lv < depth; lv++) {
            int16_t *hp = egui__menu_level_hover_ptr(ctx, lv);
            GuiRect mr;
            if (hp && *hp != -1) {
                *hp = -1;
                if (egui_menu_level_rect(ctx, lv, &mr)) egui_invalidate(ctx, mr);
            }
        }
    }
#endif
#if EGUI_USE_COMBOBOX
    if (egui__combobox_has_popup(ctx)) {
        (void)egui__combobox_popup_move(ctx, -32768, -32768);
    }
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) (void)egui__autocomplete_move(ctx, -32768, -32768);
    if (egui_cmdpalette_is_open(ctx)) (void)egui__cmdpalette_move(ctx, -32768, -32768);
#endif
    if (egui_msgbox_is_open(ctx)) (void)egui__msgbox_move(ctx, -32768, -32768);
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
    if (!ctx) return EGUI_CURSOR_DEFAULT;
    if (egui_dnd_is_active(ctx)) {
        return ctx->dnd.accepted ? EGUI_CURSOR_POINTER : EGUI_CURSOR_NOT_ALLOWED;
    }
#if EGUI_USE_OVERLAYS
    if (egui_cmdpalette_is_open(ctx)) return egui__cmdpalette_cursor(ctx);
    if (egui_autocomplete_is_open(ctx)) {
        GuiCursor ac_cur = egui__autocomplete_cursor(ctx);
        if (ac_cur != EGUI_CURSOR_DEFAULT) return ac_cur;
    }
#endif
#if EGUI_USE_LIST
    if (ctx->list_resize_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->list_resize_node)) {
        return EGUI_CURSOR_RESIZE_H;
    }
#endif
#if EGUI_USE_SPLITTER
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
#endif
    if (!egui__node_alive(ctx, ctx->hovered_node)) {
        if (ctx->root != EGUI_NULL_IDX && ctx->pointer_x >= 0 && ctx->pointer_y >= 0) {
            GuiIdx leaf = egui_hit_test((GuiCtx *)ctx, ctx->pointer_x, ctx->pointer_y);
            for (GuiIdx cur = leaf; cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur);
                 cur = ctx->nodes[cur].parent) {
                const GuiNode *dn = &ctx->nodes[cur];
                if ((dn->state & ST_DISABLED) != 0u) {
                    CssComputed dst;
                    egui_resolve_style(ctx, dn, &dst);
                    if (dst.cursor == EGUI_CURSOR_NOT_ALLOWED) return EGUI_CURSOR_NOT_ALLOWED;
                    break;
                }
                if (dn->tag == TAG_MODAL || dn->tag == TAG_POPOVER || dn->tag == TAG_DRAWER) break;
            }
        }
        return EGUI_CURSOR_DEFAULT;
    }
    const GuiNode *n = &ctx->nodes[ctx->hovered_node];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (n->state & ST_DISABLED) {
        return (st.cursor == EGUI_CURSOR_NOT_ALLOWED) ? EGUI_CURSOR_NOT_ALLOWED
                                                      : EGUI_CURSOR_DEFAULT;
    }
#if EGUI_USE_LIST
    if (n->tag == TAG_LIST && ctx->list_hover_div >= 0) return EGUI_CURSOR_RESIZE_H;
#endif
    if (st.cursor != EGUI_CURSOR_DEFAULT) return (GuiCursor)st.cursor;
    const EguiWidgetOps *ops = egui__widget_ops(n->tag);
    if (ops && ops->get_cursor) return ops->get_cursor(ctx, ctx->hovered_node);
    if ((ops && ops->interactive) || n->on_click) return EGUI_CURSOR_POINTER;
    return EGUI_CURSOR_DEFAULT;
}


