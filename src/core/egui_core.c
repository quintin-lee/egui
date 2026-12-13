/*
 * egui_core.c - core widget engine for eGUI.
 *
 * This translation unit implements the foundational GUI machinery shared by
 * every widget:
 *
 *   - Static node pool (fixed-capacity EGUI_MAX_NODES, insertion-ordered
 *     free list, O(1) allocation, no per-node heap allocations).
 *   - Tree topology: parent / first_child / next_sibling linked list;
 *     nodes are freed only into the tail of the tree they were cut from,
 *     keeping the pool ordered by insertion for cheap focus traversal.
 *   - Dirty-rectangle bookkeeping: ctx->dirty_rect is the union of all
 *     invalidated regions; the renderer repaints only that rectangle.
 *   - Hit-testing: recursive top-to-bottom (reverse paint order) search
 *     through the tree, with clip-rect filtering and overlay handling.
 *   - Input routing: pointer-move, touch press/release, keyboard, mouse
 *     wheel, and focus-traversal events are dispatched to the appropriate
 *     widget subsystem (menu, scrollbar, splitter, list, tabs, slider,
 *     select, input, textarea, and all custom widgets via internal hooks).
 *   - Widget slot pools: fixed-capacity arrays for inputs, ranges,
 *     selects, images, tooltips, tabs, canvases, lists, animations,
 *     menubars, and toasts.
 *   - CSS style resolution: stylesheet class flags are resolved into
 *     CssComputed values (font, color, padding, border, overflow) used
 *     by the layout and paint passes.
 *
 * Both MCU (EGUI_DESKTOP=0) and desktop (EGUI_DESKTOP=1) profiles are
 * supported; desktop-only features (font backend, overflow scroll, IME,
 * horizontal scrollbar) are excluded on MCU builds.
 */
#include "core/egui_internal.h"


/* ------------------------- node pool basics ------------------------- */
/**
 * Check whether a node index refers to a live (non-freed) node in the pool.
 * @param ctx  GUI context (never NULL at call sites).
 * @param idx  Node index, range [0, ctx->node_count).
 * @return     true if the node is allocated and not in the free list.
 */
static bool node_alive(const GuiCtx *ctx, GuiIdx idx)
{
    return idx < ctx->node_count && !(ctx->nodes[idx].reserved & EGUI_NODE_FREE);
}

/**
 * True when a GuiRect has x1 <= x2 and y1 <= y2 (a valid, non-degenerate box).
 * @param r  The rectangle to test.
 * @return   true if the rect is geometrically valid.
 */
static bool rect_valid(GuiRect r)
{
    return r.x1 <= r.x2 && r.y1 <= r.y2;
}

/**
 * Expand *dst in-place to the union of *dst and src.
 * @param dst  Output rectangle; updated to cover both rectangles.
 * @param src  Input rectangle; not modified.
 */
static void rect_merge(GuiRect *dst, GuiRect src)
{
    if (src.x1 < dst->x1) dst->x1 = src.x1;
    if (src.y1 < dst->y1) dst->y1 = src.y1;
    if (src.x2 > dst->x2) dst->x2 = src.x2;
    if (src.y2 > dst->y2) dst->y2 = src.y2;
}

/**
 * Reset a GuiCtx to its initial state: clear the node pool, all widget
 * slot arrays, popup/menu state, and every widget-specific sub-system
 * (splitter, accordion, tree, textarea, keyboard, roller, pageview,
 * arc, chart, gauge, combobox, pickers, overlays, nav, gridview,
 * richtext).  The context is valid immediately after this call.
 *
 * @param ctx    Pointer to the context to reset.  Must be heap or
 *               static, not on a stack frame that outlives the call.
 * @param hal    Hardware abstraction: screen dimensions (pixels) and
 *               pixel-format callbacks.  screen_w/h must be >= 0.
 * @param sheet  Pointer to the active stylesheet, or NULL.
 *
 * Side effects: fills ctx->nodes[], ctx->inputs[], ctx->ranges[],
 *   ctx->selects[], ctx->images[], ctx->tooltips[], ctx->tabs[],
 *   ctx->canvases[], ctx->lists[], ctx->anims[], and every slot array.
 *   Sets dirty_rect to the full screen when hal.screen_w/h > 0.
 * Applies to both MCU (EGUI_DESKTOP=0) and desktop profiles.
 */
void egui_init(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet)
{
    for (uint16_t i = 0; i < EGUI_MAX_NODES; i++) {
        GuiNode *n = &ctx->nodes[i];
        n->tag = TAG_ANY; n->state = 0; n->dirty = 0; n->reserved = EGUI_NODE_FREE;
        n->class_mask = 0;
        n->parent = EGUI_NULL_IDX; n->first_child = EGUI_NULL_IDX; n->next_sibling = EGUI_NULL_IDX;
        n->x = 0; n->y = 0; n->w = 0; n->h = 0;
#if EGUI_DESKTOP
        n->scroll_x = 0; n->scroll_y = 0;
        n->content_w = 0; n->content_h = 0;
        n->input_slot = EGUI_NULL_IDX;
#endif
        n->text = (const char *)0;
        n->on_click = (void (*)(GuiIdx, void *))0;
    }
    ctx->node_count = 0;
    ctx->root = EGUI_NULL_IDX;
    ctx->free_head = EGUI_NULL_IDX;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->focused_node = EGUI_NULL_IDX;
    ctx->hovered_node = EGUI_NULL_IDX;
    ctx->sheet = sheet;
    ctx->font = (const GuiFont *)0;
#if EGUI_DESKTOP
    ctx->font_backend = (const GuiFontBackend *)0;
    ctx->ime_comp[0] = '\0';
#endif
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        ctx->inputs[i].node = EGUI_NULL_IDX;
        ctx->inputs[i].buf = (char *)0;
        ctx->inputs[i].cap = 0;
        ctx->inputs[i].len = 0;
        ctx->inputs[i].caret = 0;
        ctx->inputs[i].sel_anchor = 0;
        ctx->inputs[i].scroll_x = 0;
        ctx->inputs[i].flags = 0u;
        ctx->inputs[i].placeholder = (const char *)0;
        ctx->inputs[i].filter = (GuiInputFilterFn)0;
        ctx->inputs[i].on_change = (void (*)(GuiIdx, const char *, void *))0;
        ctx->inputs[i].on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        ctx->ranges[i].node = EGUI_NULL_IDX;
        ctx->ranges[i].min_val = 0;
        ctx->ranges[i].max_val = 100;
        ctx->ranges[i].value = 0;
        ctx->ranges[i].step = 1;
        ctx->ranges[i].high_value = 100;
        ctx->ranges[i].dual = 0u;
        ctx->ranges[i].active_thumb = 0u;
        ctx->ranges[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
        ctx->ranges[i].on_range_change = (void (*)(GuiIdx, int16_t, int16_t, void *))0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        ctx->selects[i].node = EGUI_NULL_IDX;
        ctx->selects[i].options = (const char *const *)0;
        ctx->selects[i].count = 0;
        ctx->selects[i].selected = 0;
        ctx->selects[i].on_change = (void (*)(GuiIdx, uint16_t, void *))0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        ctx->images[i].node = EGUI_NULL_IDX;
        ctx->images[i].img = (const GuiImage *)0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_TOOLTIPS; i++) {
        ctx->tooltips[i].node = EGUI_NULL_IDX;
        ctx->tooltips[i].text = (const char *)0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        ctx->tabs[i].node = EGUI_NULL_IDX;
        ctx->tabs[i].labels = (const char *const *)0;
        ctx->tabs[i].count = 0;
        ctx->tabs[i].active = 0;
        ctx->tabs[i].hover_tab = -1;
        ctx->tabs[i].hover_close = -1;
        ctx->tabs[i].flags = 0u;
        ctx->tabs[i].scroll_offset = 0;
        ctx->tabs[i].panels = (const GuiIdx *)0;
        ctx->tabs[i].panel_count = 0;
        ctx->tabs[i].on_change = (void (*)(GuiIdx, uint16_t, void *))0;
        ctx->tabs[i].on_close = (void (*)(GuiIdx, uint16_t, void *))0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        ctx->canvases[i].node = EGUI_NULL_IDX;
        ctx->canvases[i].on_draw = (GuiCanvasDrawFn)0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        ctx->lists[i].node = EGUI_NULL_IDX;
        ctx->lists[i].row_count = 0u;
        ctx->lists[i].col_count = 1u;
        ctx->lists[i].sort_col = -1;
        ctx->lists[i].sort_dir = (uint8_t)EGUI_SORT_NONE;
        ctx->lists[i].resizable = true;
        ctx->lists[i].multi_select = false;
        ctx->lists[i].multi_count = 0u;
        ctx->lists[i].row_height = EGUI_DESKTOP ? 28 : 20;
        ctx->lists[i].header_height = 0;
        ctx->lists[i].headers = (const char *const *)0;
        for (uint8_t c = 0; c < EGUI_LIST_MAX_COLS; c++) ctx->lists[i].col_widths[c] = 0u;
        ctx->lists[i].scroll_y = 0;
        ctx->lists[i].selected_row = -1;
        ctx->lists[i].hover_row = -1;
        ctx->lists[i].get_cell = (GuiListCellFn)0;
        ctx->lists[i].draw_cell = (GuiListDrawCellFn)0;
        ctx->lists[i].on_select = (void (*)(GuiIdx, uint32_t, void *))0;
        ctx->lists[i].on_activate = (void (*)(GuiIdx, uint32_t, void *))0;
        ctx->lists[i].on_header_click = (void (*)(GuiIdx, uint8_t, void *))0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        ctx->anims[i].node = EGUI_NULL_IDX;
        ctx->anims[i].ease = (uint8_t)EGUI_EASE_LINEAR;
        ctx->anims[i].active = 0u;
        ctx->anims[i].tag = 0u;
        ctx->anims[i].start_val = 0;
        ctx->anims[i].end_val = 0;
        ctx->anims[i].elapsed_ms = 0u;
        ctx->anims[i].duration_ms = 0u;
        ctx->anims[i].on_step = (GuiAnimStepFn)0;
        ctx->anims[i].on_done = (GuiAnimDoneFn)0;
    }
    ctx->open_select = EGUI_NULL_IDX;
    ctx->select_hover_item = -1;
    ctx->spin_hover_part = 0;
    ctx->spin_press_part = 0;
    ctx->sb_drag_node = EGUI_NULL_IDX;
    ctx->sb_hover_node = EGUI_NULL_IDX;
    ctx->sb_drag_offset = 0;
    ctx->sb_drag_axis = 0u;
    ctx->sb_hover_axis = 0u;
    ctx->list_resize_node = EGUI_NULL_IDX;
    ctx->list_resize_col = -1;
    ctx->list_hover_div = -1;
    ctx->list_resize_start_x = 0;
    ctx->list_resize_start_w = 0u;
    egui__splitter_init(ctx);
    egui__accordion_init(ctx);
    egui__tree_init(ctx);
    egui__textarea_init(ctx);
    egui__keyboard_init(ctx);
    egui__roller_init(ctx);
    egui__pageview_init(ctx);
    egui__arc_led_init(ctx);
    egui__chart_init(ctx);
    egui__gauge_init(ctx);
    egui__combobox_init(ctx);
    egui__pickers_init(ctx);
    egui__overlays_init(ctx);
    egui__palette_init(ctx);
    egui__nav_init(ctx);
    egui__gridview_init(ctx);
    egui__richtext_init(ctx);
    egui__docview_init(ctx);
    ctx->modal.node = EGUI_NULL_IDX;
    ctx->modal.prev_focus = EGUI_NULL_IDX;
    ctx->modal.dismiss_backdrop = true;
    ctx->modal.on_close = (void (*)(GuiIdx, void *))0;
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        ctx->menubars[i].node = EGUI_NULL_IDX;
        ctx->menubars[i].menus = (const GuiMenubarMenu *)0;
        ctx->menubars[i].count = 0u;
        ctx->menubars[i].hover_idx = -1;
        ctx->menubars[i].open_idx = -1;
        ctx->menubars[i].on_select = (GuiMenubarSelectFn)0;
    }
    ctx->menu.items = (const GuiMenuItem *)0;
    ctx->menu.count = 0u;
    ctx->menu.x = 0;
    ctx->menu.y = 0;
    ctx->menu.hover_item = -1;
    ctx->menu.open = false;
    ctx->menu.on_select = (void (*)(uint16_t, void *))0;
    ctx->menu.depth = 0u;
    for (uint8_t lv = 0u; lv < (uint8_t)(EGUI_MENU_MAX_DEPTH - 1u); lv++) {
        ctx->menu.sub[lv].items = (const GuiMenuItem *)0;
        ctx->menu.sub[lv].count = 0u;
        ctx->menu.sub[lv].x = 0;
        ctx->menu.sub[lv].y = 0;
        ctx->menu.sub[lv].hover_item = -1;
        ctx->menu.sub[lv].parent_item = 0u;
    }
    ctx->menu.owner_menubar = EGUI_NULL_IDX;
    ctx->menu.owner_bar_idx = -1;
    ctx->menu.on_select_path = (void (*)(const uint16_t *, uint8_t, void *))0;
    ctx->on_context_menu = (void (*)(GuiIdx, int16_t, int16_t, void *))0;
    ctx->on_shortcut = (GuiShortcutFn)0;
    ctx->tooltip_node = EGUI_NULL_IDX;
    ctx->tooltip_hover_ms = 0;
    ctx->pointer_x = 0;
    ctx->pointer_y = 0;
    ctx->toast.text[0] = '\0';
    ctx->toast.kind = (uint8_t)EGUI_TOAST_INFO;
    ctx->toast.remaining_ms = 0;
    ctx->toast.visible = false;
    ctx->anim_ms = 0u;
    ctx->hal = hal;
    ctx->user_data = (void *)0;
    ctx->dirty_rect = (GuiRect) { 0, 0, (int16_t)(hal.screen_w - 1), (int16_t)(hal.screen_h - 1) };
    ctx->has_dirty = (hal.screen_w > 0 && hal.screen_h > 0);
    ctx->relayout = true;
    ctx->touch_active = false;
    ctx->key_mods = EGUI_MOD_NONE;
}

/**
 * Reset the GUI tree to an empty state while preserving the bound
 * font, font backend, and user_data pointer.  Equivalent to calling
 * egui_init() then restoring ctx->font / ctx->font_backend /
 * ctx->user_data.
 *
 * @param ctx  Context to clear.  Must have been initialised with egui_init.
 * Side effects: calls egui_init internally; ctx->font and ctx->user_data
 *   are preserved, everything else is reset.
 */
void egui_clear(GuiCtx *ctx)
{
    GuiHal hal = ctx->hal;
    const GuiStylesheet *sheet = ctx->sheet;
    const GuiFont *font = ctx->font;
#if EGUI_DESKTOP
    const GuiFontBackend *fb = ctx->font_backend;
#endif
    void *user = ctx->user_data;
    egui_init(ctx, hal, sheet);
    ctx->font = font;
#if EGUI_DESKTOP
    ctx->font_backend = fb;
#endif
    ctx->user_data = user;
}

/**
 * Update the screen dimensions in the HAL and request a full-screen
 * relayout.  Call after a window resize or display-orientation change.
 *
 * @param ctx  Context.
 * @param w    New screen width in pixels, clamped to >= 0.
 * @param h    New screen height in pixels, clamped to >= 0.
 * Side effects: ctx->has_dirty is set to false; a full-screen
 *   relayout is requested (ctx->relayout = true).
 */
void egui_resize(GuiCtx *ctx, int16_t w, int16_t h)
{
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    ctx->hal.screen_w = w;
    ctx->hal.screen_h = h;
    ctx->has_dirty = false;
    egui_request_relayout(ctx);
}

/**
 * Bind a font to the context.  A width change in any text node will
 * trigger a relayout on the next paint.
 *
 * @param ctx   Context.
 * @param font  Pointer to a GuiFont (or NULL to clear the binding).
 * Side effects: sets ctx->font; requests relayout.
 */
void egui_set_font(GuiCtx *ctx, const GuiFont *font)
{
    ctx->font = font;
    egui_request_relayout(ctx);
}

#if EGUI_DESKTOP
/**
 * [Desktop only] Bind a rich text-rendering backend (e.g. FreeType,
 * Pango) used for pixel-perfect glyph advances in input fields and
 * tooltips.  The backend may be NULL to fall back to bitmap-font
 * width tables.
 *
 * @param ctx     Context.
 * @param backend Pointer to a GuiFontBackend, or NULL.
 * Side effects: sets ctx->font_backend; requests relayout.
 */
void egui_set_font_backend(GuiCtx *ctx, const GuiFontBackend *backend)
{
    ctx->font_backend = backend;
    egui_request_relayout(ctx);
}
#endif

/**
 * Store an opaque pointer passed to every callback invoked by the
 * widget layer (on_click, on_change, on_select, etc.).
 *
 * @param ctx   Context.
 * @param user  Opaque user data pointer; NULL clears it.
 */
void egui_set_user_data(GuiCtx *ctx, void *user)
{
    ctx->user_data = user;
}


