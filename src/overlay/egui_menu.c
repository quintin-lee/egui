/*
 * egui_menu.c - modal dialogs, cascading menus, and menubar controller.
 */
#include "core/egui_internal.h"

#if EGUI_USE_MENU

/** Find mutable `GuiMenubarSlot` bound to live node `idx`, or NULL. */
GuiMenubarSlot *egui__menubar_find_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiMenubarSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) return &ctx->menubars[i];
    }
    return (GuiMenubarSlot *)0;
}

/** Find read-only `GuiMenubarSlot` bound to live node `idx`, or NULL. */
const GuiMenubarSlot *egui__menubar_find_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiMenubarSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) return &ctx->menubars[i];
    }
    return (const GuiMenubarSlot *)0;
}


/** Return pixel row height for a menu entry (`9` px for separators, `EGUI_LAYOUT_ROW_H` else). */
static int16_t menu_item_h(const GuiMenuItem *it)
{
    if (it->flags & EGUI_MENU_SEPARATOR) return 9;
    return EGUI_LAYOUT_ROW_H;
}

/**
 * @return true if the menu item can be activated (not disabled and
 *         not a separator).
 */
bool egui__menu_item_interactive(const GuiMenuItem *it)
{
    return (it->flags & (EGUI_MENU_DISABLED | EGUI_MENU_SEPARATOR)) == 0u;
}

/** Return the `GuiMenuItem` array for open cascading menu level `lv` (`0` = root popup). */
const GuiMenuItem *egui__menu_level_items(const GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return (const GuiMenuItem *)0;
    return (lv == 0u) ? ctx->menu.items : ctx->menu.sub[lv - 1u].items;
}

/**
 * Return the item count for menu level @p lv.  @return 0 if the
 * menu is closed or the level is out of range.
 */
uint16_t egui__menu_level_count(const GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return 0u;
    return (lv == 0u) ? ctx->menu.count : ctx->menu.sub[lv - 1u].count;
}

/** Return pointer to the hovered item index slot for open menu level `lv`. */
int16_t *egui__menu_level_hover_ptr(GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return (int16_t *)0;
    return (lv == 0u) ? &ctx->menu.hover_item : &ctx->menu.sub[lv - 1u].hover_item;
}

/** Return pointer to the first-visible scroll index slot for open menu level `lv`. */
uint16_t *egui__menu_level_scroll_ptr(GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return (uint16_t *)0;
    return (lv == 0u) ? &ctx->menu.scroll_item : &ctx->menu.sub[lv - 1u].scroll_item;
}

/**
 * Compute maximum top item index `max_sc` such that items `[max_sc..cnt)` fit within `inner_h`,
 * accounting for mixed heights of normal rows vs separators.
 */
static uint16_t menu_max_scroll(const GuiMenuItem *items, uint16_t cnt, int32_t inner_h)
{
    if (!items || cnt == 0u || inner_h <= 0) return 0u;
    int32_t sum = 0;
    uint16_t sc = cnt;
    while (sc > 0u) {
        int16_t ih = menu_item_h(&items[sc - 1u]);
        if (sum + ih > inner_h && sc < cnt) break;
        sum += ih;
        sc--;
    }
    return sc;
}

/** Adjust scroll index on menu level `lv` so `item_idx` sits cleanly inside the popup viewport. */
void egui__menu_ensure_visible(GuiCtx *ctx, uint8_t lv, uint16_t item_idx)
{
    const GuiMenuItem *items = egui__menu_level_items(ctx, lv);
    uint16_t cnt = egui__menu_level_count(ctx, lv);
    uint16_t *sp = egui__menu_level_scroll_ptr(ctx, lv);
    GuiRect mr;
    if (!items || cnt == 0u || !sp || item_idx >= cnt ||
        !egui_menu_level_rect(ctx, lv, &mr)) {
        return;
    }
    int32_t inner_h = (int32_t)mr.y2 - mr.y1 + 1 - 8;
    if (inner_h <= 0) return;
    uint16_t max_sc = menu_max_scroll(items, cnt, inner_h);
    if (*sp > max_sc) *sp = max_sc;
    if (item_idx < *sp) {
        *sp = item_idx;
        return;
    }
    while (*sp < max_sc) {
        int32_t sum = 0;
        bool fits = false;
        for (uint16_t i = *sp; i <= item_idx && i < cnt; i++) {
            sum += menu_item_h(&items[i]);
        }
        if (sum <= inner_h) fits = true;
        if (fits) break;
        *sp = (uint16_t)(*sp + 1u);
    }
}