/* ------------------------- node allocation ------------------------- */
/**
 * Pop a node slot from the free list, or bump the allocation counter
 * if the pool has room.  Free list is maintained as a singly-linked
 * chain via next_sibling of freed nodes; it is always in descending
 * insertion order (most recently freed = head).
 *
 * @param ctx  Context.
 * @return     Valid GuiIdx, or EGUI_NULL_IDX if the pool is exhausted.
 * Side effects: modifies ctx->free_head and/or ctx->node_count.
 */
static GuiIdx alloc_node_slot(GuiCtx *ctx)
{
    if (ctx->free_head != EGUI_NULL_IDX) {
        GuiIdx idx = ctx->free_head;
        ctx->free_head = ctx->nodes[idx].next_sibling;
        return idx;
    }
    if (ctx->node_count < EGUI_MAX_NODES) return ctx->node_count++;
    return EGUI_NULL_IDX;
}

/**
 * Create a new node and link it into the tree as the last child of
 * @p parent (or as the root when parent == EGUI_NULL_IDX).
 *
 * @param ctx         Context.
 * @param parent      Parent node index; EGUI_NULL_IDX for the root.
 * @param tag         Widget tag (TAG_BTN, TAG_INPUT, …).  Must be a
 *                    valid tag constant.
 * @param class_mask  Initial CSS class mask applied to the node.
 * @return            New node index, or EGUI_NULL_IDX on error
 *                    (invalid parent, pool exhausted, or root already set).
 * Side effects: marks the node DIRTY_LAYOUT|DIRTY_PAINT; requests
 *   relayout.  When the root node is created, the full-screen dirty
 *   rect is set.
 */
GuiIdx egui_add_node(GuiCtx *ctx, GuiIdx parent, uint8_t tag, GuiClassMask class_mask)
{
    if (parent == EGUI_NULL_IDX) {
        if (ctx->root != EGUI_NULL_IDX) return EGUI_NULL_IDX;
    } else if (!node_alive(ctx, parent)) {
        return EGUI_NULL_IDX;
    }

    GuiIdx idx = alloc_node_slot(ctx);
    if (idx == EGUI_NULL_IDX) return EGUI_NULL_IDX;

    if (parent == EGUI_NULL_IDX) {
        ctx->root = idx;
        ctx->dirty_rect = (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                      (int16_t)(ctx->hal.screen_h - 1) };
        ctx->has_dirty = true;
    } else {
        GuiNode *par = &ctx->nodes[parent];
        if (par->first_child == EGUI_NULL_IDX) {
            par->first_child = idx;
        } else {
            GuiIdx c = par->first_child;
            while (ctx->nodes[c].next_sibling != EGUI_NULL_IDX) c = ctx->nodes[c].next_sibling;
            ctx->nodes[c].next_sibling = idx;
        }
    }

    GuiNode *n = &ctx->nodes[idx];
    n->tag = tag;
    n->class_mask = class_mask;
    n->state = 0;
    n->reserved = 0;
    n->parent = parent;
    n->first_child = EGUI_NULL_IDX;
    n->next_sibling = EGUI_NULL_IDX;
    n->x = n->y = n->w = n->h = 0;
#if EGUI_DESKTOP
    n->scroll_x = 0; n->scroll_y = 0;
    n->content_w = 0; n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
#endif
    n->text = (const char *)0;
    n->on_click = (void (*)(GuiIdx, void *))0;
    n->dirty = DIRTY_LAYOUT | DIRTY_PAINT;
    ctx->relayout = true;
    return idx;
}


/* ------------------------- node teardown ------------------------- */
/**
 * Recursively detach a node and all its descendants from the tree,
 * clear every widget slot that references the node, and return the
 * node to the free list.  Must NOT be called on an already-freed
 * node.  The node's children are freed bottom-up.
 *
 * @param ctx  Context.
 * @param idx  Node to free.  Children are freed first.
 * Side effects: all ctx->ranges/selects/images/tooltips/tabs/
 *   canvases/lists/menubars entries that referenced idx are cleared;
 *   all widget-specific free hooks are called; the node is pushed
 *   onto the free list; ctx->dirty_rect is updated.
 */
static void free_subtree(GuiCtx *ctx, GuiIdx idx)
{
    GuiNode *n = &ctx->nodes[idx];
    GuiIdx c = n->first_child;
    while (c != EGUI_NULL_IDX) {
        GuiIdx next = ctx->nodes[c].next_sibling;
        free_subtree(ctx, c);
        c = next;
    }
    egui_invalidate_node(ctx, idx);
    if (ctx->pressed_node == idx) ctx->pressed_node = EGUI_NULL_IDX;
    if (ctx->touch_node == idx) {
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
    }
    if (ctx->focused_node == idx) ctx->focused_node = EGUI_NULL_IDX;
    if (ctx->hovered_node == idx) ctx->hovered_node = EGUI_NULL_IDX;
    if (ctx->sb_drag_node == idx) {
        ctx->sb_drag_node = EGUI_NULL_IDX;
        ctx->sb_drag_axis = 0u;
    }
    if (ctx->sb_hover_node == idx) {
        ctx->sb_hover_node = EGUI_NULL_IDX;
        ctx->sb_hover_axis = 0u;
    }
    if (ctx->open_select == idx) {
        ctx->open_select = EGUI_NULL_IDX;
        ctx->select_hover_item = -1;
    }
    egui_anim_stop_node(ctx, idx);
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) {
            ctx->ranges[i].node = EGUI_NULL_IDX;
            ctx->ranges[i].high_value = 100;
            ctx->ranges[i].dual = 0u;
            ctx->ranges[i].active_thumb = 0u;
            ctx->ranges[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
            ctx->ranges[i].on_range_change = (void (*)(GuiIdx, int16_t, int16_t, void *))0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) {
            ctx->selects[i].node = EGUI_NULL_IDX;
            ctx->selects[i].options = (const char *const *)0;
            ctx->selects[i].count = 0;
            ctx->selects[i].on_change = (void (*)(GuiIdx, uint16_t, void *))0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        if (ctx->images[i].node == idx) {
            ctx->images[i].node = EGUI_NULL_IDX;
            ctx->images[i].img = (const GuiImage *)0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_TOOLTIPS; i++) {
        if (ctx->tooltips[i].node == idx) {
            ctx->tooltips[i].node = EGUI_NULL_IDX;
            ctx->tooltips[i].text = (const char *)0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) {
            ctx->tabs[i].node = EGUI_NULL_IDX;
            ctx->tabs[i].labels = (const char *const *)0;
            ctx->tabs[i].count = 0;
            ctx->tabs[i].hover_tab = -1;
            ctx->tabs[i].hover_close = -1;
            ctx->tabs[i].flags = 0u;
            ctx->tabs[i].scroll_offset = 0;
            ctx->tabs[i].panels = (const GuiIdx *)0;
            ctx->tabs[i].panel_count = 0;
            ctx->tabs[i].on_change = (void (*)(GuiIdx, uint16_t, void *))0;
            ctx->tabs[i].on_close = (void (*)(GuiIdx, uint16_t, void *))0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        if (ctx->canvases[i].node == idx) {
            ctx->canvases[i].node = EGUI_NULL_IDX;
            ctx->canvases[i].on_draw = (GuiCanvasDrawFn)0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) {
            ctx->lists[i].node = EGUI_NULL_IDX;
            ctx->lists[i].row_count = 0u;
            ctx->lists[i].col_count = 1u;
            ctx->lists[i].sort_col = -1;
            ctx->lists[i].sort_dir = (uint8_t)EGUI_SORT_NONE;
            ctx->lists[i].resizable = true;
            ctx->lists[i].multi_select = false;
            ctx->lists[i].multi_count = 0u;
            ctx->lists[i].headers = (const char *const *)0;
            ctx->lists[i].get_cell = (GuiListCellFn)0;
            ctx->lists[i].draw_cell = (GuiListDrawCellFn)0;
            ctx->lists[i].on_select = (void (*)(GuiIdx, uint32_t, void *))0;
            ctx->lists[i].on_activate = (void (*)(GuiIdx, uint32_t, void *))0;
            ctx->lists[i].on_header_click = (void (*)(GuiIdx, uint8_t, void *))0;
        }
    }
    if (ctx->list_resize_node == idx) {
        ctx->list_resize_node = EGUI_NULL_IDX;
        ctx->list_resize_col = -1;
        ctx->list_hover_div = -1;
    }
    egui__splitter_free(ctx, idx);
    egui__accordion_free(ctx, idx);
    egui__tree_free(ctx, idx);
    egui__textarea_free(ctx, idx);
    egui__keyboard_free(ctx, idx);
    egui__roller_free(ctx, idx);
    egui__pageview_free(ctx, idx);
    egui__arc_led_free(ctx, idx);
    egui__chart_free(ctx, idx);
    egui__gauge_free(ctx, idx);
    egui__combobox_free(ctx, idx);
    egui__pickers_free(ctx, idx);
    egui__overlays_free(ctx, idx);
    egui__palette_free_node(ctx, idx);
    egui__nav_free(ctx, idx);
    egui__gridview_free(ctx, idx);
    egui__richtext_free(ctx, idx);
    egui__docview_free(ctx, idx);
    if (ctx->menu.owner_menubar == idx) egui_menu_close(ctx);
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) {
            ctx->menubars[i].node = EGUI_NULL_IDX;
            ctx->menubars[i].menus = (const GuiMenubarMenu *)0;
            ctx->menubars[i].count = 0u;
            ctx->menubars[i].hover_idx = -1;
            ctx->menubars[i].open_idx = -1;
            ctx->menubars[i].on_select = (GuiMenubarSelectFn)0;
        }
    }
    if (ctx->tooltip_node == idx) {
        ctx->tooltip_node = EGUI_NULL_IDX;
        ctx->tooltip_hover_ms = 0;
    }
    if (ctx->modal.node == idx) {
        ctx->modal.node = EGUI_NULL_IDX;
        ctx->modal.prev_focus = EGUI_NULL_IDX;
        ctx->modal.on_close = (void (*)(GuiIdx, void *))0;
    }
    if (ctx->modal.prev_focus == idx) ctx->modal.prev_focus = EGUI_NULL_IDX;
#if EGUI_DESKTOP
    if (n->input_slot < EGUI_MAX_INPUTS) {
        ctx->inputs[n->input_slot].node = EGUI_NULL_IDX;
        ctx->inputs[n->input_slot].buf = (char *)0;
        ctx->inputs[n->input_slot].flags = 0u;
        ctx->inputs[n->input_slot].filter = (GuiInputFilterFn)0;
        ctx->inputs[n->input_slot].on_change = (void (*)(GuiIdx, const char *, void *))0;
        ctx->inputs[n->input_slot].on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    n->scroll_x = 0; n->scroll_y = 0;
    n->content_w = 0; n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            ctx->inputs[i].node = EGUI_NULL_IDX;
            ctx->inputs[i].buf = (char *)0;
            ctx->inputs[i].flags = 0u;
            ctx->inputs[i].filter = (GuiInputFilterFn)0;
            ctx->inputs[i].on_change = (void (*)(GuiIdx, const char *, void *))0;
            ctx->inputs[i].on_submit = (void (*)(GuiIdx, const char *, void *))0;
        }
    }
#endif
    n->tag = TAG_ANY;
    n->state = 0;
    n->dirty = 0;
    n->reserved = EGUI_NODE_FREE;
    n->class_mask = 0;
    n->parent = EGUI_NULL_IDX;
    n->first_child = EGUI_NULL_IDX;
    n->x = n->y = n->w = n->h = 0;
#if EGUI_DESKTOP
    n->scroll_x = 0; n->scroll_y = 0;
    n->content_w = 0; n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
#endif
    n->text = (const char *)0;
    n->on_click = (void (*)(GuiIdx, void *))0;
    n->next_sibling = ctx->free_head;
    ctx->free_head = idx;
}

/**
 * Remove a node (and its entire subtree) from the tree and return it
 * to the free pool.  Equivalent to calling free_subtree after
 * unlinking the node from its parent.
 *
 * @param ctx  Context.
 * @param idx  Node to remove.  Must be a live node.
 * Side effects: unlinks from parent/children; calls free_subtree;
 *   requests relayout.
 */
void egui_remove_node(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (idx == ctx->root) {
        ctx->root = EGUI_NULL_IDX;
    } else if (n->parent != EGUI_NULL_IDX) {
        GuiNode *par = &ctx->nodes[n->parent];
        if (par->first_child == idx) {
            par->first_child = n->next_sibling;
        } else {
            for (GuiIdx c = par->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
                if (ctx->nodes[c].next_sibling == idx) {
                    ctx->nodes[c].next_sibling = n->next_sibling;
                    break;
                }
            }
        }
    }
    n->parent = EGUI_NULL_IDX;
    n->next_sibling = EGUI_NULL_IDX;
    free_subtree(ctx, idx);
    egui_request_relayout(ctx);
}


/* ------------------------- node property accessors ------------------------- */
/**
 * Replace the text pointer on a node.  The string is NOT copied:
 * the caller must guarantee the string outlives the node (typically
 * a static or const-qualified string literal).  If the new text has
 * a different pixel width than the old, a relayout is requested so
 * the node can be resized in the next layout pass.
 *
 * @param ctx   Context.
 * @param idx   Target node.
 * @param text  New text pointer (may be NULL).
 * Side effects: sets n->text; invalidates the node; may request
 *   relayout when the width changes.
 */
void egui_set_text(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    /* the pointer is stored, not copied: callers pass static/const strings.
     * A width change can resize an auto-sized node, which needs a relayout. */
    bool resize = ctx->font && egui_text_width(ctx->font, n->text) != egui_text_width(ctx->font, text);
    egui_invalidate_node(ctx, idx);
    n->text = text;
    if (resize) egui_request_relayout(ctx);
    else egui_invalidate_node(ctx, idx);
}

/**
 * Attach a click callback to a node.  The callback is invoked with
 * the node index and ctx->user_data when the node is clicked or
 * activated (Enter/Space).
 *
 * @param ctx       Context.
 * @param idx       Target node.
 * @param on_click  Callback, or NULL to detach.
 */
void egui_set_on_click(GuiCtx *ctx, GuiIdx idx, void (*on_click)(GuiIdx node, void *user))
{
    if (!node_alive(ctx, idx)) return;
    ctx->nodes[idx].on_click = on_click;
}

/**
 * Set a fixed (pinned) width and height on a node.  The node is
 * excluded from auto-sizing in subsequent layout passes.  Negative
 * values are clamped to 0.
 *
 * @param ctx  Context.
 * @param idx  Target node.
 * @param w    Width in pixels, clamped to >= 0.
 * @param h    Height in pixels, clamped to >= 0.
 * Side effects: sets EGUI_SIZE_PINNED in n->reserved; invalidates the
 *   node; requests relayout unless the node is absolutely positioned.
 */
void egui_set_size(GuiCtx *ctx, GuiIdx idx, int16_t w, int16_t h)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    egui_invalidate_node(ctx, idx);
    n->w = w;
    n->h = h;
    n->reserved |= EGUI_SIZE_PINNED;
    egui_invalidate_node(ctx, idx);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.position != POS_ABSOLUTE) egui_request_relayout(ctx);
}

/**
 * Add one or more CSS class flags to a node.  If any bit changed, a
 * relayout is requested so the stylesheet can re-resolve.
 *
 * @param ctx  Context.
 * @param idx  Target node.
 * @param cls  Class mask bits to set.
 */
void egui_add_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx)) return;
    GuiClassMask next = (GuiClassMask)(ctx->nodes[idx].class_mask | cls);
    if (next != ctx->nodes[idx].class_mask) {
        ctx->nodes[idx].class_mask = next;
        egui_request_relayout(ctx);
    }
}

/**
 * Remove one or more CSS class flags from a node.  If any bit
 * changed, a relayout is requested.
 *
 * @param ctx  Context.
 * @param idx  Target node.
 * @param cls  Class mask bits to clear.
 */
void egui_remove_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx)) return;
    GuiClassMask next = (GuiClassMask)(ctx->nodes[idx].class_mask & (GuiClassMask)~cls);
    if (next != ctx->nodes[idx].class_mask) {
        ctx->nodes[idx].class_mask = next;
        egui_request_relayout(ctx);
    }
}

/**
 * Flip the CSS class bits in @p cls on the node.  A relayout is
 * always requested (the caller is responsible for only calling this
 * when the value actually changes, or when the cost is acceptable).
 *
 * @param ctx  Context.
 * @param idx  Target node.
 * @param cls  Class mask bits to toggle.
 */
void egui_toggle_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx) || cls == 0) return;
    ctx->nodes[idx].class_mask ^= cls;
    egui_request_relayout(ctx);
}

/**
 * Set or clear a single state bit (ST_HOVERED, ST_PRESSED, ST_CHECKED,
 * ST_FOCUSED, ST_DISABLED) on a node.  Invalidates the node when the
 * bit changes.
 *
 * @param ctx       Context.
 * @param idx       Target node.
 * @param state_bit One of the ST_* bit constants.
 * @param on        true to set the bit, false to clear it.
 */
void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on)
{
    if (!node_alive(ctx, idx)) return;
    uint8_t s = ctx->nodes[idx].state;
    if (on) s |= state_bit; else s &= (uint8_t)~state_bit;
    if (s != ctx->nodes[idx].state) {
        ctx->nodes[idx].state = s;
        egui_invalidate_node(ctx, idx); /* state change only repaints the node */
    }
}

/**
 * Flip a single state bit on a node (shorthand for reading the bit
 * and calling egui_set_state with the complement).
 *
 * @param ctx        Context.
 * @param idx        Target node.
 * @param state_bit  One of the ST_* bit constants.
 */
void egui_toggle_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit)
{
    if (!node_alive(ctx, idx)) return;
    egui_set_state(ctx, idx, state_bit, (ctx->nodes[idx].state & state_bit) == 0);
}

/**
 * Show or hide a node.  Hiding a node also hides its subtree from
 * hit-testing and focus traversal; the parent is invalidated so it
 * can adjust its layout.
 *
 * @param ctx      Context.
 * @param idx      Target node.
 * @param visible  true to show, false to hide.
 * Side effects: sets/clears EGUI_NODE_HIDDEN in n->reserved;
 *   invalidates the node and its parent; requests relayout.
 */
void egui_set_visible(GuiCtx *ctx, GuiIdx idx, bool visible)
{
    if (!ctx || !node_alive(ctx, idx)) return;
    uint8_t prev = ctx->nodes[idx].reserved;
    if (visible) ctx->nodes[idx].reserved &= (uint8_t)~EGUI_NODE_HIDDEN;
    else ctx->nodes[idx].reserved |= EGUI_NODE_HIDDEN;
    if (ctx->nodes[idx].reserved != prev) {
        egui_invalidate_node(ctx, idx);
        if (ctx->nodes[idx].parent != EGUI_NULL_IDX) {
            egui_invalidate_node(ctx, ctx->nodes[idx].parent);
        }
        ctx->relayout = true;
    }
}

/**
 * @return true if the node is not hidden (EGUI_NODE_HIDDEN not set).
 */
bool egui_is_visible(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !node_alive(ctx, idx)) return false;
    return (ctx->nodes[idx].reserved & EGUI_NODE_HIDDEN) == 0;
}


/* ------------------------- dirty-rectangle bookkeeping ------------------------- */
/**
 * Mark a screen-space rectangle as dirty so it will be repainted on
 * the next paint pass.  The rectangle is clamped to the screen
 * bounds [0, hal.screen_w-1] x [0, hal.screen_h-1].
 *
 * @param ctx  Context.
 * @param r    Rectangle in absolute screen coordinates.
 * Side effects: merges r into ctx->dirty_rect; sets ctx->has_dirty.
 */
void egui_invalidate(GuiCtx *ctx, GuiRect r)
{
    if (ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) return;
    if (!rect_valid(r)) return;
    if (r.x1 < 0) r.x1 = 0;
    if (r.y1 < 0) r.y1 = 0;
    if (r.x2 >= ctx->hal.screen_w) r.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (r.y2 >= ctx->hal.screen_h) r.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (!rect_valid(r)) return;
    if (!ctx->has_dirty) {
        ctx->dirty_rect = r;
        ctx->has_dirty = true;
    } else {
        rect_merge(&ctx->dirty_rect, r);
    }
}

/**
 * Mark the bounding box of a node as dirty.  No-op if the node has
 * zero or negative dimensions.
 *
 * @param ctx  Context.
 * @param idx  Node whose bounds are invalidated.
 */
void egui_invalidate_node(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return;
    egui_invalidate(ctx, (GuiRect) { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) });
}

/**
 * Flag the context for a full layout pass on the next tick.  The
 * entire screen is marked dirty.
 *
 * @param ctx  Context.
 * @return     Always true (kept for API symmetry).
 * Side effects: ctx->relayout = true; full-screen dirty rect set.
 */
bool egui_request_relayout(GuiCtx *ctx)
{
    ctx->relayout = true;
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    return true;
}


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
    if (!node_alive(ctx, idx)) return EGUI_NULL_IDX;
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
    while (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        const GuiNode *n = &ctx->nodes[idx];
        if (is_interactive_tag(n->tag) || n->on_click) {
            return (n->state & ST_DISABLED) ? EGUI_NULL_IDX : idx;
        }
        idx = n->parent;
    }
    return EGUI_NULL_IDX;
}

/**
 * Clear the currently displayed tooltip and mark its old rect dirty.
 * Safe to call when no tooltip is active.
 *
 * @param ctx  Context.
 * Side effects: ctx->tooltip_node reset; old tooltip rect invalidated.
 */
static void hide_active_tooltip(GuiCtx *ctx)
{
    if (ctx->tooltip_node != EGUI_NULL_IDX) {
        GuiRect tr;
        if (egui_tooltip_rect(ctx, &tr)) egui_invalidate(ctx, tr);
        ctx->tooltip_node = EGUI_NULL_IDX;
    }
    ctx->tooltip_hover_ms = 0;
}

static GuiTabsSlot *find_tabs_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (GuiTabsSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (GuiTabsSlot *)0;
}

static const GuiTabsSlot *find_tabs_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (const GuiTabsSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (const GuiTabsSlot *)0;
}

static GuiListSlot *find_list_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (GuiListSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (GuiListSlot *)0;
}

static const GuiListSlot *find_list_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (const GuiListSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (const GuiListSlot *)0;
}

static GuiListSlot *ensure_list_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LIST) return (GuiListSlot *)0;
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (ls) return ls;
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == EGUI_NULL_IDX) {
            ls = &ctx->lists[i];
            ls->node = idx;
            ls->row_count = 0u;
            ls->col_count = 1u;
            ls->sort_col = -1;
            ls->sort_dir = (uint8_t)EGUI_SORT_NONE;
            ls->resizable = true;
            ls->multi_select = false;
            ls->multi_count = 0u;
            ls->row_height = EGUI_DESKTOP ? 28 : 20;
            ls->header_height = 0;
            ls->headers = (const char *const *)0;
            for (uint8_t c = 0; c < EGUI_LIST_MAX_COLS; c++) ls->col_widths[c] = 0u;
            ls->scroll_y = 0;
            ls->selected_row = -1;
            ls->hover_row = -1;
            ls->get_cell = (GuiListCellFn)0;
            ls->draw_cell = (GuiListDrawCellFn)0;
            ls->on_select = (void (*)(GuiIdx, uint32_t, void *))0;
            ls->on_activate = (void (*)(GuiIdx, uint32_t, void *))0;
            ls->on_header_click = (void (*)(GuiIdx, uint8_t, void *))0;
            return ls;
        }
    }
    return (GuiListSlot *)0;
}

/**
 * Clamp ls->scroll_y to the valid range [0, max_s] computed from
 * the current viewport.  If the viewport cannot be computed (node
 * not laid out yet), scroll_y is clamped to >= 0.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param ls   The list slot.
 */
static void list_clamp_scroll(const GuiCtx *ctx, GuiIdx idx, GuiListSlot *ls)
{
    GuiRect body;
    int32_t max_s = 0;
    if (egui_list_viewport(ctx, idx, &body, &max_s)) {
        if (ls->scroll_y < 0) ls->scroll_y = 0;
        if (ls->scroll_y > max_s) ls->scroll_y = max_s;
    } else if (ls->scroll_y < 0) {
        ls->scroll_y = 0;
    }
}

/**
 * Map a screen y coordinate to a row index in the list body.
 * Accounts for the current scroll offset and the fixed row height.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param ls   The list slot (read-only).
 * @param y    Screen y coordinate.
 * @return     Row index (0-based), or -1 if the point is outside
 *             the list body.
 */
static int32_t list_row_at_y(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls, int16_t y)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_list_viewport(ctx, idx, &body, &max_s)) return -1;
    if (y < body.y1 || y > body.y2 || ls->row_height <= 0 || ls->row_count == 0u) return -1;
    int32_t eff_scroll = ls->scroll_y;
    if (eff_scroll < 0) eff_scroll = 0;
    if (eff_scroll > max_s) eff_scroll = max_s;
    int64_t r = ((int64_t)y - body.y1 + eff_scroll) / ls->row_height;
    if (r < 0 || (uint64_t)r >= ls->row_count) return -1;
    return (int32_t)r;
}

/**
 * Set the list's single-selection row to @p row and fire the
 * on_select callback if it changed.  Out-of-range values are
 * clamped to the last valid row.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param ls   The list slot (mutable).
 * @param row  Row to select, or -1 to clear.
 * Side effects: invalidates the node; fires ls->on_select.
 */
static void list_commit_select(GuiCtx *ctx, GuiIdx idx, GuiListSlot *ls, int32_t row)
{
    if (ls->row_count == 0u || row < 0) {
        row = -1;
    } else if ((uint32_t)row >= ls->row_count) {
        uint32_t last = ls->row_count - 1u;
        row = (last > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)last;
    }
    if (ls->selected_row != row) {
        ls->selected_row = row;
        egui_invalidate_node(ctx, idx);
        if (row >= 0 && ls->on_select) ls->on_select(idx, (uint32_t)row, ctx->user_data);
    }
}

/**
 * Compute the rectangle of the list's header row (the row above
 * the scrollable body).  Returns false if the list has no headers.
 *
 * @param ctx     Context.
 * @param idx     LIST node.
 * @param ls      The list slot (read-only).
 * @param out_hbox  Output: header bounding box.
 * @return          true if a header exists and its rect was computed.
 */
static bool list_header_rect(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls,
                             GuiRect *out_hbox)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!ls || !ls->headers || ls->header_height <= 0) return false;
    if (!egui_list_viewport(ctx, idx, &body, &max_s)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (out_hbox) {
        out_hbox->x1 = body.x1;
        out_hbox->y1 = (int16_t)(n->y + inset);
        out_hbox->x2 = body.x2;
        out_hbox->y2 = (int16_t)(body.y1 - 1);
    }
    return true;
}

/**
 * Determine which column divider under the header is hit by
 * (x,y), for column-resize interaction.  The hit zone extends
 * 3 px on each side of the divider center.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param x    Screen x.
 * @param y    Screen y.
 * @return     Column index (int8_t, -1 = miss), 0-based, for the
 *             divider between column c and c+1.
 */
static int8_t list_hit_header_div(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    GuiRect hbox;
    if (!ls || !ls->resizable || ls->col_count <= 1u) return -1;
    if (!list_header_rect(ctx, idx, ls, &hbox)) return -1;
    if (y < hbox.y1 || y > hbox.y2) return -1;
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    uint8_t cols = egui_list_col_rects(ctx, idx, cx, cw);
    if (cols <= 1u) return -1;
    for (uint8_t c = 0u; c < (uint8_t)(cols - 1u); c++) {
        int16_t div_x = (int16_t)(cx[c] + cw[c]);
        if (x >= (int16_t)(div_x - 3) && x <= (int16_t)(div_x + 3)) return (int8_t)c;
    }
    return -1;
}

/**
 * Determine which header column contains (x,y).
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param x    Screen x.
 * @param y    Screen y.
 * @return     Column index (0-based), or -1.
 */
static int8_t list_hit_header_col(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    GuiRect hbox;
    if (!ls || !list_header_rect(ctx, idx, ls, &hbox)) return -1;
    if (y < hbox.y1 || y > hbox.y2) return -1;
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    uint8_t cols = egui_list_col_rects(ctx, idx, cx, cw);
    for (uint8_t c = 0u; c < cols; c++) {
        if (cw[c] > 0 && x >= cx[c] && x < (int16_t)(cx[c] + cw[c])) return (int8_t)c;
    }
    return -1;
}

/**
 * Apply a column-resize drag: compute the new width of the
 * currently dragged divider and store it in col_widths.  Width is
 * clamped to [24, 2000] px.
 *
 * @param ctx  Context.
 * @param x    Current screen x of the drag.
 * Side effects: updates ctx->lists[list_resize_node].col_widths;
 *   invalidates the list node.
 */
static void list_apply_resize(GuiCtx *ctx, int16_t x)
{
    GuiIdx idx = ctx->list_resize_node;
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (!ls || ctx->list_resize_col < 0 || (uint8_t)ctx->list_resize_col >= ls->col_count) return;
    int32_t nw = (int32_t)ctx->list_resize_start_w + ((int32_t)x - (int32_t)ctx->list_resize_start_x);
    if (nw < 24) nw = 24;
    if (nw > 2000) nw = 2000;
    uint8_t col = (uint8_t)ctx->list_resize_col;
    if (ls->col_widths[col] != (uint16_t)nw) {
        ls->col_widths[col] = (uint16_t)nw;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Remove multi-select entries that are now out of range
 * (row index >= ls->row_count).  Used when row_count shrinks.
 *
 * @param ls  The list slot (mutable).
 * Side effects: compactly rewrites ls->multi_rows[] and updates
 *   ls->multi_count.
 */
static void list_prune_multi(GuiListSlot *ls)
{
    uint16_t out = 0u;
    for (uint16_t i = 0u; i < ls->multi_count; i++) {
        if (ls->multi_rows[i] < ls->row_count) ls->multi_rows[out++] = ls->multi_rows[i];
    }
    ls->multi_count = out;
}

/**
 * Toggle a single row in the multi-select array.  If already
 * present, remove it (memmove shift); if not present and there is
 * room, append it.
 *
 * @param ls   The list slot (mutable).
 * @param row  Row index to toggle.
 */
static void list_toggle_multi_internal(GuiListSlot *ls, uint32_t row)
{
    for (uint16_t i = 0u; i < ls->multi_count; i++) {
        if (ls->multi_rows[i] == row) {
            for (uint16_t j = i; (uint16_t)(j + 1u) < ls->multi_count; j++) {
                ls->multi_rows[j] = ls->multi_rows[j + 1u];
            }
            ls->multi_count--;
            return;
        }
    }
    if (ls->multi_count < EGUI_LIST_MAX_MULTI) ls->multi_rows[ls->multi_count++] = row;
}

static GuiMenubarSlot *find_menubar_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (GuiMenubarSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) return &ctx->menubars[i];
    }
    return (GuiMenubarSlot *)0;
}

static const GuiMenubarSlot *find_menubar_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (const GuiMenubarSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) return &ctx->menubars[i];
    }
    return (const GuiMenubarSlot *)0;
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
    hide_active_tooltip(ctx);
    ctx->spin_hover_part = 0;
    ctx->list_hover_div = -1;
    if (ctx->hovered_node != EGUI_NULL_IDX && node_alive(ctx, ctx->hovered_node)) {
        GuiTabsSlot *old_ts = find_tabs_slot(ctx, ctx->hovered_node);
        if (old_ts) {
            old_ts->hover_tab = -1;
            old_ts->hover_close = -1;
        }
        GuiListSlot *old_ls = find_list_slot(ctx, ctx->hovered_node);
        if (old_ls) old_ls->hover_row = -1;
        GuiMenubarSlot *old_mb = find_menubar_slot(ctx, ctx->hovered_node);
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
    if (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        ctx->nodes[idx].state |= ST_HOVERED;
        egui_invalidate_node(ctx, idx);
    }
}


/* ------------------------- tabs helpers ------------------------- */
/**
 * Compute the natural pixel width (horizontal tabs) or height
 * (vertical tabs) of tab @p t.  For horizontal tabs this is the
 * text width plus horizontal padding and (if closable) the close-
 * button width, clamped to [min_w, 32767].  For vertical tabs it
 * is the line height plus 12 px padding, clamped to min_h.
 *
 * @param ctx       Context.
 * @param ts        The tabs slot (read-only).
 * @param t         Tab index.
 * @param font_size Font size in px used for measurement.
 * @param is_vert   true if tabs are in vertical layout.
 * @return           Natural length in px.
 */
static int16_t tabs_natural_len(const GuiCtx *ctx, const GuiTabsSlot *ts, uint16_t t,
                                uint8_t font_size, bool is_vert)
{
    if (is_vert) {
        int16_t lh = egui_font_line_height(ctx, font_size);
        int16_t h = (int16_t)(lh + 12);
        int16_t min_h = EGUI_DESKTOP ? 28 : 22;
        return (h < min_h) ? min_h : h;
    }
    int16_t tw = 0, th = 0;
    if (ts->labels && t < ts->count && ts->labels[t]) {
        egui_measure_text(ctx, ts->labels[t], font_size, &tw, &th);
    }
    int16_t pad_tab = EGUI_DESKTOP ? 24 : 14;
    int16_t close_w = (ts->flags & EGUI_TABS_CLOSABLE) ? (EGUI_DESKTOP ? 18 : 14) : 0;
    int32_t w = (int32_t)tw + pad_tab + close_w;
    int32_t min_w = EGUI_DESKTOP ? 64 : 44;
    if (w < min_w) w = min_w;
    if (w > 32767) w = 32767;
    return (int16_t)w;
}

/**
 * Adjust ts->scroll_offset so the active tab is fully visible in
 * the scrollable viewport.  Only applies when EGUI_TABS_SCROLLABLE
 * is set and the total tab length exceeds the viewport.
 *
 * @param ctx  Context.
 * @param idx  TABS node.
 * @param ts   The tabs slot (mutable).
 * Side effects: may modify ts->scroll_offset.
 */