/** Scroll whichever open cascading menu level contains `(x, y)` vertically by 1 entry. */
bool egui__menu_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy)
{
    if (!egui_menu_is_open(ctx)) return false;
    if (dy == 0) return true;
    uint8_t depth = egui_menu_depth(ctx);
    for (int16_t lv = (int16_t)depth - 1; lv >= 0; lv--) {
        GuiRect mr;
        if (!egui_menu_level_rect(ctx, (uint8_t)lv, &mr) || !egui__pt_in_rect(mr, x, y)) continue;
        const GuiMenuItem *items = egui__menu_level_items(ctx, (uint8_t)lv);
        uint16_t cnt = egui__menu_level_count(ctx, (uint8_t)lv);
        uint16_t *sp = egui__menu_level_scroll_ptr(ctx, (uint8_t)lv);
        if (!items || cnt == 0u || !sp) return true;
        int32_t inner_h = (int32_t)mr.y2 - mr.y1 + 1 - 8;
        uint16_t max_sc = menu_max_scroll(items, cnt, inner_h);
        if (max_sc == 0u) return true;
        int32_t next = (int32_t)(*sp) + ((dy > 0) ? 1 : -1);
        if (next < 0) next = 0;
        if (next > (int32_t)max_sc) next = (int32_t)max_sc;
        if ((uint16_t)next != *sp) {
            *sp = (uint16_t)next;
            if ((uint8_t)(lv + 1) < ctx->menu.depth) {
                egui__menu_close_from(ctx, (uint8_t)(lv + 1));
            }
            egui_invalidate(ctx, mr);
        }
        return true;
    }
    return true;
}

/**
 * Find the interactive menu item at a given screen y within the
 * rect for level @p lv.
 */
int16_t egui__menu_item_at_level(const GuiCtx *ctx, uint8_t lv, GuiRect mr, int16_t y)
{
    const GuiMenuItem *items = egui__menu_level_items(ctx, lv);
    uint16_t cnt = egui__menu_level_count(ctx, lv);
    if (!items || cnt == 0u) return -1;
    uint16_t sc = (lv == 0u) ? ctx->menu.scroll_item : ctx->menu.sub[lv - 1u].scroll_item;
    if (sc >= cnt) sc = 0u;
    int16_t cy = (int16_t)(mr.y1 + 4);
    int16_t y_lim = (int16_t)(mr.y2 - 3);
    for (uint16_t i = sc; i < cnt; i++) {
        int16_t ih = menu_item_h(&items[i]);
        if ((int32_t)cy + ih - 1 > y_lim) break;
        if (y >= cy && y < cy + ih && y <= y_lim) {
            return egui__menu_item_interactive(&items[i]) ? (int16_t)i : -1;
        }
        cy = (int16_t)(cy + ih);
    }
    return -1;
}

/**
 * Compute pixel Y offset of item `idx` relative to menu box top (`4px` inset + item heights
 * starting from `scroll_item`).
 */
static int16_t menu_item_y_offset(const GuiMenuItem *items, uint16_t count,
                                  uint16_t scroll_item, uint16_t idx)
{
    int32_t off = 4;
    if (scroll_item >= count) scroll_item = 0u;
    for (uint16_t i = scroll_item; i < idx && i < count; i++) {
        off += menu_item_h(&items[i]);
    }
    return (int16_t)off;
}

/**
 * Advance hovered item on menu level `lv` in direction `dir` (`+1` or `-1`), wrapping around
 * and skipping separators and disabled items.
 */
void egui__menu_step_hover_level(GuiCtx *ctx, uint8_t lv, int32_t dir)
{
    const GuiMenuItem *items = egui__menu_level_items(ctx, lv);
    uint16_t cnt = egui__menu_level_count(ctx, lv);
    int16_t *hp = egui__menu_level_hover_ptr(ctx, lv);
    if (!items || cnt == 0u || !hp) return;
    int32_t cur = *hp;
    if (cur < 0 || cur >= (int32_t)cnt) cur = (dir > 0) ? -1 : (int32_t)cnt;
    for (uint16_t tries = 0u; tries < cnt; tries++) {
        cur = (cur + dir + (int32_t)cnt) % (int32_t)cnt;
        if (egui__menu_item_interactive(&items[cur])) {
            uint16_t *sp = egui__menu_level_scroll_ptr(ctx, lv);
            uint16_t old_sc = sp ? *sp : 0u;
            egui__menu_ensure_visible(ctx, lv, (uint16_t)cur);
            if (*hp != (int16_t)cur || (sp && *sp != old_sc)) {
                *hp = (int16_t)cur;
                GuiRect mr;
                if (egui_menu_level_rect(ctx, lv, &mr)) egui_invalidate(ctx, mr);
            }
            return;
        }
    }
}

/**
 * Close all menu levels from @p from_lv upward, invalidating each
 * closed level's rect.
 *
 * @param ctx      Context.
 * @param from_lv  Level to start closing from (levels above are kept).
 */