static void tabs_ensure_visible(const GuiCtx *ctx, GuiIdx idx, GuiTabsSlot *ts)
{
    if (!ts || ts->count == 0u || !(ts->flags & EGUI_TABS_SCROLLABLE)) return;
    GuiRect vp;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, (GuiRect *)0, (GuiRect *)0, &max_s) || max_s <= 0) {
        ts->scroll_offset = 0;
        return;
    }
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    int32_t vp_len = is_vert ? ((int32_t)vp.y2 - vp.y1 + 1) : ((int32_t)vp.x2 - vp.x1 + 1);
    int32_t pos = 0;
    int32_t tlen = 0;
    for (uint16_t t = 0u; t <= ts->active && t < ts->count; t++) {
        int16_t len = tabs_natural_len(ctx, ts, t, st.font_size, is_vert);
        if (t == ts->active) tlen = len;
        else pos += len;
    }
    int32_t off = ts->scroll_offset;
    if (pos < off) off = pos;
    else if (pos + tlen > off + vp_len) off = pos + tlen - vp_len;
    if (off < 0) off = 0;
    if (off > max_s) off = max_s;
    ts->scroll_offset = (int16_t)off;
}

/**
 * Find which tab (or its close button) is under (x,y).  The tab
 * rects are clipped to the scrollable viewport.
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param x         Screen x.
 * @param y         Screen y.
 * @param out_close Set to true if the hit point is inside the
 *                  close-button rect of the hit tab.
 * @return           Tab index, or -1.
 */
static int16_t tabs_hit_at(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool *out_close)
{
    if (out_close) *out_close = false;
    const GuiTabsSlot *ts = find_tabs_slot_c(ctx, idx);
    if (!ts || ts->count == 0u) return -1;
    GuiRect vp;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, (GuiRect *)0, (GuiRect *)0, (int16_t *)0)) return -1;
    if (x < vp.x1 || x > vp.x2 || y < vp.y1 || y > vp.y2) return -1;
    for (uint16_t i = 0u; i < ts->count; i++) {
        GuiRect tr, cr;
        if (!egui_tabs_item_rect(ctx, idx, i, &tr, &cr)) continue;
        if (tr.x1 < vp.x1) tr.x1 = vp.x1;
        if (tr.y1 < vp.y1) tr.y1 = vp.y1;
        if (tr.x2 > vp.x2) tr.x2 = vp.x2;
        if (tr.y2 > vp.y2) tr.y2 = vp.y2;
        if (tr.x1 <= tr.x2 && tr.y1 <= tr.y2 &&
            x >= tr.x1 && x <= tr.x2 && y >= tr.y1 && y <= tr.y2) {
            if ((ts->flags & EGUI_TABS_CLOSABLE) && cr.x1 <= cr.x2 &&
                x >= cr.x1 && x <= cr.x2 && y >= cr.y1 && y <= cr.y2) {
                if (out_close) *out_close = true;
            }
            return (int16_t)i;
        }
    }
    return -1;
}

/**
 * Show the panel corresponding to the active tab and hide all
 * others.  Only applies when panels are associated via
 * egui_tabs_set_panels.
 *
 * @param ctx  Context.
 * @param ts   The tabs slot (read-only).
 * Side effects: calls egui_set_visible on each panel node.
 */
static void tabs_sync_panels(GuiCtx *ctx, const GuiTabsSlot *ts)
{
    if (!ts || !ts->panels || ts->panel_count == 0) return;
    for (uint16_t i = 0; i < ts->panel_count; i++) {
        if (ts->panels[i] != EGUI_NULL_IDX) {
            egui_set_visible(ctx, ts->panels[i], i == ts->active);
        }
    }
}

/**
 * Set the active tab to @p next, clamp it, sync panel visibility,
 * invalidate the node, and fire the on_change callback if the
 * active tab changed.
 *
 * @param ctx   Context.
 * @param idx   TABS node.
 * @param next  Desired tab index; clamped to [0, count-1].
 * Side effects: invalidates node; fires ts->on_change.
 */
static void tabs_commit_active(GuiCtx *ctx, GuiIdx idx, uint16_t next)
{
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (!ts || ts->count == 0) return;
    if (next >= ts->count) next = (uint16_t)(ts->count - 1);
    bool changed = (ts->active != next);
    ts->active = next;
    tabs_ensure_visible(ctx, idx, ts);
    tabs_sync_panels(ctx, ts);
    egui_invalidate_node(ctx, idx);
    if (changed && ts->on_change) ts->on_change(idx, next, ctx->user_data);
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
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPINBOX) return 0;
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
    if (!node_alive(ctx, idx)) return (GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (GuiRangeSlot *)0;
}

static const GuiRangeSlot *find_range_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (const GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (const GuiRangeSlot *)0;
}

static GuiRangeSlot *ensure_range_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiRangeSlot *s = find_range_slot(ctx, idx);
    if (s) return s;
    if (!node_alive(ctx, idx)) return (GuiRangeSlot *)0;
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
    if (!node_alive(ctx, idx)) return (GuiSelectSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (GuiSelectSlot *)0;
}