void egui__menu_close_from(GuiCtx *ctx, uint8_t from_lv)
{
    if (!egui_menu_is_open(ctx) || from_lv >= ctx->menu.depth) return;
    if (from_lv == 0u) {
        egui_menu_close(ctx);
        return;
    }
    for (uint8_t lv = (uint8_t)(ctx->menu.depth - 1u); lv >= from_lv; lv--) {
        GuiRect mr;
        if (egui_menu_level_rect(ctx, lv, &mr)) egui_invalidate(ctx, mr);
        ctx->menu.sub[lv - 1u].items = (const GuiMenuItem *)0;
        ctx->menu.sub[lv - 1u].count = 0u;
        ctx->menu.sub[lv - 1u].x = 0;
        ctx->menu.sub[lv - 1u].y = 0;
        ctx->menu.sub[lv - 1u].hover_item = -1;
        ctx->menu.sub[lv - 1u].parent_item = 0u;
        ctx->menu.sub[lv - 1u].scroll_item = 0u;
    }
    ctx->menu.depth = from_lv;
}

/**
 * Open the submenu of item @p item_idx at level @p parent_lv.
 * The submenu appears to the right of the parent item, or to the
 * left if there is not enough horizontal space.  If a deeper
 * submenu was already open it is closed first.
 *
 * @param ctx        Context.
 * @param parent_lv  Level of the parent item.
 * @param item_idx   Index of the item whose submenu opens.
 * Side effects: updates ctx->menu.sub[]; invalidates the new
 *   submenu rect.
 */
void egui__menu_open_sub(GuiCtx *ctx, uint8_t parent_lv, uint16_t item_idx)
{
    if (!egui_menu_is_open(ctx) || (uint8_t)(parent_lv + 1u) >= EGUI_MENU_MAX_DEPTH) return;
    const GuiMenuItem *items = egui__menu_level_items(ctx, parent_lv);
    uint16_t cnt = egui__menu_level_count(ctx, parent_lv);
    if (!items || item_idx >= cnt) return;
    const GuiMenuItem *it = &items[item_idx];
    if (!egui__menu_item_interactive(it) || !it->submenu || it->submenu_count == 0u) return;

    if (ctx->menu.depth > (uint8_t)(parent_lv + 1u) &&
        ctx->menu.sub[parent_lv].parent_item == item_idx &&
        ctx->menu.sub[parent_lv].items == it->submenu) {
        return;
    }
    if (ctx->menu.depth > (uint8_t)(parent_lv + 1u)) {
        egui__menu_close_from(ctx, (uint8_t)(parent_lv + 1u));
    }
    GuiRect pr;
    if (!egui_menu_level_rect(ctx, parent_lv, &pr)) return;
    uint16_t parent_sc = (parent_lv == 0u) ? ctx->menu.scroll_item
                                           : ctx->menu.sub[parent_lv - 1u].scroll_item;
    int16_t sy = (int16_t)(pr.y1 + menu_item_y_offset(items, cnt, parent_sc, item_idx) - 4);
    GuiMenuLevel *sub = &ctx->menu.sub[parent_lv];
    sub->items = it->submenu;
    sub->count = it->submenu_count;
    sub->x = (int16_t)(pr.x2 - 2);
    sub->y = sy;
    sub->hover_item = -1;
    sub->parent_item = item_idx;
    sub->scroll_item = 0u;
    ctx->menu.depth = (uint8_t)(parent_lv + 2u);
    GuiRect sr;
    if (egui_menu_level_rect(ctx, (uint8_t)(parent_lv + 1u), &sr)) egui_invalidate(ctx, sr);
}

/**
 * Activate a menu item: if it has a submenu, open it; otherwise
 * close the menu and fire the appropriate callback (menubar
 * on_select, or the generic on_select_path / on_select).
 *
 * @param ctx       Context.
 * @param lv        Level of the picked item.
 * @param item_idx  Index of the picked item.
 * Side effects: closes the menu; fires callbacks.
 */
void egui__menu_dispatch_pick(GuiCtx *ctx, uint8_t lv, uint16_t item_idx)
{
    const GuiMenuItem *items = egui__menu_level_items(ctx, lv);
    uint16_t cnt = egui__menu_level_count(ctx, lv);
    if (!items || item_idx >= cnt || !egui__menu_item_interactive(&items[item_idx])) return;
    const GuiMenuItem *it = &items[item_idx];
    if (it->submenu && it->submenu_count > 0u && (uint8_t)(lv + 1u) < EGUI_MENU_MAX_DEPTH) {
        egui__menu_open_sub(ctx, lv, item_idx);
        return;
    }

    uint16_t path[EGUI_MENU_MAX_DEPTH];
    uint8_t depth = (uint8_t)(lv + 1u);
    for (uint8_t k = 0u; k < lv; k++) path[k] = ctx->menu.sub[k].parent_item;
    path[lv] = item_idx;

    GuiIdx owner_bar = ctx->menu.owner_menubar;
    int16_t owner_idx = ctx->menu.owner_bar_idx;
    GuiMenubarSelectFn mb_cb = (GuiMenubarSelectFn)0;
    if (owner_bar != EGUI_NULL_IDX) {
        const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, owner_bar);
        if (mb) mb_cb = mb->on_select;
    }
    void (*on_sel)(uint16_t, void *) = ctx->menu.on_select;
    void (*on_path)(const uint16_t *, uint8_t, void *) = ctx->menu.on_select_path;

    egui_menu_close(ctx);

    if (mb_cb && owner_idx >= 0) {
        mb_cb(owner_bar, (uint16_t)owner_idx, path, depth, ctx->user_data);
    } else {
        if (on_path) on_path(path, depth, ctx->user_data);
        if (on_sel && depth == 1u) on_sel(path[0], ctx->user_data);
    }
}