static const GuiSelectSlot *find_select_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (const GuiSelectSlot *)0;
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
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return;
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
    return ctx && ((ctx->open_select != EGUI_NULL_IDX && node_alive(ctx, ctx->open_select)) ||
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
    if (!ctx || !node_alive(ctx, idx)) return false;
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
static int16_t menu_item_h(const GuiMenuItem *it)
{
    if (it->flags & EGUI_MENU_SEPARATOR) return 9;
    return EGUI_DESKTOP ? 26 : 20;
}

/**
 * @return true if the menu item can be activated (not disabled and
 *         not a separator).
 */
static bool menu_item_interactive(const GuiMenuItem *it)
{
    return (it->flags & (EGUI_MENU_DISABLED | EGUI_MENU_SEPARATOR)) == 0u;
}

static const GuiMenuItem *menu_level_items(const GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return (const GuiMenuItem *)0;
    return (lv == 0u) ? ctx->menu.items : ctx->menu.sub[lv - 1u].items;
}

/**
 * Return the item count for menu level @p lv.  @return 0 if the
 * menu is closed or the level is out of range.
 */
static uint16_t menu_level_count(const GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return 0u;
    return (lv == 0u) ? ctx->menu.count : ctx->menu.sub[lv - 1u].count;
}

static int16_t *menu_level_hover_ptr(GuiCtx *ctx, uint8_t lv)
{
    if (!ctx || !ctx->menu.open || lv >= ctx->menu.depth) return (int16_t *)0;
    return (lv == 0u) ? &ctx->menu.hover_item : &ctx->menu.sub[lv - 1u].hover_item;
}

/**
 * Find the interactive menu item at a given screen y within the
 * rect for level @p lv.
 *
 * @param ctx  Context.
 * @param lv   Menu level (0-based).
 * @param mr   Rect of the menu level.
 * @param y    Screen y.
 * @return     Item index, or -1.
 */
static int16_t menu_item_at_level(const GuiCtx *ctx, uint8_t lv, GuiRect mr, int16_t y)
{
    const GuiMenuItem *items = menu_level_items(ctx, lv);
    uint16_t cnt = menu_level_count(ctx, lv);
    if (!items || cnt == 0u) return -1;
    int16_t cy = (int16_t)(mr.y1 + 4);
    for (uint16_t i = 0u; i < cnt; i++) {
        int16_t ih = menu_item_h(&items[i]);
        if (y >= cy && y < cy + ih) {
            return menu_item_interactive(&items[i]) ? (int16_t)i : -1;
        }
        cy = (int16_t)(cy + ih);
    }
    return -1;
}

/**
 * Compute the y offset (from the top of the menu level rect) to
 * the start of item @p idx.
 *
 * @param items  Menu items array.
 * @param count  Number of items.
 * @param idx    Item index.
 * @return       Pixel offset.
 */
static int16_t menu_item_y_offset(const GuiMenuItem *items, uint16_t count, uint16_t idx)
{
    int32_t off = 4;
    for (uint16_t i = 0u; i < idx && i < count; i++) {
        off += menu_item_h(&items[i]);
    }
    return (int16_t)off;
}

/**
 * Step the hover index at menu level @p lv by @p dir items,
 * skipping non-interactive items (disabled / separators).  Wraps
 * around.  Invalidates the level rect when the hover changes.
 *
 * @param ctx  Context.
 * @param lv   Menu level.
 * @param dir  Step direction: +1 down, -1 up.
 */
static void menu_step_hover_level(GuiCtx *ctx, uint8_t lv, int32_t dir)
{
    const GuiMenuItem *items = menu_level_items(ctx, lv);
    uint16_t cnt = menu_level_count(ctx, lv);
    int16_t *hp = menu_level_hover_ptr(ctx, lv);
    if (!items || cnt == 0u || !hp) return;
    int32_t cur = *hp;
    if (cur < 0 || cur >= (int32_t)cnt) cur = (dir > 0) ? -1 : (int32_t)cnt;
    for (uint16_t tries = 0u; tries < cnt; tries++) {
        cur = (cur + dir + (int32_t)cnt) % (int32_t)cnt;
        if (menu_item_interactive(&items[cur])) {
            if (*hp != (int16_t)cur) {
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
static void menu_close_from(GuiCtx *ctx, uint8_t from_lv)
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
static void menu_open_sub(GuiCtx *ctx, uint8_t parent_lv, uint16_t item_idx)
{
    if (!egui_menu_is_open(ctx) || (uint8_t)(parent_lv + 1u) >= EGUI_MENU_MAX_DEPTH) return;
    const GuiMenuItem *items = menu_level_items(ctx, parent_lv);
    uint16_t cnt = menu_level_count(ctx, parent_lv);
    if (!items || item_idx >= cnt) return;
    const GuiMenuItem *it = &items[item_idx];
    if (!menu_item_interactive(it) || !it->submenu || it->submenu_count == 0u) return;

    if (ctx->menu.depth > (uint8_t)(parent_lv + 1u) &&
        ctx->menu.sub[parent_lv].parent_item == item_idx &&
        ctx->menu.sub[parent_lv].items == it->submenu) {
        return;
    }
    if (ctx->menu.depth > (uint8_t)(parent_lv + 1u)) {
        menu_close_from(ctx, (uint8_t)(parent_lv + 1u));
    }
    GuiRect pr;
    if (!egui_menu_level_rect(ctx, parent_lv, &pr)) return;
    int16_t sy = (int16_t)(pr.y1 + menu_item_y_offset(items, cnt, item_idx) - 4);
    GuiMenuLevel *sub = &ctx->menu.sub[parent_lv];
    sub->items = it->submenu;
    sub->count = it->submenu_count;
    sub->x = (int16_t)(pr.x2 - 2);
    sub->y = sy;
    sub->hover_item = -1;
    sub->parent_item = item_idx;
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
static void menu_dispatch_pick(GuiCtx *ctx, uint8_t lv, uint16_t item_idx)
{
    const GuiMenuItem *items = menu_level_items(ctx, lv);
    uint16_t cnt = menu_level_count(ctx, lv);
    if (!items || item_idx >= cnt || !menu_item_interactive(&items[item_idx])) return;
    const GuiMenuItem *it = &items[item_idx];
    if (it->submenu && it->submenu_count > 0u && (uint8_t)(lv + 1u) < EGUI_MENU_MAX_DEPTH) {
        menu_open_sub(ctx, lv, item_idx);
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
        const GuiMenubarSlot *mb = find_menubar_slot_c(ctx, owner_bar);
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
static int16_t menubar_hit_item(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiMenubarSlot *mb = find_menubar_slot_c(ctx, idx);
    if (!mb || !mb->menus || mb->count == 0u) return -1;
    for (uint16_t i = 0u; i < mb->count; i++) {
        GuiRect ir;
        if (egui_menubar_item_rect(ctx, idx, i, &ir) && pt_in_rect(ir, x, y)) {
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
static void menu_open_bar_item(GuiCtx *ctx, GuiIdx bar_idx, uint16_t item_idx)
{
    GuiMenubarSlot *mb = find_menubar_slot(ctx, bar_idx);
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
    while (cur != EGUI_NULL_IDX && node_alive(ctx, cur)) {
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
    if (ctx->sb_hover_node != EGUI_NULL_IDX && node_alive(ctx, ctx->sb_hover_node)) {
        egui_invalidate_node(ctx, ctx->sb_hover_node);
    }
    ctx->sb_hover_node = idx;
    ctx->sb_hover_axis = (idx == EGUI_NULL_IDX) ? 0u : axis;
    if (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        egui_invalidate_node(ctx, idx);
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
    if (ctx->split_hover_node != EGUI_NULL_IDX && node_alive(ctx, ctx->split_hover_node)) {
        egui_invalidate_node(ctx, ctx->split_hover_node);
    }
    ctx->split_hover_node = idx;
    if (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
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
            int16_t item = menu_item_at_level(ctx, (uint8_t)lv, mr, y);
            int16_t *hp = menu_level_hover_ptr(ctx, (uint8_t)lv);
            if (hp && *hp != item) {
                *hp = item;
                egui_invalidate(ctx, mr);
            }
            const GuiMenuItem *items = menu_level_items(ctx, (uint8_t)lv);
            uint16_t cnt = menu_level_count(ctx, (uint8_t)lv);
            if (item >= 0 && (uint16_t)item < cnt && items[item].submenu &&
                items[item].submenu_count > 0u && (uint8_t)(lv + 1) < EGUI_MENU_MAX_DEPTH) {
                menu_open_sub(ctx, (uint8_t)lv, (uint16_t)item);
            } else if ((uint8_t)(lv + 1) < ctx->menu.depth) {
                menu_close_from(ctx, (uint8_t)(lv + 1));
            }
            break;
        }
        if (!in_any) {
            if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                int16_t bi = menubar_hit_item(ctx, ctx->menu.owner_menubar, x, y);
                if (bi >= 0 && bi != ctx->menu.owner_bar_idx) {
                    menu_open_bar_item(ctx, ctx->menu.owner_menubar, (uint16_t)bi);
                    set_sb_hover(ctx, EGUI_NULL_IDX, 0u);
                    set_hover(ctx, ctx->menu.owner_menubar);
                    return;
                }
            }
            if (depth > 0u) {
                uint8_t top = (uint8_t)(depth - 1u);
                int16_t *hp = menu_level_hover_ptr(ctx, top);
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
    if (ctx->list_resize_node != EGUI_NULL_IDX && node_alive(ctx, ctx->list_resize_node)) {
        list_apply_resize(ctx, x);
        return;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX && node_alive(ctx, ctx->split_drag_node)) {
        egui__splitter_drag_move(ctx, x, y);
        return;
    }
    if (ctx->sb_drag_node != EGUI_NULL_IDX && node_alive(ctx, ctx->sb_drag_node)) {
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
    if (ctx->open_select != EGUI_NULL_IDX && node_alive(ctx, ctx->open_select)) {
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
        GuiTabsSlot *ts = find_tabs_slot(ctx, hit);
        bool on_close = false;
        int16_t ti = tabs_hit_at(ctx, hit, x, y, &on_close);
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
        GuiListSlot *ls = find_list_slot(ctx, hit);
        int32_t hr = ls ? list_row_at_y(ctx, hit, ls, y) : -1;
        int8_t hd = list_hit_header_div(ctx, hit, x, y);
        if (ctx->list_hover_div != hd) {
            ctx->list_hover_div = hd;
            egui_invalidate_node(ctx, hit);
        }
        if (ls && ls->hover_row != hr) {
            ls->hover_row = hr;
            egui_invalidate_node(ctx, hit);
        }
    } else if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_MENUBAR) {
        GuiMenubarSlot *mb = find_menubar_slot(ctx, hit);
        int16_t bi = mb ? menubar_hit_item(ctx, hit, x, y) : -1;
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
    hide_active_tooltip(ctx);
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
    if (ctx->list_resize_node != EGUI_NULL_IDX && node_alive(ctx, ctx->list_resize_node)) {
        return EGUI_CURSOR_RESIZE_H;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX && node_alive(ctx, ctx->split_drag_node)) {
        uint8_t orient = EGUI_SPLIT_HORIZONTAL;
        egui__splitter_defaults(ctx, ctx->split_drag_node, &orient, (int16_t *)0,
                                (int16_t *)0, (int16_t *)0, (int16_t *)0);
        return (orient == EGUI_SPLIT_VERTICAL) ? EGUI_CURSOR_RESIZE_V : EGUI_CURSOR_RESIZE_H;
    }
    if (ctx->split_hover_node != EGUI_NULL_IDX && node_alive(ctx, ctx->split_hover_node) &&
        !(ctx->nodes[ctx->split_hover_node].state & ST_DISABLED)) {
        uint8_t orient = EGUI_SPLIT_HORIZONTAL;
        egui__splitter_defaults(ctx, ctx->split_hover_node, &orient, (int16_t *)0,
                                (int16_t *)0, (int16_t *)0, (int16_t *)0);
        return (orient == EGUI_SPLIT_VERTICAL) ? EGUI_CURSOR_RESIZE_V : EGUI_CURSOR_RESIZE_H;
    }
    if (!node_alive(ctx, ctx->hovered_node)) return EGUI_CURSOR_DEFAULT;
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
    if (ctx->focused_node != EGUI_NULL_IDX && node_alive(ctx, ctx->focused_node)) {
        ctx->nodes[ctx->focused_node].state &= (uint8_t)~ST_FOCUSED;
        egui_invalidate_node(ctx, ctx->focused_node);
    }
    ctx->focused_node = idx;
    if (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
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
    if (!node_alive(ctx, idx)) return (GuiInputSlot *)0;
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
    if (!node_alive(ctx, idx)) return (const GuiInputSlot *)0;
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
    if (!node_alive(ctx, idx)) return false;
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
    if (!node_alive(ctx, idx)) return EGUI_NULL_IDX;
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
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (n->tag == TAG_CHECKBOX || n->tag == TAG_SWITCH) {
        egui_toggle_state(ctx, idx, ST_CHECKED);
    } else if (n->tag == TAG_RADIO) {
        if (n->parent != EGUI_NULL_IDX && node_alive(ctx, n->parent)) {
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
                    int16_t item = menu_item_at_level(ctx, (uint8_t)hit_lv, hit_mr, y);
                    int16_t *hp = menu_level_hover_ptr(ctx, (uint8_t)hit_lv);
                    if (hp) *hp = item;
                    egui_invalidate(ctx, hit_mr);
                    return;
                }
                if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                    int16_t bi = menubar_hit_item(ctx, ctx->menu.owner_menubar, x, y);
                    if (bi == ctx->menu.owner_bar_idx) {
                        egui_menu_close(ctx);
                        ctx->touch_active = true;
                        ctx->touch_node = EGUI_NULL_IDX;
                        return;
                    }
                    if (bi >= 0) {
                        menu_open_bar_item(ctx, ctx->menu.owner_menubar, (uint16_t)bi);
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
                int16_t item = menu_item_at_level(ctx, (uint8_t)hit_lv, hit_mr, y);
                int16_t *hp = menu_level_hover_ptr(ctx, (uint8_t)hit_lv);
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
            int16_t pick = menu_item_at_level(ctx, (uint8_t)hit_lv, hit_mr, y);
            if (pick >= 0) menu_dispatch_pick(ctx, (uint8_t)hit_lv, (uint16_t)pick);
            return;
        }
        if (ctx->menu.owner_menubar != EGUI_NULL_IDX &&
            menubar_hit_item(ctx, ctx->menu.owner_menubar, x, y) >= 0) {
            return;
        }
        egui_menu_close(ctx);
        return;
    }
    if (egui__autocomplete_touch(ctx, x, y, pressed)) return;
    if (egui__combobox_popup_touch(ctx, x, y, pressed)) return;
    if (ctx->open_select != EGUI_NULL_IDX && node_alive(ctx, ctx->open_select)) {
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
        hide_active_tooltip(ctx);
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
                int8_t hdiv = list_hit_header_div(ctx, hit, x, y);
                if (hdiv >= 0) {
                    GuiListSlot *ls = find_list_slot(ctx, hit);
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
                if (ctx->pressed_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pressed_node)) {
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
            if (ctx->list_resize_node != EGUI_NULL_IDX && node_alive(ctx, ctx->list_resize_node)) {
                list_apply_resize(ctx, x);
                return;
            }
            if (ctx->split_drag_node != EGUI_NULL_IDX && node_alive(ctx, ctx->split_drag_node)) {
                egui__splitter_drag_move(ctx, x, y);
                return;
            }
            if (ctx->sb_drag_node != EGUI_NULL_IDX && node_alive(ctx, ctx->sb_drag_node)) {
                scrollbar_apply_pos(ctx, ctx->sb_drag_node, ctx->sb_drag_axis,
                                    ctx->sb_drag_axis ? x : y, ctx->sb_drag_offset);
                return;
            }
            if (ctx->pv_drag_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pv_drag_node)) {
                if (egui__pageview_drag_move(ctx, ctx->pv_drag_node, x, y)) {
                    ctx->touch_node = EGUI_NULL_IDX;
                    if (ctx->pressed_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pressed_node)) {
                        ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                        egui_invalidate_node(ctx, ctx->pressed_node);
                    }
                    ctx->pressed_node = EGUI_NULL_IDX;
                    return;
                }
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_SLIDER) {
                slider_update_from_x(ctx, ctx->touch_node, x, false);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_COLORPICKER) {
                egui__colorpicker_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ARC) {
                egui__arc_touch_at(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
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
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_TEXTAREA) {
                egui__textarea_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_RICHTEXT) {
                if (egui__richtext_touch_drag(ctx, ctx->touch_node, x, y)) {
                    return;
                }
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_DOCVIEW) {
                if (egui__docview_touch_drag(ctx, ctx->touch_node, x, y)) {
                    return;
                }
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_KEYBOARD) {
                egui__keyboard_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            if (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                ctx->nodes[ctx->touch_node].tag == TAG_ROLLER) {
                egui__roller_touch_drag(ctx, ctx->touch_node, x, y);
                return;
            }
            GuiIdx want = (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                           !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                           hit == ctx->touch_node)
                              ? ctx->touch_node
                              : EGUI_NULL_IDX;
            if (ctx->pressed_node != want) {
                if (ctx->pressed_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pressed_node)) {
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
        if (node_alive(ctx, old_lr)) egui_invalidate_node(ctx, old_lr);
        return;
    }
    if (ctx->split_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sp = ctx->split_drag_node;
        ctx->split_drag_node = EGUI_NULL_IDX;
        ctx->split_drag_offset = 0;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (node_alive(ctx, old_sp)) egui_invalidate_node(ctx, old_sp);
        return;
    }
    if (ctx->sb_drag_node != EGUI_NULL_IDX) {
        GuiIdx old_sb = ctx->sb_drag_node;
        ctx->sb_drag_node = EGUI_NULL_IDX;
        ctx->sb_drag_axis = 0u;
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
        if (node_alive(ctx, old_sb)) egui_invalidate_node(ctx, old_sb);
        return;
    }
    if (ctx->pv_drag_node != EGUI_NULL_IDX) {
        GuiIdx pv = ctx->pv_drag_node;
        ctx->pv_drag_node = EGUI_NULL_IDX;
        if (node_alive(ctx, pv) && egui__pageview_drag_end(ctx, pv)) {
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->touch_active = false;
            if (ctx->pressed_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pressed_node)) {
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
        if (node_alive(ctx, p)) {
            ctx->nodes[p].state &= (uint8_t)~ST_PRESSED;
            egui_invalidate_node(ctx, p);
        }
    }
    if (target != EGUI_NULL_IDX && node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        ctx->nodes[target].tag == TAG_KEYBOARD) {
        egui__keyboard_touch_up(ctx, target, x, y, hit == target);
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        ctx->nodes[target].tag == TAG_ROLLER) {
        egui__roller_touch_up(ctx, target, x, y, hit == target);
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) &&
        ctx->nodes[target].tag == TAG_COLORPICKER) {
        egui__colorpicker_touch_up(ctx, target);
        if (hit == target && ctx->nodes[target].on_click) {
            ctx->nodes[target].on_click(target, ctx->user_data);
        }
    } else if (target != EGUI_NULL_IDX && node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) && hit == target) {
        if (ctx->nodes[target].tag == TAG_SELECT) {
            open_select_popup(ctx, target);
        } else if (ctx->nodes[target].tag == TAG_TABS) {
            GuiTabsSlot *ts = find_tabs_slot(ctx, target);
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
                int16_t ti = tabs_hit_at(ctx, target, x, y, &on_close);
                if (ti >= 0) {
                    if (on_close && ts && (ts->flags & EGUI_TABS_CLOSABLE)) {
                        if (ts->on_close) ts->on_close(target, (uint16_t)ti, ctx->user_data);
                    } else {
                        tabs_commit_active(ctx, target, (uint16_t)ti);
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
            GuiListSlot *ls = find_list_slot(ctx, target);
            if (ls) {
                int8_t hcol = list_hit_header_col(ctx, target, x, y);
                if (hcol >= 0) {
                    if (ls->on_header_click) {
                        ls->on_header_click(target, (uint8_t)hcol, ctx->user_data);
                    }
                } else {
                    int32_t r = list_row_at_y(ctx, target, ls, y);
                    if (r >= 0) {
                        if (ls->multi_select) {
                            list_toggle_multi_internal(ls, (uint32_t)r);
                            ls->selected_row = r;
                            egui_invalidate_node(ctx, target);
                            if (ls->on_select) {
                                ls->on_select(target, (uint32_t)r, ctx->user_data);
                            }
                        } else {
                            list_commit_select(ctx, target, ls, r);
                        }
                    }
                }
            }
            if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
        } else if (ctx->nodes[target].tag == TAG_MENUBAR) {
            int16_t bi = menubar_hit_item(ctx, target, x, y);
            if (bi >= 0) menu_open_bar_item(ctx, target, (uint16_t)bi);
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


/* ------------------------- focusability ------------------------- */
/**
 * Walk the parent chain from @p idx to find the nearest ancestor
 * (including idx itself) that is a MODAL, POPOVER, or DRAWER.
 *
 * @param ctx  Context.
 * @param idx  Node to start from.
 * @return      Overlay ancestor, or EGUI_NULL_IDX.
 */
static GuiIdx node_overlay_ancestor(const GuiCtx *ctx, GuiIdx idx)
{
    for (GuiIdx cur = idx; cur != EGUI_NULL_IDX && node_alive(ctx, cur); cur = ctx->nodes[cur].parent) {
        uint8_t t = ctx->nodes[cur].tag;
        if (t == TAG_MODAL || t == TAG_POPOVER || t == TAG_DRAWER) return cur;
    }
    return EGUI_NULL_IDX;
}

/**
 * Walk the parent chain to check whether any ancestor (or the node
 * itself) is free, hidden, or has display:none.  Used to gate
 * focus and hit-testing.
 *
 * @param ctx  Context.
 * @param idx  Node to check.
 * @return     true if any ancestor hides the node.
 */
static bool ancestor_hidden(const GuiCtx *ctx, GuiIdx idx)
{
    for (GuiIdx cur = idx; cur != EGUI_NULL_IDX && node_alive(ctx, cur); cur = ctx->nodes[cur].parent) {
        const GuiNode *cn = &ctx->nodes[cur];
        if (cn->reserved & EGUI_NODE_FREE) return true;
        if (cn->reserved & EGUI_NODE_HIDDEN) return true;
        CssComputed cst;
        egui_resolve_style(ctx, cn, &cst);
        if (cst.display == 1) return true;
    }
    return false;
}

/**
 * Public wrapper around ancestor_hidden for cross-TU access.
 */
bool egui__ancestor_hidden(const GuiCtx *ctx, GuiIdx idx)
{
    return ancestor_hidden(ctx, idx);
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
    if (!node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (!is_interactive_tag(n->tag)) return false;
    if (n->tag == TAG_KEYBOARD) return false;
    if (n->tag == TAG_ARC && egui__arc_is_readonly(ctx, idx)) return false;
    if (idx != ctx->root && n->parent == EGUI_NULL_IDX) return false;
    if (n->w <= 0 || n->h <= 0) return false;
    if (n->state & ST_DISABLED) return false;
    if (ancestor_hidden(ctx, idx)) return false;
    GuiIdx ov = node_overlay_ancestor(ctx, idx);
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
        const GuiMenuItem *items = menu_level_items(ctx, top);
        uint16_t cnt = menu_level_count(ctx, top);
        int16_t *hp = menu_level_hover_ptr(ctx, top);
        if (key == EGUI_KEY_DOWN) {
            menu_step_hover_level(ctx, top, 1);
        } else if (key == EGUI_KEY_UP) {
            menu_step_hover_level(ctx, top, -1);
        } else if (key == EGUI_KEY_HOME) {
            if (hp) *hp = -1;
            menu_step_hover_level(ctx, top, 1);
        } else if (key == EGUI_KEY_END) {
            if (hp) *hp = (int16_t)cnt;
            menu_step_hover_level(ctx, top, -1);
        } else if (key == EGUI_KEY_RIGHT) {
            int16_t hi = hp ? *hp : -1;
            if (items && hi >= 0 && (uint16_t)hi < cnt && items[hi].submenu &&
                items[hi].submenu_count > 0u && (uint8_t)(top + 1u) < EGUI_MENU_MAX_DEPTH) {
                menu_open_sub(ctx, top, (uint16_t)hi);
                menu_step_hover_level(ctx, (uint8_t)(top + 1u), 1);
            } else if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                const GuiMenubarSlot *mb = find_menubar_slot_c(ctx, ctx->menu.owner_menubar);
                if (mb && mb->count > 1u && ctx->menu.owner_bar_idx >= 0) {
                    uint16_t nxt = (uint16_t)((ctx->menu.owner_bar_idx + 1) % (int16_t)mb->count);
                    menu_open_bar_item(ctx, ctx->menu.owner_menubar, nxt);
                }
            }
        } else if (key == EGUI_KEY_LEFT) {
            if (top > 0u) {
                menu_close_from(ctx, top);
            } else if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
                const GuiMenubarSlot *mb = find_menubar_slot_c(ctx, ctx->menu.owner_menubar);
                if (mb && mb->count > 1u && ctx->menu.owner_bar_idx >= 0) {
                    uint16_t prv = (uint16_t)((ctx->menu.owner_bar_idx + (int16_t)mb->count - 1) %
                                              (int16_t)mb->count);
                    menu_open_bar_item(ctx, ctx->menu.owner_menubar, prv);
                }
            }
        } else if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
            int16_t hi = hp ? *hp : -1;
            if (items && hi >= 0 && (uint16_t)hi < cnt && menu_item_interactive(&items[hi])) {
                if (items[hi].submenu && items[hi].submenu_count > 0u &&
                    (uint8_t)(top + 1u) < EGUI_MENU_MAX_DEPTH) {
                    menu_open_sub(ctx, top, (uint16_t)hi);
                    menu_step_hover_level(ctx, (uint8_t)(top + 1u), 1);
                } else {
                    menu_dispatch_pick(ctx, top, (uint16_t)hi);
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
        GuiTabsSlot *ts = find_tabs_slot(ctx, f);
        if (!ts || ts->count == 0) return;
        if (key == EGUI_KEY_LEFT || key == EGUI_KEY_UP) {
            uint16_t prev = (ts->active > 0) ? (uint16_t)(ts->active - 1) : 0;
            tabs_commit_active(ctx, f, prev);
        } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_DOWN) {
            uint16_t next = (uint16_t)(ts->active + 1);
            if (next >= ts->count) next = (uint16_t)(ts->count - 1);
            tabs_commit_active(ctx, f, next);
        } else if (key == EGUI_KEY_HOME) {
            tabs_commit_active(ctx, f, 0);
        } else if (key == EGUI_KEY_END) {
            tabs_commit_active(ctx, f, (uint16_t)(ts->count - 1));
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
        GuiListSlot *ls = find_list_slot(ctx, f);
        if (!ls || ls->row_count == 0u) return;
        if (key == EGUI_KEY_SPACE && ls->multi_select) {
            if (ls->selected_row >= 0 && (uint32_t)ls->selected_row < ls->row_count) {
                list_toggle_multi_internal(ls, (uint32_t)ls->selected_row);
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
        list_commit_select(ctx, f, ls, next);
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
        for (GuiIdx cur = ctx->focused_node; cur != EGUI_NULL_IDX && node_alive(ctx, cur);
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
    while (cur != EGUI_NULL_IDX && node_alive(ctx, cur)) {
        if (ctx->nodes[cur].tag == TAG_TABS) {
            GuiTabsSlot *ts = find_tabs_slot(ctx, cur);
            if (ts && (ts->flags & EGUI_TABS_SCROLLABLE) != 0u) {
                int16_t d = (dy != 0) ? dy : dx;
                int16_t prev = ts->scroll_offset;
                egui_tabs_set_scroll(ctx, cur, (int16_t)(prev + d));
                if (ts->scroll_offset != prev) return;
            }
        }
        if (ctx->nodes[cur].tag == TAG_LIST && dy != 0) {
            GuiListSlot *ls = find_list_slot(ctx, cur);
            if (ls) {
                int32_t prev = ls->scroll_y;
                egui_list_set_scroll(ctx, cur, prev + dy);
                if (ls->scroll_y != prev) return;
            }
        }
        if (ctx->nodes[cur].tag == TAG_TREE && dy != 0) {
            int32_t prev = egui_tree_get_scroll(ctx, cur);
            egui_tree_set_scroll(ctx, cur, prev + dy);
            if (egui_tree_get_scroll(ctx, cur) != prev) return;
        }
        if (ctx->nodes[cur].tag == TAG_TEXTAREA && dy != 0) {
            int32_t prev = egui_textarea_get_scroll(ctx, cur);
            egui_textarea_set_scroll(ctx, cur, prev + dy);
            if (egui_textarea_get_scroll(ctx, cur) != prev) return;
        }
        if (ctx->nodes[cur].tag == TAG_GRIDVIEW && dy != 0) {
            int32_t prev = egui_gridview_get_scroll(ctx, cur);
            egui_gridview_set_scroll(ctx, cur, prev + dy);
            if (egui_gridview_get_scroll(ctx, cur) != prev) return;
        }
        if (ctx->nodes[cur].tag == TAG_DOCVIEW && dy != 0) {
            int32_t prev = egui_docview_get_scroll(ctx, cur);
            egui_docview_set_scroll(ctx, cur, prev + dy);
            if (egui_docview_get_scroll(ctx, cur) != prev) return;
        }
        if (ctx->nodes[cur].tag == TAG_ROLLER && dy != 0) {
            if (egui__roller_wheel(ctx, cur, dy)) return;
        }
        if (ctx->nodes[cur].tag == TAG_ARC && dy != 0) {
            if (egui__arc_wheel(ctx, cur, dy)) return;
        }
        if (scroll_node_by(ctx, cur, dx, dy)) return;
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
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_INPUT || !buf || cap == 0) {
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
    if (ctx->focused_node != EGUI_NULL_IDX && node_alive(ctx, ctx->focused_node) &&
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
    if (f == EGUI_NULL_IDX || !node_alive(ctx, f)) return false;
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
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return false;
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
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return;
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
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SELECT) return false;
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
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SELECT) return;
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
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_IMAGE) return false;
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
    if (!ctx || !node_alive(ctx, idx)) return (const GuiImage *)0;
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        if (ctx->images[i].node == idx) return ctx->images[i].img;
    }
    return (const GuiImage *)0;
}


/* ------------------------- modal dialog ------------------------- */
/**
 * @return true if a modal dialog is currently open and its node is
 *         alive.
 */
bool egui_modal_is_open(const GuiCtx *ctx)
{
    if (!ctx || ctx->modal.node == EGUI_NULL_IDX) return false;
    if (!node_alive(ctx, ctx->modal.node)) return false;
    return ctx->nodes[ctx->modal.node].tag == TAG_MODAL;
}

/**
 * Open a modal dialog.  The modal node must have tag TAG_MODAL.
 * All open popups are closed; the current focus is saved and the
 * first focusable node inside the modal receives focus.  The
 * entire tree is re-laid-out and the full screen is invalidated.
 *
 * @param ctx             Context.
 * @param modal_node      The MODAL node to open.
 * @param dismiss_backdrop  true if tapping the backdrop closes it.
 * @param on_close        Callback fired when the modal is closed.
 * Side effects: closes popups; re-layouts; sets focus; invalidates
 *   full screen.
 */
void egui_modal_open(GuiCtx *ctx, GuiIdx modal_node, bool dismiss_backdrop,
                     void (*on_close)(GuiIdx modal_node, void *user))
{
    if (!ctx || !node_alive(ctx, modal_node) || ctx->nodes[modal_node].tag != TAG_MODAL) return;
    if (egui_has_open_popup(ctx)) close_all_popups(ctx);
    hide_active_tooltip(ctx);
    set_hover(ctx, EGUI_NULL_IDX);
    if (ctx->modal.node != modal_node) {
        ctx->modal.prev_focus = ctx->focused_node;
    }
    ctx->modal.node = modal_node;
    ctx->modal.dismiss_backdrop = dismiss_backdrop;
    ctx->modal.on_close = on_close;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    GuiIdx first = egui_focus_next_from(ctx, EGUI_NULL_IDX);
    set_focus(ctx, first);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

/**
 * Close the open modal dialog.  Focus is restored to the node that
 * was focused before the modal opened (if still focusable).  The
 * on_close callback is fired.  The full screen is re-laid-out.
 *
 * @param ctx  Context.
 * Side effects: restores focus; re-layouts; fires on_close;
 *   invalidates full screen.
 */
void egui_modal_close(GuiCtx *ctx)
{
    if (!egui_modal_is_open(ctx)) return;
    if (egui_has_open_popup(ctx)) close_all_popups(ctx);
    hide_active_tooltip(ctx);
    set_hover(ctx, EGUI_NULL_IDX);
    GuiIdx closed = ctx->modal.node;
    GuiIdx prev_f = ctx->modal.prev_focus;
    void (*cb)(GuiIdx, void *) = ctx->modal.on_close;
    ctx->modal.node = EGUI_NULL_IDX;
    ctx->modal.prev_focus = EGUI_NULL_IDX;
    ctx->modal.on_close = (void (*)(GuiIdx, void *))0;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->root != EGUI_NULL_IDX) egui_layout(ctx);
    set_focus(ctx, is_focusable(ctx, prev_f) ? prev_f : EGUI_NULL_IDX);
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(closed, ctx->user_data);
}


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
    int16_t w = (int16_t)(8 + gutter_l + max_w + mid_sc + gutter_r);
    if (w < min_w) w = min_w;
    if (w > cap_w) w = cap_w;
    if (w > sw - 8) w = (int16_t)(sw - 8);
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
    if (egui_has_open_popup(ctx)) close_all_popups(ctx);
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
    hide_active_tooltip(ctx);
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
    for (uint8_t lv = 0u; lv < (uint8_t)(EGUI_MENU_MAX_DEPTH - 1u); lv++) {
        ctx->menu.sub[lv].items = (const GuiMenuItem *)0;
        ctx->menu.sub[lv].count = 0u;
        ctx->menu.sub[lv].hover_item = -1;
        ctx->menu.sub[lv].parent_item = 0u;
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
        GuiMenubarSlot *mb = find_menubar_slot(ctx, ctx->menu.owner_menubar);
        if (mb) mb->open_idx = -1;
        if (node_alive(ctx, ctx->menu.owner_menubar)) {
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
    for (uint8_t lv = 0u; lv < (uint8_t)(EGUI_MENU_MAX_DEPTH - 1u); lv++) {
        ctx->menu.sub[lv].items = (const GuiMenuItem *)0;
        ctx->menu.sub[lv].count = 0u;
        ctx->menu.sub[lv].x = 0;
        ctx->menu.sub[lv].y = 0;
        ctx->menu.sub[lv].hover_item = -1;
        ctx->menu.sub[lv].parent_item = 0u;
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
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_MENUBAR) return false;
    GuiMenubarSlot *mb = find_menubar_slot(ctx, idx);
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
    const GuiMenubarSlot *mb = find_menubar_slot_c(ctx, idx);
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
        int16_t tw = 0, th = 0;
        if (mb->menus[i].label) {
            egui_measure_text(ctx, mb->menus[i].label, st.font_size, &tw, &th);
        }
        int16_t iw = (int16_t)(tw + pad_item);
        if (i == menu_idx) {
            int16_t x2 = (int16_t)(cx + iw - 1);
            if (x2 > x_lim) x2 = x_lim;
            if (cx > x2) return false;
            *out_rect = (GuiRect) { cx, y1, x2, y2 };
            return true;
        }
        cx = (int16_t)(cx + iw + 2);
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
    if (egui_has_open_popup(ctx)) close_all_popups(ctx);
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
    GuiIdx hit = egui_hit_test(ctx, x, y);
    if (ctx->on_context_menu) ctx->on_context_menu(hit, x, y, ctx->user_data);
}


/* ------------------------- tooltip & toast ------------------------- */
/**
 * Set or clear the tooltip text for a node.  Passing NULL or an
 * empty string clears the tooltip.  If the tooltip is currently
 * displayed, its old rect is invalidated.
 *
 * @param ctx   Context.
 * @param idx   Node to attach the tooltip to.
 * @param text  Tooltip string, or NULL to clear.
 * @return      true on success.
 */
bool egui_set_tooltip(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    if (!ctx || !node_alive(ctx, idx)) return false;
    GuiTooltipSlot *slot = (GuiTooltipSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TOOLTIPS; i++) {
        if (ctx->tooltips[i].node == idx) {
            slot = &ctx->tooltips[i];
            break;
        }
        if (!slot && ctx->tooltips[i].node == EGUI_NULL_IDX) slot = &ctx->tooltips[i];
    }
    if (!slot) return false;
    if (!text || !text[0]) {
        if (ctx->tooltip_node == idx) hide_active_tooltip(ctx);
        slot->node = EGUI_NULL_IDX;
        slot->text = (const char *)0;
        return true;
    }
    slot->node = idx;
    slot->text = text;
    if (ctx->tooltip_node == idx) {
        GuiRect tr;
        if (egui_tooltip_rect(ctx, &tr)) egui_invalidate(ctx, tr);
    }
    return true;
}

const char *egui_get_tooltip(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !node_alive(ctx, idx)) return (const char *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TOOLTIPS; i++) {
        if (ctx->tooltips[i].node == idx) return ctx->tooltips[i].text;
    }
    return (const char *)0;
}

/**
 * Compute the screen-space rect of the currently displayed
 * tooltip.  The tooltip is positioned just below the anchor node
 * (or above if there is not enough room), clamped to the screen
 * with a 4-px margin.  Text is wrapped at 240 px max width
 * (or screen_w - 24 if the screen is narrower).
 *
 * @param ctx      Context.
 * @param out_rect Output: tooltip rect.
 * @return         true if a valid rect was computed.
 */
bool egui_tooltip_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    if (!ctx || !out_rect || !node_alive(ctx, ctx->tooltip_node)) return false;
    const char *txt = egui_get_tooltip(ctx, ctx->tooltip_node);
    if (!txt || !txt[0]) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw <= 16 || sh <= 16) return false;

    int16_t max_text_w = (sw - 24 < 240) ? (int16_t)(sw - 24) : 240;
    if (max_text_w < 60) max_text_w = 60;
    int16_t tw = 0, th = 0;
    egui_measure_text_wrapped(ctx, txt, 12, max_text_w, &tw, &th);
    int16_t w = (int16_t)(tw + 16);
    int16_t h = (int16_t)(th + 10);

    const GuiNode *anchor = &ctx->nodes[ctx->tooltip_node];
    int16_t x = anchor->x;
    int16_t y = (int16_t)(anchor->y + anchor->h + 6);
    if (y + h > sh - 4 && anchor->y - 6 - h >= 4) {
        y = (int16_t)(anchor->y - 6 - h);
    }
    if (x + w > sw - 4) x = (int16_t)(sw - 4 - w);
    if (x < 4) x = 4;
    if (y + h > sh - 4) y = (int16_t)(sh - 4 - h);
    if (y < 4) y = 4;
    *out_rect = (GuiRect) { x, y, (int16_t)(x + w - 1), (int16_t)(y + h - 1) };
    return true;
}

/**
 * Show a toast notification with a message and kind (INFO,
 * SUCCESS, WARNING, ERROR).  The message is copied into the
 * context's toast buffer (truncated to fit).  If a toast is
 * already visible, its old rect is invalidated.
 *
 * @param ctx         Context.
 * @param msg         Message string (NUL-terminated).
 * @param kind        Toast kind.
 * @param duration_ms How long the toast stays visible (ms).
 * Side effects: invalidates old and new toast rects.
 */
void egui_toast_show(GuiCtx *ctx, const char *msg, GuiToastKind kind, uint32_t duration_ms)
{
    if (!ctx) return;
    if (ctx->toast.visible) {
        GuiRect old_r;
        if (egui_toast_rect(ctx, &old_r)) egui_invalidate(ctx, old_r);
    }
    if (!msg || !msg[0]) {
        ctx->toast.visible = false;
        ctx->toast.remaining_ms = 0;
        ctx->toast.text[0] = '\0';
        return;
    }
    uint16_t i = 0;
    while (msg[i] && i < sizeof(ctx->toast.text) - 1u) {
        ctx->toast.text[i] = msg[i];
        i++;
    }
    ctx->toast.text[i] = '\0';
    ctx->toast.kind = (uint8_t)kind;
    ctx->toast.remaining_ms = duration_ms;
    ctx->toast.visible = true;
    GuiRect new_r;
    if (egui_toast_rect(ctx, &new_r)) egui_invalidate(ctx, new_r);
}

/**
 * Dismiss the current toast, invalidating its rect.
 *
 * @param ctx  Context.
 */
void egui_toast_hide(GuiCtx *ctx)
{
    if (!ctx || !ctx->toast.visible) return;
    GuiRect r;
    if (egui_toast_rect(ctx, &r)) egui_invalidate(ctx, r);
    ctx->toast.visible = false;
    ctx->toast.remaining_ms = 0;
}

/**
 * @return true if a toast is currently displayed.
 */
bool egui_toast_is_visible(const GuiCtx *ctx)
{
    return ctx && ctx->toast.visible && ctx->toast.text[0] != '\0';
}

/**
 * Compute the screen-space rect of the current toast.  The toast
 * is centred horizontally and anchored 16 px from the bottom edge.
 * Text is wrapped at 320 px max width (or screen_w - 48 if
 * narrower).
 *
 * @param ctx      Context.
 * @param out_rect Output: toast rect.
 * @return         true if a valid rect was computed.
 */
bool egui_toast_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    if (!ctx || !out_rect || !egui_toast_is_visible(ctx)) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw <= 20 || sh <= 20) return false;

    int16_t max_tw = (sw - 48 < 320) ? (int16_t)(sw - 48) : 320;
    if (max_tw < 80) max_tw = 80;
    int16_t tw = 0, th = 0;
    egui_measure_text_wrapped(ctx, ctx->toast.text, 13, max_tw, &tw, &th);
    int16_t w = (int16_t)(tw + 32);
    int16_t h = (int16_t)(th + 16);
    if (w > sw - 16) w = (int16_t)(sw - 16);
    if (h > sh - 16) h = (int16_t)(sh - 16);

    int16_t x = (int16_t)((sw - w) / 2);
    int16_t y = (int16_t)(sh - 16 - h);
    if (x < 4) x = 4;
    if (y < 4) y = 4;
    *out_rect = (GuiRect) { x, y, (int16_t)(x + w - 1), (int16_t)(y + h - 1) };
    return true;
}


/* ------------------------- animation ------------------------- */
/**
 * Evaluate an easing curve.  All intermediate values are computed
 * in fixed-point (12-bit fractional) to avoid floating-point on
 * MCU targets.
 *
 * @param ease        Easing function.
 * @param start_val  Start value.
 * @param end_val    End value.
 * @param elapsed_ms Elapsed time.
 * @param duration_ms Total duration (0 = instant).
 * @return            Interpolated value.
 */
int32_t egui_ease_eval(GuiEase ease, int32_t start_val, int32_t end_val,
                       uint32_t elapsed_ms, uint32_t duration_ms)
{
    if (duration_ms == 0u || elapsed_ms >= duration_ms) return end_val;
    if (elapsed_ms == 0u) return start_val;
    uint32_t t = (uint32_t)(((uint64_t)elapsed_ms * 4096u) / duration_ms);
    uint32_t e = t;
    if (ease == EGUI_EASE_OUT_QUAD) {
        uint32_t inv = 4096u - t;
        e = 4096u - ((inv * inv) >> 12);
    } else if (ease == EGUI_EASE_IN_OUT_QUAD) {
        if (t < 2048u) {
            e = (2u * t * t) >> 12;
        } else {
            uint32_t u = 4096u - t;
            e = 4096u - ((2u * u * u) >> 12);
        }
    }
    int64_t delta = (int64_t)end_val - (int64_t)start_val;
    return start_val + (int32_t)((delta * (int64_t)e) / 4096);
}

/**
 * Reset a GuiAnimSlot to its idle state (node = NULL, not active).
 *
 * @param a  The animation slot (mutable).
 */
static void clear_anim_slot(GuiAnimSlot *a)
{
    a->node = EGUI_NULL_IDX;
    a->ease = (uint8_t)EGUI_EASE_LINEAR;
    a->active = 0u;
    a->tag = 0u;
    a->start_val = 0;
    a->end_val = 0;
    a->elapsed_ms = 0u;
    a->duration_ms = 0u;
    a->on_step = (GuiAnimStepFn)0;
    a->on_done = (GuiAnimDoneFn)0;
}

/**
 * Start (or restart) an animation on a node.  If an animation with
 * the same (node, tag) is already running it is reused; otherwise
 * a free slot is allocated.  A zero-duration animation fires
 * on_step and on_done immediately without storing a slot.
 *
 * @param ctx          Context.
 * @param node         Node to animate (EGUI_NULL_IDX = no node).
 * @param tag          User-defined tag (for dedup).
 * @param start_val    Start value.
 * @param end_val      End value.
 * @param duration_ms  Duration in ms (0 = instant).
 * @param ease         Easing curve.
 * @param on_step      Called every tick with the interpolated value.
 * @param on_done      Called once when the animation finishes.
 * @return              true on success, false if the pool is full.
 */
bool egui_anim_start(GuiCtx *ctx, GuiIdx node, uint16_t tag,
                     int32_t start_val, int32_t end_val, uint32_t duration_ms,
                     GuiEase ease, GuiAnimStepFn on_step, GuiAnimDoneFn on_done)
{
    if (!ctx) return false;
    if (node != EGUI_NULL_IDX && !node_alive(ctx, node)) return false;
    int32_t match = -1;
    int32_t empty = -1;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node && ctx->anims[i].tag == tag) {
            match = (int32_t)i;
            break;
        }
        if (!ctx->anims[i].active && empty < 0) empty = (int32_t)i;
    }
    if (duration_ms == 0u) {
        if (match >= 0) clear_anim_slot(&ctx->anims[match]);
        if (on_step) on_step(ctx, node, end_val, ctx->user_data);
        if (on_done) on_done(ctx, node, ctx->user_data);
        return true;
    }
    int32_t slot = (match >= 0) ? match : empty;
    if (slot < 0) return false;
    GuiAnimSlot *a = &ctx->anims[slot];
    a->node = node;
    a->ease = (uint8_t)ease;
    a->active = 1u;
    a->tag = tag;
    a->start_val = start_val;
    a->end_val = end_val;
    a->elapsed_ms = 0u;
    a->duration_ms = duration_ms;
    a->on_step = on_step;
    a->on_done = on_done;
    return true;
}

/**
 * Stop a specific animation (node, tag).  The slot is cleared.
 *
 * @param ctx   Context.
 * @param node  Node.
 * @param tag   Tag.
 */
void egui_anim_stop(GuiCtx *ctx, GuiIdx node, uint16_t tag)
{
    if (!ctx) return;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node && ctx->anims[i].tag == tag) {
            clear_anim_slot(&ctx->anims[i]);
        }
    }
}

/**
 * Stop all animations on a node.
 *
 * @param ctx   Context.
 * @param node  Node.
 */
void egui_anim_stop_node(GuiCtx *ctx, GuiIdx node)
{
    if (!ctx) return;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node) {
            clear_anim_slot(&ctx->anims[i]);
        }
    }
}

/**
 * @return true if an animation with the given (node, tag) is active.
 */
bool egui_anim_is_running(const GuiCtx *ctx, GuiIdx node, uint16_t tag)
{
    if (!ctx) return false;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node && ctx->anims[i].tag == tag) {
            return true;
        }
    }
    return false;
}


/* ------------------------- tick loop ------------------------- */
/**
 * Advance all time-based state in the context by @p dt_ms.  This
 * is called once per frame by the render loop.  It handles:
 *   - toast countdown and auto-hide
 *   - tooltip hover delay (shows the tooltip after
 *     EGUI_TOOLTIP_DELAY_MS of continuous hover)
 *   - spinner / blinking-LED invalidation
 *   - animation advancement (easing, on_step, on_done)
 *
 * @param ctx    Context.
 * @param dt_ms  Frame delta in milliseconds.
 * @return       true if the context has pending visual work
 *               (toast, tooltip, spinner, or animation still active).
 * Side effects: invalidates nodes; fires animation callbacks.
 */
bool egui_tick(GuiCtx *ctx, uint32_t dt_ms)
{
    if (!ctx) return false;
    if (ctx->toast.visible && ctx->toast.remaining_ms > 0u) {
        if (dt_ms >= ctx->toast.remaining_ms) {
            egui_toast_hide(ctx);
        } else {
            ctx->toast.remaining_ms -= dt_ms;
        }
    }
    bool pending_tip = false;
    if (ctx->hovered_node != EGUI_NULL_IDX && node_alive(ctx, ctx->hovered_node)) {
        const char *tip = egui_get_tooltip(ctx, ctx->hovered_node);
        if (tip && tip[0] && ctx->tooltip_node != ctx->hovered_node) {
            uint32_t acc = (uint32_t)ctx->tooltip_hover_ms + dt_ms;
            if (acc >= EGUI_TOOLTIP_DELAY_MS) {
                ctx->tooltip_hover_ms = (uint16_t)EGUI_TOOLTIP_DELAY_MS;
                ctx->tooltip_node = ctx->hovered_node;
                GuiRect tr;
                if (egui_tooltip_rect(ctx, &tr)) egui_invalidate(ctx, tr);
            } else {
                ctx->tooltip_hover_ms = (uint16_t)acc;
                pending_tip = true;
            }
        }
    }
    bool has_spinner = false;
    bool modal_open = egui_modal_is_open(ctx);
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!node_alive(ctx, i)) continue;
        uint8_t t = ctx->nodes[i].tag;
        if (t != TAG_SPINNER && !(t == TAG_LED && egui__led_is_blinking(ctx, i))) continue;
        const GuiNode *sn = &ctx->nodes[i];
        if (sn->w <= 0 || sn->h <= 0 || ancestor_hidden(ctx, i)) continue;
        GuiIdx ov_anc = node_overlay_ancestor(ctx, i);
        if (ov_anc != EGUI_NULL_IDX) {
            bool ov_active = (modal_open && ctx->modal.node == ov_anc) ||
                             (egui_popover_is_open(ctx) && ctx->popover.node == ov_anc) ||
                             (egui_drawer_is_open(ctx) && ctx->drawer.node == ov_anc);
            if (!ov_active) continue;
        } else if (modal_open) {
            continue;
        }
        has_spinner = true;
        if (dt_ms > 0u) egui_invalidate_node(ctx, i);
    }
    if (has_spinner && dt_ms > 0u) ctx->anim_ms += dt_ms;

    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        GuiAnimSlot *a = &ctx->anims[i];
        if (!a->active) continue;
        if (a->node != EGUI_NULL_IDX && !node_alive(ctx, a->node)) {
            clear_anim_slot(a);
            continue;
        }
        if (dt_ms > 0u) {
            uint32_t rem = a->duration_ms - a->elapsed_ms;
            if (dt_ms >= rem) a->elapsed_ms = a->duration_ms;
            else a->elapsed_ms += dt_ms;
            int32_t val = egui_ease_eval((GuiEase)a->ease, a->start_val, a->end_val,
                                         a->elapsed_ms, a->duration_ms);
            bool finished = (a->elapsed_ms >= a->duration_ms);
            GuiIdx anode = a->node;
            GuiAnimStepFn on_step = a->on_step;
            GuiAnimDoneFn on_done = a->on_done;
            if (finished) clear_anim_slot(a);
            if (on_step) on_step(ctx, anode, val, ctx->user_data);
            if (finished && on_done) on_done(ctx, anode, ctx->user_data);
        }
    }
    bool has_anim = false;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active) {
            has_anim = true;
            break;
        }
    }
    return (ctx->toast.visible && ctx->toast.remaining_ms > 0u) || pending_tip || has_spinner || has_anim;
}


/* ------------------------- tabs widget API ------------------------- */
/**
 * Configure the tab labels and active index for a TABS node.  The
 * labels array must outlive the node.  Panel visibility is synced
 * and a relayout is requested.
 *
 * @param ctx     Context.
 * @param idx     TABS node.
 * @param labels  Array of NUL-terminated tab label strings.
 * @param count   Number of tabs.
 * @param active  Initial active tab index (clamped to [0, count-1]).
 * @return        true on success.
 */
bool egui_tabs_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *labels,
                         uint16_t count, uint16_t active)
{
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS) return false;
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (!ts) {
        for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
            if (ctx->tabs[i].node == EGUI_NULL_IDX) {
                ts = &ctx->tabs[i];
                ts->node = idx;
                ts->hover_tab = -1;
                ts->hover_close = -1;
                ts->flags = 0u;
                ts->scroll_offset = 0;
                ts->panels = (const GuiIdx *)0;
                ts->panel_count = 0;
                ts->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
                ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (!ts) return false;
    ts->labels = labels;
    ts->count = count;
    ts->active = (count > 0 && active < count) ? active : 0;
    tabs_ensure_visible(ctx, idx, ts);
    tabs_sync_panels(ctx, ts);
    ctx->relayout = true;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Associate body panels with the tabs of a TABS node.  Only the
 * panel at the active index is shown; others are hidden.  The
 * panels array must outlive the node.
 *
 * @param ctx     Context.
 * @param idx     TABS node.
 * @param panels  Array of node indices (one per tab).
 * @param count   Number of panels (should equal the tab count).
 * Side effects: calls tabs_sync_panels; shows/hides panels.
 */
void egui_tabs_set_panels(GuiCtx *ctx, GuiIdx idx, const GuiIdx *panels, uint16_t count)
{
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (!ts) return;
    ts->panels = panels;
    ts->panel_count = count;
    tabs_sync_panels(ctx, ts);
}

/**
 * @return the active tab index, or 0 if not found.
 */
uint16_t egui_tabs_get_active(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTabsSlot *ts = find_tabs_slot_c(ctx, idx);
    return ts ? ts->active : 0;
}

/**
 * Set the active tab index.  Panel visibility is synced and the
 * node is invalidated.
 *
 * @param ctx    Context.
 * @param idx    TABS node.
 * @param index  New active tab (clamped to [0, count-1]).
 * Side effects: tabs_ensure_visible; tabs_sync_panels; invalidates
 *   the node.
 */
void egui_tabs_set_active(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (!ts || ts->count == 0) return;
    if (index >= ts->count) index = (uint16_t)(ts->count - 1);
    if (ts->active != index) {
        ts->active = index;
        tabs_ensure_visible(ctx, idx, ts);
        tabs_sync_panels(ctx, ts);
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Set the tab-change callback on a TABS node.
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param on_change Callback (node, index, user_data).
 */
void egui_tabs_set_on_change(GuiCtx *ctx, GuiIdx idx,
                             void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS) return;
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (!ts) {
        for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
            if (ctx->tabs[i].node == EGUI_NULL_IDX) {
                ts = &ctx->tabs[i];
                ts->node = idx;
                ts->labels = (const char *const *)0;
                ts->count = 0;
                ts->active = 0;
                ts->hover_tab = -1;
                ts->hover_close = -1;
                ts->flags = 0u;
                ts->scroll_offset = 0;
                ts->panels = (const GuiIdx *)0;
                ts->panel_count = 0;
                ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (ts) ts->on_change = on_change;
}

static GuiTabsSlot *ensure_tabs_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS) return (GuiTabsSlot *)0;
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (ts) return ts;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == EGUI_NULL_IDX) {
            ts = &ctx->tabs[i];
            ts->node = idx;
            ts->labels = (const char *const *)0;
            ts->count = 0;
            ts->active = 0;
            ts->hover_tab = -1;
            ts->hover_close = -1;
            ts->flags = 0u;
            ts->scroll_offset = 0;
            ts->panels = (const GuiIdx *)0;
            ts->panel_count = 0;
            ts->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
            ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
            return ts;
        }
    }
    return (GuiTabsSlot *)0;
}

/**
 * Set the flag bits on a TABS node (EGUI_TABS_CLOSABLE,
 * EGUI_TABS_SCROLLABLE, EGUI_TABS_VERTICAL, …).  Requests a
 * relayout when flags change.
 *
 * @param ctx    Context.
 * @param idx    TABS node.
 * @param flags  New flag value.
 */
void egui_tabs_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiTabsSlot *ts = ensure_tabs_slot(ctx, idx);
    if (!ts) return;
    if (ts->flags != flags) {
        ts->flags = flags;
        tabs_ensure_visible(ctx, idx, ts);
        ctx->relayout = true;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current flags of a TABS node, or 0.
 */
uint8_t egui_tabs_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTabsSlot *ts = find_tabs_slot_c(ctx, idx);
    return ts ? ts->flags : 0u;
}

/**
 * Set the tab-close callback on a TABS node (only relevant when
 * EGUI_TABS_CLOSABLE is set).
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param on_close  Callback (node, index, user_data).
 */
void egui_tabs_set_on_close(GuiCtx *ctx, GuiIdx idx,
                            void (*on_close)(GuiIdx node, uint16_t index, void *user))
{
    GuiTabsSlot *ts = ensure_tabs_slot(ctx, idx);
    if (ts) ts->on_close = on_close;
}

/**
 * Set the scroll offset of a scrollable TABS node.  The offset is
 * clamped to [0, max_scroll].
 *
 * @param ctx    Context.
 * @param idx    TABS node.
 * @param offset New scroll offset in px.
 * Side effects: invalidates the node if the offset changed.
 */
void egui_tabs_set_scroll(GuiCtx *ctx, GuiIdx idx, int16_t offset)
{
    GuiTabsSlot *ts = find_tabs_slot(ctx, idx);
    if (!ts) return;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, &max_s)) {
        return;
    }
    if (offset < 0) offset = 0;
    if (offset > max_s) offset = max_s;
    if (ts->scroll_offset != offset) {
        ts->scroll_offset = offset;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current scroll offset, clamped to [0, max_scroll].
 */
int16_t egui_tabs_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTabsSlot *ts = find_tabs_slot_c(ctx, idx);
    if (!ts) return 0;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, &max_s)) {
        return 0;
    }
    if (ts->scroll_offset < 0) return 0;
    return (ts->scroll_offset > max_s) ? max_s : ts->scroll_offset;
}

/**
 * Fill in the scroll-related rects for a TABS node: the tab strip
 * viewport, the prev/next arrow rects (when scrollable), and the
 * maximum scroll offset.
 *
 * @param ctx            Context.
 * @param idx            TABS node.
 * @param out_vp         Output: tab strip viewport rect.
 * @param out_prev       Output: prev-arrow rect.
 * @param out_next       Output: next-arrow rect.
 * @param out_max_scroll Output: maximum scroll offset in px.
 * @return               true if the node has a valid viewport.
 */
bool egui_tabs_scroll_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_vp,
                           GuiRect *out_prev, GuiRect *out_next, int16_t *out_max_scroll)
{
    const GuiTabsSlot *ts = find_tabs_slot_c(ctx, idx);
    if (!ts || ts->count == 0u) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return false;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
    if (ix1 > ix2 || iy1 > iy2) return false;

    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    bool is_scroll = (ts->flags & EGUI_TABS_SCROLLABLE) != 0u;
    GuiRect vp = { ix1, iy1, ix2, iy2 };
    GuiRect prev_r = { 0, 0, -1, -1 };
    GuiRect next_r = { 0, 0, -1, -1 };
    int16_t max_s = 0;

    if (is_scroll) {
        int32_t total = 0;
        for (uint16_t t = 0u; t < ts->count; t++) {
            total += tabs_natural_len(ctx, ts, t, st.font_size, is_vert);
        }
        int32_t avail = is_vert ? ((int32_t)iy2 - iy1 + 1) : ((int32_t)ix2 - ix1 + 1);
        int16_t arrow_sz = EGUI_DESKTOP ? 20 : 16;
        if (total > avail && avail > arrow_sz * 2 + 8) {
            if (is_vert) {
                prev_r = (GuiRect) { ix1, iy1, ix2, (int16_t)(iy1 + arrow_sz - 1) };
                next_r = (GuiRect) { ix1, (int16_t)(iy2 - arrow_sz + 1), ix2, iy2 };
                vp = (GuiRect) { ix1, (int16_t)(iy1 + arrow_sz + 2),
                                 ix2, (int16_t)(iy2 - arrow_sz - 2) };
                int32_t vp_len = (int32_t)vp.y2 - vp.y1 + 1;
                int32_t diff = total - vp_len;
                max_s = (diff > 32767) ? 32767 : (int16_t)(diff > 0 ? diff : 0);
            } else {
                prev_r = (GuiRect) { ix1, iy1, (int16_t)(ix1 + arrow_sz - 1), iy2 };
                next_r = (GuiRect) { (int16_t)(ix2 - arrow_sz + 1), iy1, ix2, iy2 };
                vp = (GuiRect) { (int16_t)(ix1 + arrow_sz + 2), iy1,
                                 (int16_t)(ix2 - arrow_sz - 2), iy2 };
                int32_t vp_len = (int32_t)vp.x2 - vp.x1 + 1;
                int32_t diff = total - vp_len;
                max_s = (diff > 32767) ? 32767 : (int16_t)(diff > 0 ? diff : 0);
            }
        }
    }
    if (out_vp) *out_vp = vp;
    if (out_prev) *out_prev = prev_r;
    if (out_next) *out_next = next_r;
    if (out_max_scroll) *out_max_scroll = max_s;
    return true;
}

/**
 * Compute the screen-space rect of a specific tab, and its
 * close-button rect (if closable).  In non-scrollable mode the
 * tabs divide the strip evenly; in scrollable mode each tab has
 * its natural width and the offset is applied.
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param tab_index Tab index (0-based).
 * @param out_tab   Output: tab rect.
 * @param out_close Output: close-button rect (degenerate if not
 *                  closable or too small).
 * @return          true if a valid tab rect was computed.
 */
bool egui_tabs_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t tab_index,
                         GuiRect *out_tab, GuiRect *out_close)
{
    const GuiTabsSlot *ts = find_tabs_slot_c(ctx, idx);
    if (!ts || tab_index >= ts->count) return false;
    GuiRect vp;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, (GuiRect *)0, (GuiRect *)0, &max_s)) return false;

    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    bool is_scroll = (ts->flags & EGUI_TABS_SCROLLABLE) != 0u;
    int16_t off_scroll = ts->scroll_offset;
    if (off_scroll < 0) off_scroll = 0;
    if (off_scroll > max_s) off_scroll = max_s;

    GuiRect seg = { 0, 0, -1, -1 };
    if (!is_scroll) {
        if (is_vert) {
            int16_t vh = (int16_t)(vp.y2 - vp.y1 + 1);
            int16_t sy1 = (int16_t)(vp.y1 + (int32_t)tab_index * vh / (int32_t)ts->count);
            int16_t sy2 = (int16_t)(vp.y1 + (int32_t)(tab_index + 1u) * vh / (int32_t)ts->count - 1);
            seg = (GuiRect) { vp.x1, sy1, vp.x2, sy2 };
        } else {
            int16_t vw = (int16_t)(vp.x2 - vp.x1 + 1);
            int16_t sx1 = (int16_t)(vp.x1 + (int32_t)tab_index * vw / (int32_t)ts->count);
            int16_t sx2 = (int16_t)(vp.x1 + (int32_t)(tab_index + 1u) * vw / (int32_t)ts->count - 1);
            seg = (GuiRect) { sx1, vp.y1, sx2, vp.y2 };
        }
    } else {
        CssComputed st;
        egui_resolve_style(ctx, &ctx->nodes[idx], &st);
        int32_t pos = 0;
        for (uint16_t t = 0u; t < tab_index; t++) {
            pos += tabs_natural_len(ctx, ts, t, st.font_size, is_vert);
        }
        int16_t tlen = tabs_natural_len(ctx, ts, tab_index, st.font_size, is_vert);
        if (is_vert) {
            int16_t sy1 = (int16_t)(vp.y1 + pos - off_scroll);
            int16_t sy2 = (int16_t)(sy1 + tlen - 1);
            seg = (GuiRect) { vp.x1, sy1, vp.x2, sy2 };
        } else {
            int16_t sx1 = (int16_t)(vp.x1 + pos - off_scroll);
            int16_t sx2 = (int16_t)(sx1 + tlen - 1);
            seg = (GuiRect) { sx1, vp.y1, sx2, vp.y2 };
        }
    }

    if (out_close) {
        *out_close = (GuiRect) { 0, 0, -1, -1 };
        if ((ts->flags & EGUI_TABS_CLOSABLE) != 0u) {
            int16_t csz = EGUI_DESKTOP ? 14 : 12;
            int16_t sw = (int16_t)(seg.x2 - seg.x1 + 1);
            int16_t sh = (int16_t)(seg.y2 - seg.y1 + 1);
            if (sw >= csz + 10 && sh >= csz + 2) {
                int16_t cx2 = (int16_t)(seg.x2 - 4);
                int16_t cx1 = (int16_t)(cx2 - csz + 1);
                int16_t cy1 = (int16_t)(seg.y1 + (sh - csz) / 2);
                int16_t cy2 = (int16_t)(cy1 + csz - 1);
                *out_close = (GuiRect) { cx1, cy1, cx2, cy2 };
            }
        }
    }
    if (out_tab) *out_tab = seg;
    return seg.x1 <= seg.x2 && seg.y1 <= seg.y2;
}


/* ------------------------- canvas & list widget API ------------------------- */
/**
 * Set the custom draw callback on a CANVAS node.  The callback is
 * invoked by the renderer with the node's tile for pixel-level
 * drawing.
 *
 * @param ctx      Context.
 * @param idx      CANVAS node.
 * @param on_draw  Draw function, or NULL.
 * @return         true on success.
 */
bool egui_canvas_set_draw(GuiCtx *ctx, GuiIdx idx, GuiCanvasDrawFn on_draw)
{
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CANVAS) return false;
    GuiCanvasSlot *slot = (GuiCanvasSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        if (ctx->canvases[i].node == idx) {
            slot = &ctx->canvases[i];
            break;
        }
        if (!slot && ctx->canvases[i].node == EGUI_NULL_IDX) slot = &ctx->canvases[i];
    }
    if (!slot) return false;
    slot->node = idx;
    slot->on_draw = on_draw;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Compute the scrollable body rect of a LIST node (excluding the
 * header row) and the maximum scroll offset.  The body is the node
 * box minus padding, border, and header height.
 *
 * @param ctx           Context.
 * @param idx           LIST node.
 * @param out_body      Output: body rect.
 * @param out_max_scroll Output: max scroll in px.
 * @return              true on success.
 */
bool egui_list_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                        int32_t *out_max_scroll)
{
    if (!ctx || !node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LIST) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    if (!ls || n->w <= 0 || n->h <= 0) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t hdr_h = (ls->headers && ls->header_height > 0) ? ls->header_height : 0;
    int16_t bx1 = (int16_t)(n->x + inset);
    int16_t by1 = (int16_t)(n->y + inset + hdr_h);
    int16_t bx2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t by2 = (int16_t)(n->y + n->h - 1 - inset);
    if (bx1 > bx2 || by1 > by2) return false;

    int32_t body_h = (int32_t)by2 - by1 + 1;
    int16_t rh = ls->row_height > 0 ? ls->row_height : (EGUI_DESKTOP ? 28 : 20);
    int64_t total_h = (int64_t)ls->row_count * (int64_t)rh;
    int64_t ms = total_h - (int64_t)body_h;
    if (ms < 0) ms = 0;
    if (ms > 0x7FFFFFFF) ms = 0x7FFFFFFF;
    if (out_body) *out_body = (GuiRect) { bx1, by1, bx2, by2 };
    if (out_max_scroll) *out_max_scroll = (int32_t)ms;
    return true;
}