/* ------------------------- menu / menubar helpers ------------------------- */
/**
 * Find which menubar item is under (x,y).
 *
 * @param ctx  Context.
 * @param idx  MENUBAR node.
 * @param x    Screen x.
 * @param y    Screen y.
 * @return     Item index (0-based), or -1.
 */
int16_t egui__menubar_hit_item(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, idx);
    if (!mb || !mb->menus || mb->count == 0u) return -1;
    for (uint16_t i = 0u; i < mb->count; i++) {
        GuiRect ir;
        if (egui_menubar_item_rect(ctx, idx, i, &ir) && egui__pt_in_rect(ir, x, y)) {
            return (int16_t)i;
        }
    }
    return -1;
}

/**
 * Open the dropdown menu of menubar item @p item_idx.  The menu
 * appears just below the item.  If the item has no sub-items the
 * menu is closed instead.
 *
 * @param ctx       Context.
 * @param bar_idx   MENUBAR node.
 * @param item_idx  Menubar item to open.
 * Side effects: sets ctx->menu.owner_menubar / owner_bar_idx;
 *   calls egui_menu_open; invalidates the menubar node.
 */
void egui__menu_open_bar_item(GuiCtx *ctx, GuiIdx bar_idx, uint16_t item_idx)
{
    GuiMenubarSlot *mb = egui__menubar_find_slot(ctx, bar_idx);
    if (!mb || !mb->menus || item_idx >= mb->count) return;
    GuiRect ir;
    if (!egui_menubar_item_rect(ctx, bar_idx, item_idx, &ir)) return;
    const GuiMenubarMenu *m = &mb->menus[item_idx];
    if (!m->items || m->count == 0u) {
        egui_menu_close(ctx);
        return;
    }
    egui_menu_open(ctx, ir.x1, (int16_t)(ir.y2 + 2), m->items, m->count,
                   (void (*)(uint16_t, void *))0);
    if (egui_menu_is_open(ctx)) {
        ctx->menu.owner_menubar = bar_idx;
        ctx->menu.owner_bar_idx = (int16_t)item_idx;
        mb->open_idx = (int16_t)item_idx;
        egui_invalidate_node(ctx, bar_idx);
    }
}

#endif /* EGUI_USE_MENU */

/* ------------------------- modal dialog ------------------------- */
/**
 * @return true if a modal dialog is currently open and its node is
 *         alive.
 */
uint8_t egui_modal_depth(const GuiCtx *ctx)
{
    if (!ctx || ctx->modal_depth == 0u) return 0u;
    uint8_t d = ctx->modal_depth;
    if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
    uint8_t cnt = 0u;
    for (uint8_t i = 0u; i < d; i++) {
        GuiIdx m = ctx->modal_stack[i].node;
        if (egui__node_alive(ctx, m) && ctx->nodes[m].tag == TAG_MODAL) cnt++;
    }
    return cnt;
}

/** Return the node index of the topmost live `TAG_MODAL` on the modal stack, or `EGUI_NULL_IDX`. */
GuiIdx egui_modal_top(const GuiCtx *ctx)
{
    if (!ctx || ctx->modal_depth == 0u) return EGUI_NULL_IDX;
    uint8_t d = ctx->modal_depth;
    if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
    for (uint8_t i = d; i > 0u; i--) {
        GuiIdx m = ctx->modal_stack[i - 1u].node;
        if (egui__node_alive(ctx, m) && ctx->nodes[m].tag == TAG_MODAL) return m;
    }
    return EGUI_NULL_IDX;
}

/** Return true if live `TAG_MODAL` node `idx` is currently open anywhere on the modal stack. */
bool egui__modal_contains(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX || ctx->modal_depth == 0u) return false;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_MODAL) return false;
    uint8_t d = ctx->modal_depth;
    if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
    for (uint8_t i = 0u; i < d; i++) {
        if (ctx->modal_stack[i].node == idx) return true;
    }
    return false;
}

/** Return true if at least one modal dialog is currently open. */
bool egui_modal_is_open(const GuiCtx *ctx)
{
    return egui_modal_top(ctx) != EGUI_NULL_IDX;
}

/**
 * Open a modal dialog (pushing onto the nested modal stack).  The modal
 * node must have tag TAG_MODAL.  All open popups are closed; the current
 * focus is saved in the stack frame and the first focusable node inside the
 * top modal receives focus.  If modal_node is already stacked, it is
 * promoted to the top.
 */
void egui_modal_open(GuiCtx *ctx, GuiIdx modal_node, bool dismiss_backdrop,
                     void (*on_close)(GuiIdx modal_node, void *user))
{
    if (!ctx || !egui__node_alive(ctx, modal_node) || ctx->nodes[modal_node].tag != TAG_MODAL) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    egui__clear_hover(ctx);

    uint8_t d = ctx->modal_depth;
    if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
    int16_t existing = -1;
    for (uint8_t i = 0u; i < d; i++) {
        if (ctx->modal_stack[i].node == modal_node) {
            existing = (int16_t)i;
            break;
        }
    }

    if (existing >= 0) {
        GuiModalState frame = ctx->modal_stack[existing];
        frame.dismiss_backdrop = dismiss_backdrop;
        frame.on_close = on_close;
        if ((uint8_t)((uint8_t)existing + 1u) < d) {
            GuiIdx orig_prev = frame.prev_focus;
            ctx->modal_stack[(uint8_t)existing + 1u].prev_focus = orig_prev;
            frame.prev_focus = ctx->focused_node;
            for (uint8_t i = (uint8_t)existing; (uint8_t)(i + 1u) < d; i++) {
                ctx->modal_stack[i] = ctx->modal_stack[i + 1u];
            }
        }
        ctx->modal_stack[d - 1u] = frame;
        ctx->modal_depth = d;
    } else if (d < (uint8_t)EGUI_MODAL_MAX_DEPTH) {
        ctx->modal_stack[d].node = modal_node;
        ctx->modal_stack[d].prev_focus = ctx->focused_node;
        ctx->modal_stack[d].dismiss_backdrop = dismiss_backdrop;
        ctx->modal_stack[d].on_close = on_close;
        ctx->modal_depth = (uint8_t)(d + 1u);
    } else {
        uint8_t top_i = (uint8_t)(EGUI_MODAL_MAX_DEPTH - 1);
        GuiIdx evicted_node = ctx->modal_stack[top_i].node;
        GuiIdx evicted_prev = ctx->modal_stack[top_i].prev_focus;
        void (*evicted_cb)(GuiIdx, void *) = ctx->modal_stack[top_i].on_close;
        ctx->modal_stack[top_i].node = modal_node;
        ctx->modal_stack[top_i].prev_focus = evicted_prev;
        ctx->modal_stack[top_i].dismiss_backdrop = dismiss_backdrop;
        ctx->modal_stack[top_i].on_close = on_close;
        ctx->modal_depth = (uint8_t)EGUI_MODAL_MAX_DEPTH;
        if (evicted_cb && evicted_node != modal_node) evicted_cb(evicted_node, ctx->user_data);
    }

    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx first = egui_focus_next_from(ctx, EGUI_NULL_IDX);
    egui__set_focus(ctx, first);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

/**
 * Close the topmost open modal dialog.  Focus is restored to the node
 * recorded when that modal opened (if still focusable), or the first
 * focusable item in the underlying modal if one remains open.
 */
void egui_modal_close(GuiCtx *ctx)
{
    if (!ctx || ctx->modal_depth == 0u) return;
    uint8_t d = ctx->modal_depth;
    if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
    int16_t top_i = -1;
    for (uint8_t i = d; i > 0u; i--) {
        GuiIdx m = ctx->modal_stack[i - 1u].node;
        if (egui__node_alive(ctx, m) && ctx->nodes[m].tag == TAG_MODAL) {
            top_i = (int16_t)(i - 1u);
            break;
        }
    }
    if (top_i < 0) {
        ctx->modal_depth = 0u;
        return;
    }

    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    egui__clear_hover(ctx);

    GuiIdx closed = ctx->modal_stack[top_i].node;
    GuiIdx prev_f = ctx->modal_stack[top_i].prev_focus;
    void (*cb)(GuiIdx, void *) = ctx->modal_stack[top_i].on_close;
    ctx->modal_stack[top_i].node = EGUI_NULL_IDX;
    ctx->modal_stack[top_i].prev_focus = EGUI_NULL_IDX;
    ctx->modal_stack[top_i].dismiss_backdrop = true;
    ctx->modal_stack[top_i].on_close = (void (*)(GuiIdx, void *))0;
    ctx->modal_depth = (uint8_t)top_i;

    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx restore_f = egui__is_focusable(ctx, prev_f)
                           ? prev_f
                           : (egui_modal_is_open(ctx) ? egui_focus_next_from(ctx, EGUI_NULL_IDX)
                                                      : EGUI_NULL_IDX);
    egui__set_focus(ctx, restore_f);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(closed, ctx->user_data);
}


#if EGUI_USE_MENU
/* ------------------------- context menu & menubar ------------------------- */
/**
 * @return true if a context menu is currently open.
 */
bool egui_menu_is_open(const GuiCtx *ctx)
{
    return ctx && ctx->menu.open && ctx->menu.items && ctx->menu.count > 0u;
}

/**
 * @return the number of open menu levels (0 if closed), clamped to
 *         EGUI_MENU_MAX_DEPTH.
 */
uint8_t egui_menu_depth(const GuiCtx *ctx)
{
    if (!egui_menu_is_open(ctx)) return 0u;
    uint8_t d = ctx->menu.depth;
    if (d == 0u) d = 1u;
    if (d > EGUI_MENU_MAX_DEPTH) d = EGUI_MENU_MAX_DEPTH;
    return d;
}

/**
 * Compute the screen-space bounding rectangle for a menu level.
 * Width is derived from the widest label + shortcut + gutters,
 * clamped to [min_w, cap_w].  Height is the sum of item heights,
 * clamped to the screen.  Submenu levels are positioned to the
 * right of the parent item (or to the left if there is not enough
 * horizontal room).
 *
 * @param ctx       Context.
 * @param items     Menu items array.
 * @param count     Number of items.
 * @param raw_x     Desired left edge (px).
 * @param raw_y     Desired top edge (px).
 * @param has_parent true for submenu levels (positioned relative to
 *                   the parent rect).
 * @param parent_r  Parent level's rect.
 * @param out_rect  Output: computed rect.
 * @return           true on success.
 */
static bool menu_compute_level_rect(const GuiCtx *ctx, const GuiMenuItem *items, uint16_t count,
                                    int16_t raw_x, int16_t raw_y, bool has_parent,
                                    GuiRect parent_r, GuiRect *out_rect)
{
    if (!ctx || !items || count == 0u || !out_rect) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw <= 16 || sh <= 16) return false;

    int16_t max_w = 0;
    int16_t max_sc = 0;
    int32_t total_h = 8;
    bool any_check = false;
    bool any_sub = false;
    for (uint16_t i = 0u; i < count; i++) {
        const GuiMenuItem *it = &items[i];
        total_h += menu_item_h(it);
        if (!(it->flags & EGUI_MENU_SEPARATOR)) {
            if (it->label && it->label[0]) {
                int16_t tw = 0, th = 0;
                egui_measure_text(ctx, it->label, 13, &tw, &th);
                if (tw > max_w) max_w = tw;
            }
            if (it->shortcut && it->shortcut[0]) {
                int16_t sw_px = 0, sh_px = 0;
                egui_measure_text(ctx, it->shortcut, 12, &sw_px, &sh_px);
                if (sw_px > max_sc) max_sc = sw_px;
            }
            if (it->flags & EGUI_MENU_CHECKED) any_check = true;
            if (it->submenu && it->submenu_count > 0u) any_sub = true;
        }
    }
    int16_t min_w = EGUI_DESKTOP ? 120 : 96;
    int16_t cap_w = EGUI_DESKTOP ? 300 : 220;
    int16_t gutter_l = any_check ? 22 : 10;
    int16_t gutter_r = any_sub ? 18 : 10;
    int16_t mid_sc = (max_sc > 0) ? (int16_t)(16 + max_sc) : 0;
    int32_t w32 = 8 + (int32_t)gutter_l + max_w + mid_sc + gutter_r;
    if (w32 < min_w) w32 = min_w;
    if (w32 > cap_w) w32 = cap_w;
    if (w32 > sw - 8) w32 = sw - 8;
    int16_t w = (int16_t)w32;
    int16_t h = (total_h > sh - 8) ? (int16_t)(sh - 8) : (int16_t)total_h;

    int16_t x = raw_x;
    int16_t y = raw_y;
    if (has_parent) {
        if (x + w > sw - 4 && (int32_t)parent_r.x1 - w + 2 >= 4) {
            x = (int16_t)(parent_r.x1 - w + 2);
        }
    }
    if (x + w > sw - 4) x = (int16_t)(sw - 4 - w);
    if (x < 4) x = 4;
    if (y + h > sh - 4) y = (int16_t)(sh - 4 - h);
    if (y < 4) y = 4;
    *out_rect = (GuiRect) { x, y, (int16_t)(x + w - 1), (int16_t)(y + h - 1) };
    return true;
}