/**
 * Set the row count, row height, and cell-getter callback for a
 * LIST node.  Out-of-range selection and multi-select entries are
 * pruned; scroll is clamped.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param row_count  Number of rows.
 * @param row_height  Row height in px (0 = default).
 * @param get_cell   Callback to fetch cell text (or NULL).
 * @return           true on success.
 */
bool egui_list_configure(GuiCtx *ctx, GuiIdx idx, uint32_t row_count, int16_t row_height,
                         GuiListCellFn get_cell)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return false;
    ls->row_count = row_count;
    ls->row_height = row_height > 0 ? row_height : (EGUI_DESKTOP ? 28 : 20);
    ls->get_cell = get_cell;
    if (ls->selected_row >= 0 && (uint32_t)ls->selected_row >= row_count) {
        ls->selected_row = -1;
    }
    list_prune_multi(ls);
    ls->hover_row = -1;
    list_clamp_scroll(ctx, idx, ls);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Configure the column layout of a LIST node: number of columns,
 * optional header labels, column widths, and header height.
 * @p col_widths may be NULL (all columns flex).  @p col_count
 * must be in [1, EGUI_LIST_MAX_COLS].
 *
 * @param ctx           Context.
 * @param idx           LIST node.
 * @param col_count     Number of columns.
 * @param headers       Array of column header strings, or NULL.
 * @param col_widths    Array of column widths (px), or NULL.
 * @param header_height Header row height in px (0 = no header).
 * @return              true on success.
 */