/**
 * Compute the screen-space rect of menu level @p level.  For
 * level 0 this is the top-level menu; for levels > 0 the submenu
 * chain is walked to position each level.
 *
 * @param ctx      Context.
 * @param level    Menu level (0-based).
 * @param out_rect Output: rect.
 * @return         true on success.
 */
bool egui_menu_level_rect(const GuiCtx *ctx, uint8_t level, GuiRect *out_rect)
{
    if (!out_rect || !egui_menu_is_open(ctx) || level >= egui_menu_depth(ctx)) return false;
    GuiRect cur = { 0, 0, -1, -1 };
    if (!menu_compute_level_rect(ctx, ctx->menu.items, ctx->menu.count, ctx->menu.x, ctx->menu.y,
                                 false, cur, &cur)) {
        return false;
    }
    for (uint8_t lv = 1u; lv <= level; lv++) {
        const GuiMenuLevel *sub = &ctx->menu.sub[lv - 1u];
        if (!menu_compute_level_rect(ctx, sub->items, sub->count, sub->x, sub->y, true, cur, &cur)) {
            return false;
        }
    }
    *out_rect = cur;
    return true;
}

/**
 * Convenience: returns the rect of the top-level menu (level 0).
 *
 * @param ctx      Context.
 * @param out_rect Output: rect.
 * @return         true on success.
 */
bool egui_menu_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    return egui_menu_level_rect(ctx, 0u, out_rect);
}

/**
 * Open a context menu at screen position (x,y) with the given
 * items array.  All previously open popups and menus are closed
 * first.
 *
 * @param ctx        Context.
 * @param x          Screen x of the menu's top-left corner.
 * @param y          Screen y of the menu's top-left corner.
 * @param items      Array of GuiMenuItem (must outlive the open
 *                   period).
 * @param count      Number of items.
 * @param on_select  Callback for leaf picks (level-1 selections).
 * Side effects: sets ctx->menu; invalidates the menu rect.
 */
void egui_menu_open(GuiCtx *ctx, int16_t x, int16_t y, const GuiMenuItem *items, uint16_t count,
                    void (*on_select)(uint16_t index, void *user))
{
    if (!ctx) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    if (!items || count == 0u) return;
    ctx->menu.items = items;
    ctx->menu.count = count;
    ctx->menu.x = x;
    ctx->menu.y = y;
    ctx->menu.hover_item = -1;
    ctx->menu.open = true;
    ctx->menu.on_select = on_select;
    ctx->menu.depth = 1u;
    ctx->menu.owner_menubar = EGUI_NULL_IDX;
    ctx->menu.owner_bar_idx = -1;
    ctx->menu.scroll_item = 0u;
    for (uint8_t lv = 0u; lv < (uint8_t)(EGUI_MENU_MAX_DEPTH - 1u); lv++) {
        ctx->menu.sub[lv].items = (const GuiMenuItem *)0;
        ctx->menu.sub[lv].count = 0u;
        ctx->menu.sub[lv].hover_item = -1;
        ctx->menu.sub[lv].parent_item = 0u;
        ctx->menu.sub[lv].scroll_item = 0u;
    }
    GuiRect mr;
    if (egui_menu_rect(ctx, &mr)) egui_invalidate(ctx, mr);
}

/**
 * Close the open context menu, invalidating all open level rects
 * and the owning menubar node if applicable.
 *
 * @param ctx  Context.
 * Side effects: resets ctx->menu; invalidates rects.
 */
void egui_menu_close(GuiCtx *ctx)
{
    if (!egui_menu_is_open(ctx)) return;
    uint8_t depth = egui_menu_depth(ctx);
    for (int16_t lv = (int16_t)depth - 1; lv >= 0; lv--) {
        GuiRect mr;
        if (egui_menu_level_rect(ctx, (uint8_t)lv, &mr)) egui_invalidate(ctx, mr);
    }
    if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
        GuiMenubarSlot *mb = egui__menubar_find_slot(ctx, ctx->menu.owner_menubar);
        if (mb) mb->open_idx = -1;
        if (egui__node_alive(ctx, ctx->menu.owner_menubar)) {
            egui_invalidate_node(ctx, ctx->menu.owner_menubar);
        }
    }
    ctx->menu.open = false;
    ctx->menu.items = (const GuiMenuItem *)0;
    ctx->menu.count = 0u;
    ctx->menu.hover_item = -1;
    ctx->menu.on_select = (void (*)(uint16_t, void *))0;
    ctx->menu.depth = 0u;
    ctx->menu.owner_menubar = EGUI_NULL_IDX;
    ctx->menu.owner_bar_idx = -1;
    ctx->menu.scroll_item = 0u;
    for (uint8_t lv = 0u; lv < (uint8_t)(EGUI_MENU_MAX_DEPTH - 1u); lv++) {
        ctx->menu.sub[lv].items = (const GuiMenuItem *)0;
        ctx->menu.sub[lv].count = 0u;
        ctx->menu.sub[lv].x = 0;
        ctx->menu.sub[lv].y = 0;
        ctx->menu.sub[lv].hover_item = -1;
        ctx->menu.sub[lv].parent_item = 0u;
        ctx->menu.sub[lv].scroll_item = 0u;
    }
}