bool egui_list_set_columns(GuiCtx *ctx, GuiIdx idx, uint8_t col_count,
                           const char *const *headers, const uint16_t *col_widths,
                           int16_t header_height)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls || col_count == 0u || col_count > EGUI_LIST_MAX_COLS) return false;
    ls->col_count = col_count;
    ls->headers = headers;
    ls->header_height = (headers && header_height > 0) ? header_height : 0;
    for (uint8_t c = 0; c < EGUI_LIST_MAX_COLS; c++) {
        ls->col_widths[c] = (col_widths && c < col_count) ? col_widths[c] : 0u;
    }
    list_clamp_scroll(ctx, idx, ls);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Update the row count of a LIST node.  Out-of-range selection and
 * multi-select entries are pruned; scroll is clamped.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param row_count  New row count.
 */
void egui_list_set_row_count(GuiCtx *ctx, GuiIdx idx, uint32_t row_count)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->row_count = row_count;
    if (ls->selected_row >= 0 && (uint32_t)ls->selected_row >= row_count) {
        ls->selected_row = -1;
    }
    list_prune_multi(ls);
    if (ls->hover_row >= 0 && (uint32_t)ls->hover_row >= row_count) {
        ls->hover_row = -1;
    }
    list_clamp_scroll(ctx, idx, ls);
    egui_invalidate_node(ctx, idx);
}

/**
 * Set the single-selection row of a LIST node.  Out-of-range values
 * are clamped to the last valid row.  @p row = -1 clears the
 * selection.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param row  Row index, or -1.
 */
void egui_list_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t row)
{
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (!ls) return;
    if (ls->row_count == 0u || row < 0) {
        row = -1;
    } else if ((uint32_t)row >= ls->row_count) {
        uint32_t last = ls->row_count - 1u;
        row = (last > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)last;
    }
    if (ls->selected_row != row) {
        ls->selected_row = row;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the currently selected row, or -1.
 */
int32_t egui_list_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    return ls ? ls->selected_row : -1;
}

/**
 * Set the scroll offset of a LIST node.  The value is clamped to
 * [0, max_scroll].
 *
 * @param ctx      Context.
 * @param idx      LIST node.
 * @param scroll_y  New scroll offset in px.
 * Side effects: invalidates the node if the scroll changed.
 */
void egui_list_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (!ls) return;
    int32_t prev = ls->scroll_y;
    ls->scroll_y = scroll_y;
    list_clamp_scroll(ctx, idx, ls);
    if (ls->scroll_y != prev) egui_invalidate_node(ctx, idx);
}

/**
 * @return the current scroll offset, clamped to [0, max_scroll].
 */
int32_t egui_list_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    if (!ls) return 0;
    GuiRect body;
    int32_t max_s = 0;
    if (egui_list_viewport(ctx, idx, &body, &max_s)) {
        if (ls->scroll_y < 0) return 0;
        if (ls->scroll_y > max_s) return max_s;
    }
    return ls->scroll_y;
}

/**
 * Scroll the list so that @p row is visible in the body.  If the
 * row is already visible, the scroll position is unchanged.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param row  Row index to scroll to (clamped to row_count-1).
 */
void egui_list_scroll_to_row(GuiCtx *ctx, GuiIdx idx, uint32_t row)
{
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (!ls || ls->row_count == 0u || ls->row_height <= 0) return;
    if (row >= ls->row_count) row = ls->row_count - 1u;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_list_viewport(ctx, idx, &body, &max_s)) return;
    int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
    int64_t r_top = (int64_t)row * ls->row_height;
    int64_t r_bot = r_top + ls->row_height;
    int32_t cur = ls->scroll_y;
    if (cur < 0) cur = 0;
    if (cur > max_s) cur = max_s;
    int32_t want = cur;
    if (r_top < cur) want = (r_top > 0x7FFFFFFF) ? max_s : (int32_t)r_top;
    else if (r_bot > cur + body_h) {
        int64_t w = r_bot - body_h;
        want = (w > max_s) ? max_s : (int32_t)w;
    }
    egui_list_set_scroll(ctx, idx, want);
}

/**
 * Set the on_select and on_activate callbacks for a LIST node.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param on_select  Fired on single-select change.
 * @param on_activate  Fired on Enter/Space activation.
 */
void egui_list_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                             void (*on_select)(GuiIdx node, uint32_t row, void *user),
                             void (*on_activate)(GuiIdx node, uint32_t row, void *user))
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->on_select = on_select;
    ls->on_activate = on_activate;
}

/**
 * Set the sort column and direction.  @p col = -1 with
 * EGUI_SORT_NONE clears sorting.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param col  Column index, or -1.
 * @param dir  EGUI_SORT_ASC, EGUI_SORT_DESC, or EGUI_SORT_NONE.
 */
void egui_list_set_sort(GuiCtx *ctx, GuiIdx idx, int8_t col, GuiSortDir dir)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    if (col < 0 || (uint8_t)col >= ls->col_count) {
        col = -1;
        dir = EGUI_SORT_NONE;
    }
    if (ls->sort_col != col || ls->sort_dir != (uint8_t)dir) {
        ls->sort_col = col;
        ls->sort_dir = (uint8_t)dir;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current sort column, or -1.
 */
int8_t egui_list_get_sort_col(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    return ls ? ls->sort_col : -1;
}

/**
 * @return the current sort direction.
 */
GuiSortDir egui_list_get_sort_dir(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    return ls ? (GuiSortDir)ls->sort_dir : EGUI_SORT_NONE;
}

/**
 * Set the header-click callback on a LIST node.  Fired when a
 * header column is clicked.
 *
 * @param ctx            Context.
 * @param idx            LIST node.
 * @param on_header_click  Callback (node, col, user_data).
 */
void egui_list_set_on_header_click(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_header_click)(GuiIdx node, uint8_t col, void *user))
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (ls) ls->on_header_click = on_header_click;
}

/**
 * Enable or disable column resizing on a LIST node.  Disabling
 * cancels any in-progress resize drag and clears the hover state.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param resizable  true to allow column resizing.
 */
void egui_list_set_resizable(GuiCtx *ctx, GuiIdx idx, bool resizable)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->resizable = resizable;
    if (!resizable && ctx->list_resize_node == idx) {
        ctx->list_resize_node = EGUI_NULL_IDX;
        ctx->list_resize_col = -1;
    }
    if (!resizable && ctx->hovered_node == idx) ctx->list_hover_div = -1;
}

/**
 * Set a custom cell-draw callback on a LIST node.  The callback
 * replaces the default text rendering for each visible cell.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param draw_cell  Draw function, or NULL to restore defaults.
 */
void egui_list_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiListDrawCellFn draw_cell)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->draw_cell = draw_cell;
    egui_invalidate_node(ctx, idx);
}

/**
 * Enable or disable multi-select on a LIST node.  Disabling clears
 * the multi-select array.
 *
 * @param ctx      Context.
 * @param idx      LIST node.
 * @param enabled  true to allow multi-select.
 */
void egui_list_set_multi_select(GuiCtx *ctx, GuiIdx idx, bool enabled)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->multi_select = enabled;
    if (!enabled) ls->multi_count = 0u;
    egui_invalidate_node(ctx, idx);
}

/**
 * @return true if @p row is currently selected (single or multi).
 */
bool egui_list_is_row_selected(const GuiCtx *ctx, GuiIdx idx, uint32_t row)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    if (!ls) return false;
    if (!ls->multi_select) return ls->selected_row >= 0 && (uint32_t)ls->selected_row == row;
    for (uint16_t i = 0u; i < ls->multi_count; i++) {
        if (ls->multi_rows[i] == row) return true;
    }
    return false;
}

/**
 * Toggle the multi-select state of @p row.  Only applies when
 * multi-select is enabled.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param row  Row index.
 * Side effects: invalidates the node.
 */
void egui_list_toggle_row_selected(GuiCtx *ctx, GuiIdx idx, uint32_t row)
{
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (!ls || row >= ls->row_count || !ls->multi_select) return;
    list_toggle_multi_internal(ls, row);
    egui_invalidate_node(ctx, idx);
}

/**
 * Clear all selections (single and multi) on a LIST node.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 */
void egui_list_clear_selection(GuiCtx *ctx, GuiIdx idx)
{
    GuiListSlot *ls = find_list_slot(ctx, idx);
    if (!ls) return;
    if (ls->selected_row != -1 || ls->multi_count > 0u) {
        ls->selected_row = -1;
        ls->multi_count = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the number of selected rows (0 or 1 for single-select,
 *         up to EGUI_LIST_MAX_MULTI for multi-select).
 */
uint16_t egui_list_get_selected_count(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    if (!ls) return 0u;
    if (!ls->multi_select) return (ls->selected_row >= 0) ? 1u : 0u;
    return ls->multi_count;
}

/**
 * Compute the x positions and widths of all columns in a LIST node.
 * Fixed-width columns (col_widths > 0) are laid out first; the
 * remaining width is divided equally among flex columns (width 0),
 * with the last flex column absorbing the remainder.
 *
 * @param ctx    Context.
 * @param idx    LIST node.
 * @param out_x  Output array of column x positions (size EGUI_LIST_MAX_COLS).
 * @param out_w  Output array of column widths (size EGUI_LIST_MAX_COLS).
 * @return       Number of columns written.
 */
uint8_t egui_list_col_rects(const GuiCtx *ctx, GuiIdx idx,
                            int16_t out_x[EGUI_LIST_MAX_COLS],
                            int16_t out_w[EGUI_LIST_MAX_COLS])
{
    const GuiListSlot *ls = find_list_slot_c(ctx, idx);
    GuiRect body;
    int32_t max_scroll = 0;
    if (!ls || !egui_list_viewport(ctx, idx, &body, &max_scroll)) return 0u;

    int16_t sb_w = (max_scroll > 0) ? 8 : 0;
    int16_t avail_w = (int16_t)((body.x2 - body.x1 + 1) - sb_w);
    if (avail_w <= 4) return 0u;

    uint8_t cols = (ls->col_count > 0u && ls->col_count <= EGUI_LIST_MAX_COLS) ? ls->col_count : 1u;
    int32_t fixed_w = 0;
    uint8_t flex_cnt = 0u;
    uint8_t last_flex = 0u;
    for (uint8_t c = 0u; c < cols; c++) {
        if (ls->col_widths[c] > 0u) {
            fixed_w += (int32_t)ls->col_widths[c];
        } else {
            flex_cnt++;
            last_flex = c;
        }
    }
    int32_t rem_w = (int32_t)avail_w - fixed_w;
    if (rem_w < 0) rem_w = 0;
    int32_t flex_each = (flex_cnt > 0u) ? (rem_w / (int32_t)flex_cnt) : 0;
    int32_t flex_rem = (flex_cnt > 0u) ? (rem_w - flex_each * (int32_t)flex_cnt) : 0;
    int16_t cx_cur = body.x1;
    for (uint8_t c = 0u; c < cols; c++) {
        int32_t w = (ls->col_widths[c] > 0u) ? (int32_t)ls->col_widths[c]
                                             : (flex_each + (c == last_flex ? flex_rem : 0));
        if (cx_cur + w - 1 > body.x1 + avail_w - 1) {
            w = (int32_t)(body.x1 + avail_w) - cx_cur;
        }
        if (w < 0) w = 0;
        if (out_x) out_x[c] = cx_cur;
        if (out_w) out_w[c] = (int16_t)w;
        cx_cur = (int16_t)(cx_cur + w);
    }
    return cols;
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
    if (!ctx || !node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || ancestor_hidden(ctx, idx)) return false;

    int16_t tx1, ty1, tx2, ty2;
    int32_t max_s = 0;
    int32_t track_h = 0, thumb_h = 0, cur_scroll = 0;
    if (n->tag == TAG_LIST) {
        GuiRect body;
        if (!egui_list_viewport(ctx, idx, &body, &max_s) || max_s <= 0) return false;
        const GuiListSlot *ls = find_list_slot_c(ctx, idx);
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
    if (!ctx || !node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || n->tag == TAG_LIST || n->tag == TAG_TREE ||
        n->tag == TAG_TEXTAREA || n->tag == TAG_GRIDVIEW || n->tag == TAG_DOCVIEW ||
        ancestor_hidden(ctx, idx)) {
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