/**
 * Set a callback that receives the full path of a menu selection
 * (a list of item indices from the top level to the picked leaf).
 *
 * @param ctx  Context.
 * @param cb   Callback (path, depth, user_data), or NULL.
 */
void egui_menu_set_on_select_path(GuiCtx *ctx,
                                  void (*cb)(const uint16_t *path, uint8_t depth, void *user))
{
    if (ctx) ctx->menu.on_select_path = cb;
}

/**
 * Configure the dropdown menus on a MENUBAR node.  The menus array
 * must outlive the node.  If a menu was open from this bar it is
 * closed.
 *
 * @param ctx        Context.
 * @param idx        MENUBAR node.
 * @param menus      Array of GuiMenubarMenu.
 * @param count      Number of top-level menus.
 * @param on_select  Callback for item picks.
 * @return           true on success.
 */
bool egui_menubar_set_menus(GuiCtx *ctx, GuiIdx idx, const GuiMenubarMenu *menus,
                            uint16_t count, GuiMenubarSelectFn on_select)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_MENUBAR) return false;
    GuiMenubarSlot *mb = egui__menubar_find_slot(ctx, idx);
    if (!mb) {
        for (uint16_t i = 0u; i < EGUI_MAX_MENUBARS; i++) {
            if (ctx->menubars[i].node == EGUI_NULL_IDX) {
                mb = &ctx->menubars[i];
                mb->node = idx;
                break;
            }
        }
    }
    if (!mb) return false;
    if (ctx->menu.owner_menubar == idx) egui_menu_close(ctx);
    mb->menus = menus;
    mb->count = count;
    mb->hover_idx = -1;
    mb->open_idx = -1;
    mb->on_select = on_select;
    ctx->relayout = true;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Compute the screen-space rect of a specific menubar item.  Items
 * are laid out left-to-right; each item's width is its label width
 * plus padding.  The last item is clipped to the bar's right edge.
 *
 * @param ctx       Context.
 * @param idx       MENUBAR node.
 * @param menu_idx  Item index (0-based).
 * @param out_rect  Output: item rect.
 * @return          true if the item fits in the bar.
 */
bool egui_menubar_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t menu_idx,
                            GuiRect *out_rect)
{
    const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, idx);
    if (!mb || !mb->menus || menu_idx >= mb->count || !out_rect) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return false;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t cx = (int16_t)(n->x + inset);
    int16_t y1 = (int16_t)(n->y + inset);
    int16_t y2 = (int16_t)(n->y + n->h - 1 - inset);
    int16_t x_lim = (int16_t)(n->x + n->w - 1 - inset);
    if (cx > x_lim || y1 > y2) return false;
    int16_t pad_item = EGUI_DESKTOP ? 20 : 14;
    for (uint16_t i = 0u; i <= menu_idx; i++) {
        if (cx > x_lim) return false;
        int16_t tw = 0, th = 0;
        if (mb->menus[i].label) {
            egui_measure_text(ctx, mb->menus[i].label, st.font_size, &tw, &th);
        }
        int16_t iw = (int16_t)(tw + pad_item);
        if (i == menu_idx) {
            int32_t x2 = (int32_t)cx + iw - 1;
            if (x2 > x_lim) x2 = x_lim;
            if (cx > x2) return false;
            *out_rect = (GuiRect) { cx, y1, (int16_t)x2, y2 };
            return true;
        }
        int32_t next_cx = (int32_t)cx + iw + 2;
        if (next_cx > x_lim) return false;
        cx = (int16_t)next_cx;
    }
    return false;
}

/**
 * Set a callback fired when the user right-clicks / long-presses
 * (context menu event).  The callback receives the hit node and
 * the screen position.
 *
 * @param ctx  Context.
 * @param cb   Callback (hit_node, x, y, user_data), or NULL.
 */
void egui_set_on_context_menu(GuiCtx *ctx,
                              void (*cb)(GuiIdx hit_node, int16_t x, int16_t y, void *user))
{
    if (ctx) ctx->on_context_menu = cb;
}

/**
 * Fire the context-menu callback with the hit node at (x,y).
 * All open popups and menus are closed first.
 *
 * @param ctx  Context.
 * @param x    Screen x.
 * @param y    Screen y.
 * Side effects: closes popups; fires ctx->on_context_menu.
 */
void egui_input_context_menu(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (!ctx || ctx->root == EGUI_NULL_IDX) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
    GuiIdx hit = egui_hit_test(ctx, x, y);
    if (ctx->on_context_menu) ctx->on_context_menu(hit, x, y, ctx->user_data);
}

#endif /* EGUI_USE_MENU */

