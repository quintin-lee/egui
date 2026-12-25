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

#if !EGUI_DESKTOP
#if EGUI_COLOR_DEPTH == 16 && EGUI_CLASS_BITS == 16
EGUI_STATIC_ASSERT(sizeof(GuiNode) <= 40u, "GuiNode exceeds 40B MCU budget");
EGUI_STATIC_ASSERT(sizeof(CssComputed) <= 32u, "CssComputed exceeds 32B MCU budget");
#endif
#if EGUI_COLOR_DEPTH == 16
EGUI_STATIC_ASSERT(sizeof(CssProp) == 4u, "CssProp must be 4B on 16-bit MCU");
#endif
#if EGUI_CLASS_BITS == 16
EGUI_STATIC_ASSERT(sizeof(CssRule) == 10u, "CssRule must be 10B on 16-bit-class MCU");
#endif
#else
EGUI_STATIC_ASSERT(sizeof(GuiNode) <= 64u, "GuiNode exceeds 64B desktop budget");
EGUI_STATIC_ASSERT(sizeof(CssComputed) <= 64u, "CssComputed exceeds 64B desktop budget");
#endif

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
 * Return true if `outer` completely encloses `inner` (inclusive edges).
 * @param outer  Enclosing rectangle.
 * @param inner  Candidate sub-rectangle.
 * @return       true when every pixel of `inner` lies inside `outer`.
 */
static bool rect_contains(GuiRect outer, GuiRect inner)
{
    return outer.x1 <= inner.x1 && outer.y1 <= inner.y1 && outer.x2 >= inner.x2 &&
           outer.y2 >= inner.y2;
}

/**
 * Return true if rectangles `a` and `b` overlap or share a 1-pixel border.
 * Adjacent dirty rects are merged because splitting adjacent draws saves zero fill work.
 * @param a  First rectangle.
 * @param b  Second rectangle.
 * @return   true if `a` and `b` intersect or touch with 0-pixel gap.
 */
static bool rect_touches_or_overlaps(GuiRect a, GuiRect b)
{
    return (int32_t)a.x1 <= (int32_t)b.x2 + 1 && (int32_t)b.x1 <= (int32_t)a.x2 + 1 &&
           (int32_t)a.y1 <= (int32_t)b.y2 + 1 && (int32_t)b.y1 <= (int32_t)a.y2 + 1;
}

/**
 * Compute pixel area of an inclusive rectangle using signed 32-bit arithmetic.
 * @param r  Input rectangle.
 * @return   Pixel count `(w * h)`, or 0 if degenerate (`x2 < x1` or `y2 < y1`).
 */
static int32_t rect_area_i32(GuiRect r)
{
    if (r.x2 < r.x1 || r.y2 < r.y1) return 0;
    return ((int32_t)r.x2 - (int32_t)r.x1 + 1) * ((int32_t)r.y2 - (int32_t)r.y1 + 1);
}

/**
 * Estimate extra ("wasted") pixels repainted if `a` and `b` are merged into one bounding box.
 * Used by `egui_invalidate` to decide whether keeping separate dirty rects or coalescing
 * them yields smaller total overdraw.
 * @param a  First rectangle.
 * @param b  Second rectangle.
 * @return   `area(union(a, b)) - (area(a) + area(b))`, clamped to `>= 0`.
 */
static int32_t rect_merge_waste(GuiRect a, GuiRect b)
{
    GuiRect u = a;
    rect_merge(&u, b);
    int32_t wasted = rect_area_i32(u) - (rect_area_i32(a) + rect_area_i32(b));
    return wasted > 0 ? wasted : 0;
}

/**
 * Repeatedly coalesce any touching/overlapping pairs in `ctx->dirty_rects[]`
 * after a rect expansion so the dirty-rect list remains pairwise disjoint.
 * @param ctx  Context owning the dirty-rect array.
 */
static void dirty_collapse_overlaps(GuiCtx *ctx)
{
    bool merged = true;
    while (merged && ctx->dirty_count > 1u) {
        merged = false;
        for (uint8_t i = 0u; i < ctx->dirty_count && !merged; i++) {
            for (uint8_t j = (uint8_t)(i + 1u); j < ctx->dirty_count; j++) {
                if (rect_touches_or_overlaps(ctx->dirty_rects[i], ctx->dirty_rects[j])) {
                    rect_merge(&ctx->dirty_rects[i], ctx->dirty_rects[j]);
                    for (uint8_t k = (uint8_t)(j + 1u); k < ctx->dirty_count; k++) {
                        ctx->dirty_rects[k - 1u] = ctx->dirty_rects[k];
                    }
                    ctx->dirty_count--;
                    merged = true;
                    break;
                }
            }
        }
    }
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
        n->tag = TAG_ANY;
        n->state = 0;
        n->dirty = 0;
        n->reserved = EGUI_NODE_FREE;
        n->class_mask = 0;
        n->parent = EGUI_NULL_IDX;
        n->first_child = EGUI_NULL_IDX;
        n->next_sibling = EGUI_NULL_IDX;
        n->x = 0;
        n->y = 0;
        n->w = 0;
        n->h = 0;
#if EGUI_DESKTOP
        n->scroll_x = 0;
        n->scroll_y = 0;
        n->content_w = 0;
        n->content_h = 0;
        n->input_slot = EGUI_NULL_IDX;
        n->icon = 0u;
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
    egui__input_undo_clear(ctx, EGUI_NULL_IDX);
#if EGUI_DESKTOP
    ctx->font_backend = (const GuiFontBackend *)0;
    ctx->render_backend = (const GuiRenderBackend *)0;
    egui__ime_clear(ctx);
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
#if EGUI_USE_TABS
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
#endif
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        ctx->canvases[i].node = EGUI_NULL_IDX;
        ctx->canvases[i].on_draw = (GuiCanvasDrawFn)0;
    }
#if EGUI_USE_LIST
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        ctx->lists[i].node = EGUI_NULL_IDX;
        ctx->lists[i].row_count = 0u;
        ctx->lists[i].col_count = 1u;
        ctx->lists[i].sort_col = -1;
        ctx->lists[i].sort_dir = (uint8_t)EGUI_SORT_NONE;
        ctx->lists[i].resizable = true;
        ctx->lists[i].multi_select = false;
        ctx->lists[i].multi_count = 0u;
        ctx->lists[i].row_height = EGUI_LAYOUT_LIST_ROW_H;
        ctx->lists[i].header_height = 0;
        ctx->lists[i].headers = (const char *const *)0;
        for (uint8_t c = 0; c < EGUI_LIST_MAX_COLS; c++)
            ctx->lists[i].col_widths[c] = 0u;
        ctx->lists[i].scroll_y = 0;
        ctx->lists[i].scroll_x = 0;
        ctx->lists[i].selected_row = -1;
        ctx->lists[i].hover_row = -1;
        ctx->lists[i].get_cell = (GuiListCellFn)0;
        ctx->lists[i].draw_cell = (GuiListDrawCellFn)0;
        ctx->lists[i].on_select = (void (*)(GuiIdx, uint32_t, void *))0;
        ctx->lists[i].on_activate = (void (*)(GuiIdx, uint32_t, void *))0;
        ctx->lists[i].on_header_click = (void (*)(GuiIdx, uint8_t, void *))0;
    }
#endif
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        ctx->anims[i].node = EGUI_NULL_IDX;
        ctx->anims[i].ease = (uint8_t)EGUI_EASE_LINEAR;
        ctx->anims[i].active = 0u;
        ctx->anims[i].tag = 0u;
        ctx->anims[i].gen = 0u;
        ctx->anims[i].start_val = 0;
        ctx->anims[i].end_val = 0;
        ctx->anims[i].elapsed_ms = 0u;
        ctx->anims[i].duration_ms = 0u;
        ctx->anims[i].on_step = (GuiAnimStepFn)0;
        ctx->anims[i].on_done = (GuiAnimDoneFn)0;
    }
    ctx->anim_gen = 0u;
    ctx->anim_tick_node = EGUI_NULL_IDX;
    ctx->anim_tick_node_removed = false;
    ctx->open_select = EGUI_NULL_IDX;
    ctx->select_hover_item = -1;
    ctx->select_scroll = 0u;
    ctx->spin_hover_part = 0;
    ctx->spin_press_part = 0;
    ctx->sb_drag_node = EGUI_NULL_IDX;
    ctx->sb_hover_node = EGUI_NULL_IDX;
    ctx->sb_drag_offset = 0;
    ctx->sb_drag_axis = 0u;
    ctx->sb_hover_axis = 0u;
#if EGUI_USE_LIST
    ctx->list_resize_node = EGUI_NULL_IDX;
    ctx->list_resize_col = -1;
    ctx->list_hover_div = -1;
    ctx->list_resize_start_x = 0;
    ctx->list_resize_start_w = 0u;
#endif
#if EGUI_USE_SPLITTER
    egui__splitter_init(ctx);
#endif
#if EGUI_USE_ACCORDION
    egui__accordion_init(ctx);
#endif
#if EGUI_USE_TREE
    egui__tree_init(ctx);
#endif
#if EGUI_USE_TEXTAREA
    egui__textarea_init(ctx);
#endif
#if EGUI_USE_KEYBOARD
    egui__keyboard_init(ctx);
#endif
#if EGUI_USE_ROLLER
    egui__roller_init(ctx);
#endif
#if EGUI_USE_PAGEVIEW
    egui__pageview_init(ctx);
#endif
#if EGUI_USE_ARC_LED
    egui__arc_led_init(ctx);
#endif
#if EGUI_USE_CHART
    egui__chart_init(ctx);
#endif
#if EGUI_USE_GAUGE
    egui__gauge_init(ctx);
#endif
#if EGUI_USE_COMBOBOX
    egui__combobox_init(ctx);
#endif
#if EGUI_USE_PICKERS
    egui__datepicker_init(ctx);
    egui__colorpicker_init(ctx);
#endif
#if EGUI_USE_POPOVER_DRAWER
    egui__overlays_init(ctx);
#endif
#if EGUI_USE_OVERLAYS
    egui__palette_init(ctx);
#endif
#if EGUI_USE_NAV
    egui__nav_init(ctx);
#endif
#if EGUI_USE_GRIDVIEW
    egui__gridview_init(ctx);
#endif
    egui__richtext_init(ctx);
#if EGUI_USE_DOCVIEW
    egui__docview_init(ctx);
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    egui__custom_init(ctx);
#endif
#if EGUI_USE_TRANSITIONS
    egui__transition_init(ctx);
#endif
    ctx->modal_depth = 0u;
    for (uint8_t m = 0u; m < (uint8_t)EGUI_MODAL_MAX_DEPTH; m++) {
        ctx->modal_stack[m].node = EGUI_NULL_IDX;
        ctx->modal_stack[m].prev_focus = EGUI_NULL_IDX;
        ctx->modal_stack[m].dismiss_backdrop = true;
        ctx->modal_stack[m].on_close = (void (*)(GuiIdx, void *))0;
    }
#if EGUI_USE_MENU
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
        ctx->menu.sub[lv].scroll_item = 0u;
    }
    ctx->menu.owner_menubar = EGUI_NULL_IDX;
    ctx->menu.owner_bar_idx = -1;
    ctx->menu.scroll_item = 0u;
    ctx->menu.on_select_path = (void (*)(const uint16_t *, uint8_t, void *))0;
    ctx->on_context_menu = (void (*)(GuiIdx, int16_t, int16_t, void *))0;
#endif
    ctx->on_shortcut = (GuiShortcutFn)0;
    ctx->tooltip_node = EGUI_NULL_IDX;
    ctx->tooltip_hover_ms = 0;
    ctx->pointer_x = 0;
    ctx->pointer_y = 0;
    ctx->click_age_ms = 0u;
    ctx->last_click_x = 0;
    ctx->last_click_y = 0;
    ctx->last_click_node = EGUI_NULL_IDX;
    ctx->click_count = 0u;
    ctx->toast_count = 0u;
    for (uint8_t ti = 0u; ti < (uint8_t)EGUI_TOAST_MAX; ti++) {
        ctx->toasts[ti].text[0] = '\0';
        ctx->toasts[ti].kind = (uint8_t)EGUI_TOAST_INFO;
        ctx->toasts[ti].remaining_ms = 0u;
        ctx->toasts[ti].elapsed_ms = 0u;
        ctx->toasts[ti].total_ms = 0u;
        ctx->toasts[ti].visible = false;
    }
    ctx->dnd.active = false;
    ctx->dnd.pending = false;
    ctx->dnd.accepted = false;
    ctx->dnd.source = EGUI_NULL_IDX;
    ctx->dnd.target = EGUI_NULL_IDX;
    ctx->dnd.start_x = 0;
    ctx->dnd.start_y = 0;
    ctx->dnd.cur_x = 0;
    ctx->dnd.cur_y = 0;
    ctx->dnd.payload_id = 0u;
    ctx->dnd.payload_ptr = (void *)0;
    ctx->dnd.label[0] = '\0';
    ctx->dnd.on_dnd = (GuiDndFn)0;
    ctx->anim_ms = 0u;
    ctx->hal = hal;
    ctx->user_data = (void *)0;
    ctx->dirty_rect = (GuiRect){0, 0, (int16_t)(hal.screen_w - 1), (int16_t)(hal.screen_h - 1)};
    ctx->has_dirty = (hal.screen_w > 0 && hal.screen_h > 0);
    ctx->dirty_rects[0] = ctx->dirty_rect;
    ctx->dirty_count = ctx->has_dirty ? 1u : 0u;
    ctx->relayout = true;
    ctx->touch_active = false;
    ctx->key_mods = EGUI_MOD_NONE;
    ctx->debug_flags = 0u;
    ctx->tile_buf_idx = 0u;
#if EGUI_DESKTOP
    ctx->dpi_scale_q8 = 256u;
    ctx->sb_clock_ms = 0u;
    ctx->sb_last_ms = 0u;
    ctx->sb_active_node = EGUI_NULL_IDX;
    ctx->sb_alpha = 0u;
#endif
}

/**
 * Return the human-readable semantic version string of the compiled eGUI library.
 * @return Null-terminated static version string (`EGUI_VERSION_STR`).
 */
const char *egui_version_string(void)
{
    return EGUI_VERSION_STR;
}

/**
 * Return the packed 24-bit library version integer (`(major<<16)|(minor<<8)|patch`).
 * @return Packed `EGUI_VERSION_HEX`.
 */
uint32_t egui_version_number(void)
{
    return EGUI_VERSION_HEX;
}

/**
 * Return the FNV-1a ABI fingerprint compiled into the library (`egui_caller_abi_fingerprint()`).
 * Bindings and C++ wrappers compare their header fingerprint against this value.
 * @return 32-bit ABI fingerprint hash.
 */
uint32_t egui_abi_fingerprint(void)
{
    return egui_caller_abi_fingerprint();
}

/**
 * Verify caller header ABI compatibility against the linked library and initialize `ctx`.
 * Prefer the `EGUI_INIT_CHECKED(ctx, hal, sheet)` macro so `expected_abi` is
 * computed from the caller's translation-unit headers.
 * @param ctx           Context to initialize.
 * @param hal           Hardware abstraction callbacks and screen geometry.
 * @param sheet         Active stylesheet (may be NULL).
 * @param expected_abi  Caller ABI fingerprint (`egui_caller_abi_fingerprint()`).
 * @return              true if ABI matches and initialization ran; false otherwise.
 */
bool egui_init_checked(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet, uint32_t expected_abi)
{
    if (!ctx || expected_abi != egui_abi_fingerprint()) return false;
    egui_init(ctx, hal, sheet);
    return true;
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
    const GuiRenderBackend *rb = ctx->render_backend;
    uint16_t dpi = ctx->dpi_scale_q8;
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    const GuiCustomWidgetOps *ctypes[EGUI_MAX_CUSTOM_TYPES];
    uint8_t ctype_count = ctx->custom_type_count;
    if (ctype_count > (uint8_t)EGUI_MAX_CUSTOM_TYPES) {
        ctype_count = (uint8_t)EGUI_MAX_CUSTOM_TYPES;
    }
    for (uint8_t ci = 0u; ci < ctype_count; ci++)
        ctypes[ci] = ctx->custom_types[ci];
#endif
    void *user = ctx->user_data;
    if (ctx->root != EGUI_NULL_IDX && node_alive(ctx, ctx->root)) {
        egui_remove_node(ctx, ctx->root);
    }
    egui_init(ctx, hal, sheet);
    ctx->font = font;
#if EGUI_DESKTOP
    ctx->font_backend = fb;
    ctx->render_backend = rb;
    ctx->dpi_scale_q8 = dpi;
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    ctx->custom_type_count = ctype_count;
    for (uint8_t ci = 0u; ci < ctype_count; ci++)
        ctx->custom_types[ci] = ctypes[ci];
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
    ctx->dirty_count = 0u;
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

/**
 * [Desktop only] Attach or clear an accelerated GPU rendering backend.
 * Invalidates the entire viewport so the next frame renders via the new backend.
 * @param ctx      Context (no-op if NULL).
 * @param backend  GPU render vtable, or NULL to revert to software tile rasterization.
 */
void egui_set_render_backend(GuiCtx *ctx, const GuiRenderBackend *backend)
{
    if (!ctx) return;
    ctx->render_backend = backend;
    if (ctx->hal.screen_w > 0 && ctx->hal.screen_h > 0) {
        egui_invalidate(ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                       (int16_t)(ctx->hal.screen_h - 1)});
    }
}

/**
 * [Desktop only] Set HiDPI scale factor in Q8 fixed point (`256 == 1.0x`), clamped to
 * `[1.0x, 3.0x]`. Invalidates the viewport when the scale factor actually changes.
 * @param ctx       Context (no-op if NULL).
 * @param scale_q8  Scale multiplier in Q8 (`256` to `768`).
 */
void egui_set_dpi_scale(GuiCtx *ctx, uint16_t scale_q8)
{
    if (!ctx) return;
    if (scale_q8 < 256u) scale_q8 = 256u;
    if (scale_q8 > 768u) scale_q8 = 768u;
    if (ctx->dpi_scale_q8 == scale_q8) return;
    ctx->dpi_scale_q8 = scale_q8;
    if (ctx->hal.screen_w > 0 && ctx->hal.screen_h > 0) {
        egui_invalidate(ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                       (int16_t)(ctx->hal.screen_h - 1)});
    }
}

/**
 * [Desktop only] Bind a built-in vector icon (`GuiIconId`) to a node.
 * Triggers relayout and node invalidation if the icon ID changed.
 * @param ctx   Context.
 * @param idx   Live target node index.
 * @param icon  Icon identifier (`EGUI_ICON_NONE` to clear).
 */
void egui_set_icon(GuiCtx *ctx, GuiIdx idx, GuiIconId icon)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return;
    if (ctx->nodes[idx].icon == (uint8_t)icon) return;
    ctx->nodes[idx].icon = (uint8_t)icon;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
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
        ctx->dirty_rect =
            (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1)};
        ctx->has_dirty = (ctx->hal.screen_w > 0 && ctx->hal.screen_h > 0);
        ctx->dirty_rects[0] = ctx->dirty_rect;
        ctx->dirty_count = ctx->has_dirty ? 1u : 0u;
    } else {
        GuiNode *par = &ctx->nodes[parent];
        if (par->first_child == EGUI_NULL_IDX) {
            par->first_child = idx;
        } else {
            GuiIdx c = par->first_child;
            while (ctx->nodes[c].next_sibling != EGUI_NULL_IDX)
                c = ctx->nodes[c].next_sibling;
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
    n->scroll_x = 0;
    n->scroll_y = 0;
    n->content_w = 0;
    n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
    n->icon = 0u;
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
static void free_subtree(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def)
{
    GuiNode *n = &ctx->nodes[idx];
    GuiIdx c = n->first_child;
    while (c != EGUI_NULL_IDX) {
        GuiIdx next = ctx->nodes[c].next_sibling;
        free_subtree(ctx, c, def);
        c = next;
    }
    egui_invalidate_node(ctx, idx);
    if (ctx->pressed_node == idx) {
        ctx->pressed_node = EGUI_NULL_IDX;
        ctx->spin_press_part = 0;
    }
    if (ctx->touch_node == idx) {
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
    }
    if (ctx->focused_node == idx) {
        ctx->focused_node = EGUI_NULL_IDX;
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
    }
    if (ctx->hovered_node == idx) {
        ctx->hovered_node = EGUI_NULL_IDX;
        ctx->spin_hover_part = 0;
    }
    if (ctx->last_click_node == idx) {
        ctx->last_click_node = EGUI_NULL_IDX;
        ctx->click_count = 0u;
    }
    egui__input_undo_clear(ctx, idx);
    if (ctx->sb_drag_node == idx) {
        ctx->sb_drag_node = EGUI_NULL_IDX;
        ctx->sb_drag_axis = 0u;
    }
    if (ctx->sb_hover_node == idx) {
        ctx->sb_hover_node = EGUI_NULL_IDX;
        ctx->sb_hover_axis = 0u;
    }
#if EGUI_DESKTOP
    if (ctx->sb_active_node == idx) {
        ctx->sb_active_node = EGUI_NULL_IDX;
        ctx->sb_alpha = 0u;
    }
#endif
    if (ctx->open_select == idx) {
        ctx->open_select = EGUI_NULL_IDX;
        ctx->select_hover_item = -1;
        ctx->select_scroll = 0u;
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
#if EGUI_USE_TABS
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
#endif
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        if (ctx->canvases[i].node == idx) {
            ctx->canvases[i].node = EGUI_NULL_IDX;
            ctx->canvases[i].on_draw = (GuiCanvasDrawFn)0;
        }
    }
#if EGUI_USE_LIST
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
            ctx->lists[i].scroll_y = 0;
            ctx->lists[i].scroll_x = 0;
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
#endif
#if EGUI_USE_SPLITTER
    egui__splitter_free(ctx, idx);
#endif
#if EGUI_USE_ACCORDION
    egui__accordion_free(ctx, idx);
#endif
#if EGUI_USE_TREE
    egui__tree_free(ctx, idx);
#endif
#if EGUI_USE_TEXTAREA
    egui__textarea_free(ctx, idx);
#endif
#if EGUI_USE_KEYBOARD
    egui__keyboard_free(ctx, idx);
#endif
#if EGUI_USE_ROLLER
    egui__roller_free(ctx, idx);
#endif
#if EGUI_USE_PAGEVIEW
    egui__pageview_free(ctx, idx);
#endif
#if EGUI_USE_ARC_LED
    egui__arc_led_free(ctx, idx);
#endif
#if EGUI_USE_CHART
    egui__chart_free(ctx, idx);
#endif
#if EGUI_USE_GAUGE
    egui__gauge_free(ctx, idx);
#endif
#if EGUI_USE_COMBOBOX
    egui__combobox_free(ctx, idx);
#endif
#if EGUI_USE_PICKERS
    egui__datepicker_free(ctx, idx);
    egui__colorpicker_free(ctx, idx);
#endif
#if EGUI_USE_POPOVER_DRAWER
    egui__overlays_free(ctx, idx);
#endif
#if EGUI_USE_OVERLAYS
    egui__palette_free_node(ctx, idx, def);
#endif
#if EGUI_USE_NAV
    egui__nav_free(ctx, idx);
#endif
#if EGUI_USE_GRIDVIEW
    egui__gridview_free(ctx, idx);
#endif
    egui__richtext_free(ctx, idx);
#if EGUI_USE_DOCVIEW
    egui__docview_free(ctx, idx);
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    egui__custom_free(ctx, idx, def);
#endif
#if EGUI_USE_TRANSITIONS
    egui__transition_free(ctx, idx);
#endif
#if EGUI_USE_MENU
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
#endif
    if (ctx->tooltip_node == idx) {
        ctx->tooltip_node = EGUI_NULL_IDX;
        ctx->tooltip_hover_ms = 0;
    }
    egui__dnd_on_node_free(ctx, idx, def);
    {
        uint8_t out = 0u;
        uint8_t d = ctx->modal_depth;
        if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
        for (uint8_t m = 0u; m < d; m++) {
            if (ctx->modal_stack[m].node == idx) continue;
            if (ctx->modal_stack[m].prev_focus == idx) {
                ctx->modal_stack[m].prev_focus = EGUI_NULL_IDX;
            }
            ctx->modal_stack[out++] = ctx->modal_stack[m];
        }
        ctx->modal_depth = out;
        for (uint8_t m = out; m < (uint8_t)EGUI_MODAL_MAX_DEPTH; m++) {
            ctx->modal_stack[m].node = EGUI_NULL_IDX;
            ctx->modal_stack[m].prev_focus = EGUI_NULL_IDX;
            ctx->modal_stack[m].dismiss_backdrop = true;
            ctx->modal_stack[m].on_close = (void (*)(GuiIdx, void *))0;
        }
    }
#if EGUI_DESKTOP
    if (n->input_slot < EGUI_MAX_INPUTS) {
        ctx->inputs[n->input_slot].node = EGUI_NULL_IDX;
        ctx->inputs[n->input_slot].buf = (char *)0;
        ctx->inputs[n->input_slot].flags = 0u;
        ctx->inputs[n->input_slot].filter = (GuiInputFilterFn)0;
        ctx->inputs[n->input_slot].on_change = (void (*)(GuiIdx, const char *, void *))0;
        ctx->inputs[n->input_slot].on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    n->scroll_x = 0;
    n->scroll_y = 0;
    n->content_w = 0;
    n->content_h = 0;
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
    if (idx == ctx->anim_tick_node) ctx->anim_tick_node_removed = true;
    n->reserved = EGUI_NODE_FREE;
    n->class_mask = 0;
    n->parent = EGUI_NULL_IDX;
    n->first_child = EGUI_NULL_IDX;
    n->x = n->y = n->w = n->h = 0;
#if EGUI_DESKTOP
    n->scroll_x = 0;
    n->scroll_y = 0;
    n->content_w = 0;
    n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
    n->icon = 0u;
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
    EguiFreeDeferred def = {0};
    free_subtree(ctx, idx, &def);
    egui_request_relayout(ctx);
    if (def.ac_on_close) def.ac_on_close(ctx->user_data);
    if (def.has_dnd_cancel && def.dnd_cb) {
        (void)def.dnd_cb(def.dnd_src, def.dnd_tgt, EGUI_DND_CANCEL, def.dnd_x, def.dnd_y,
                         def.dnd_pid, def.dnd_pptr, ctx->user_data);
    }
#if EGUI_USE_CUSTOM_WIDGETS
    for (uint16_t ci = 0u; ci < def.custom_destroy_count; ci++) {
        if (def.custom_destroy[ci].on_destroy) {
            def.custom_destroy[ci].on_destroy(def.custom_destroy[ci].node,
                                              def.custom_destroy[ci].widget_user, ctx->user_data);
        }
    }
#endif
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
    if (!n->text && !text) return;
    /* the pointer is stored, not copied: callers pass static/const strings.
     * Callers may also mutate a static buffer in place and call egui_set_text
     * with the same pointer, so n->text == text must still invalidate and
     * check auto-sized dimensions against the current text.
     * Measure using active font backend/bitmap font so auto-sized nodes relayout
     * accurately (including FreeType proportional glyphs and multi-line text). */
    bool same_ptr = (n->text == text);
    bool resize = false;
    if (!(n->reserved & EGUI_SIZE_PINNED)) {
        CssComputed st;
        egui_resolve_style(ctx, n, &st);
        int16_t ow = 0, oh = 0, nw = 0, nh = 0;
        bool wrap = (st.white_space == WHITE_SPACE_NORMAL);
        if (!wrap && !same_ptr && n->text) {
            for (const char *p = n->text; *p; p++) {
                if (*p == '\n') {
                    wrap = true;
                    break;
                }
            }
        }
        if (!wrap && text) {
            for (const char *p = text; *p; p++) {
                if (*p == '\n') {
                    wrap = true;
                    break;
                }
            }
        }
        if (wrap) {
            int16_t aw = (int16_t)(n->w - 2 * ((int16_t)st.pad_x + st.border_w));
            if (aw <= 0) aw = 32767;
            if (!same_ptr) egui_measure_text_wrapped(ctx, n->text, st.font_size, aw, &ow, &oh);
            egui_measure_text_wrapped(ctx, text, st.font_size, aw, &nw, &nh);
        } else {
            if (!same_ptr) egui_measure_text(ctx, n->text, st.font_size, &ow, &oh);
            egui_measure_text(ctx, text, st.font_size, &nw, &nh);
        }
        if (same_ptr) {
            int16_t pad_x2 = (int16_t)(2 * ((int16_t)st.pad_x + st.border_w));
            int16_t pad_y2 = (int16_t)(2 * ((int16_t)st.pad + st.border_w));
            int16_t cur_iw = (int16_t)(n->w - pad_x2);
            int16_t cur_ih = (int16_t)(n->h - pad_y2);
            resize = (n->w <= 0 || n->h <= 0 || (st.w_unit == UNIT_AUTO && nw != cur_iw) ||
                      (st.h_unit == UNIT_AUTO && nh != cur_ih));
        } else {
            resize = (ow != nw || oh != nh);
        }
    }
    egui_invalidate_node(ctx, idx);
    n->text = text;
    if (resize)
        egui_request_relayout(ctx);
    else
        egui_invalidate_node(ctx, idx);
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
    if (st.position != POS_ABSOLUTE)
        egui_request_relayout(ctx);
    else if (n->first_child != EGUI_NULL_IDX)
        egui_layout_subtree(ctx, idx);
}

/**
 * Release a pinned node size (clears EGUI_SIZE_PINNED) so CSS layout rules
 * compute the node's width and height again on the next relayout.
 *
 * @param ctx  Context.
 * @param idx  Target node.
 */
void egui_clear_size(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if ((n->reserved & EGUI_SIZE_PINNED) == 0u) return;
    egui_invalidate_node(ctx, idx);
    n->reserved &= (uint8_t)~EGUI_SIZE_PINNED;
    egui_request_relayout(ctx);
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
#if EGUI_USE_TRANSITIONS
        EguiTransSnap snap;
        egui__transition_begin(ctx, idx, &snap);
#endif
        ctx->nodes[idx].class_mask = next;
#if EGUI_USE_TRANSITIONS
        egui__transition_commit(ctx, idx, &snap);
#endif
        egui_request_relayout(ctx);
    }
}

/**
 * Clear one or more CSS class bits from a node's `class_mask`.
 * Captures pre/post style snapshots when CSS transitions are enabled and requests relayout.
 * @param ctx  Context.
 * @param idx  Target node index.
 * @param cls  Bitmask of class bits to remove.
 */
void egui_remove_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx)) return;
    GuiClassMask next = (GuiClassMask)(ctx->nodes[idx].class_mask & (GuiClassMask)~cls);
    if (next != ctx->nodes[idx].class_mask) {
#if EGUI_USE_TRANSITIONS
        EguiTransSnap snap;
        egui__transition_begin(ctx, idx, &snap);
#endif
        ctx->nodes[idx].class_mask = next;
#if EGUI_USE_TRANSITIONS
        egui__transition_commit(ctx, idx, &snap);
#endif
        egui_request_relayout(ctx);
    }
}

/**
 * XOR-toggle CSS class bit(s) on a node, triggering transitions (if configured) and relayout.
 * @param ctx  Context.
 * @param idx  Target node index.
 * @param cls  Non-zero bitmask of class bits to flip.
 */
void egui_toggle_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx) || cls == 0) return;
#if EGUI_USE_TRANSITIONS
    EguiTransSnap snap;
    egui__transition_begin(ctx, idx, &snap);
#endif
    ctx->nodes[idx].class_mask ^= cls;
#if EGUI_USE_TRANSITIONS
    egui__transition_commit(ctx, idx, &snap);
#endif
    egui_request_relayout(ctx);
}

/**
 * Internal helper to set or clear interactive state flag bit(s) (`ST_*`) on a node,
 * driving CSS state transitions and invalidating the node when the state changes.
 * @param ctx        Context.
 * @param idx        Target node index.
 * @param state_bit  Bitmask of `ST_*` state bits.
 * @param on         true to set bits, false to clear bits.
 */
void egui__set_node_state_bit(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on)
{
    if (!node_alive(ctx, idx)) return;
    uint8_t s = ctx->nodes[idx].state;
    if (on)
        s |= state_bit;
    else
        s &= (uint8_t)~state_bit;
    if (s != ctx->nodes[idx].state) {
#if EGUI_USE_TRANSITIONS
        EguiTransSnap snap;
        egui__transition_begin(ctx, idx, &snap);
#endif
        ctx->nodes[idx].state = s;
#if EGUI_USE_TRANSITIONS
        egui__transition_commit(ctx, idx, &snap);
#endif
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Set or clear a node state bit (`ST_PRESSED`, `ST_FOCUSED`, `ST_CHECKED`, `ST_DISABLED`,
 * `ST_HOVERED`) and schedule a repaint/transition if modified.
 * @param ctx        Context.
 * @param idx        Target node index.
 * @param state_bit  One or more `ST_*` flags.
 * @param on         true to assert the bit(s), false to clear.
 */
void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on)
{
    egui__set_node_state_bit(ctx, idx, state_bit, on);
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
    if (visible)
        ctx->nodes[idx].reserved &= (uint8_t)~EGUI_NODE_HIDDEN;
    else
        ctx->nodes[idx].reserved |= EGUI_NODE_HIDDEN;
    if (ctx->nodes[idx].reserved != prev) {
        if (!visible) {
            if (ctx->hovered_node != EGUI_NULL_IDX &&
                (!egui__node_alive(ctx, ctx->hovered_node) ||
                 egui__ancestor_hidden_in_overlay(ctx, ctx->hovered_node))) {
                egui__clear_hover(ctx);
            }
            if (ctx->tooltip_node != EGUI_NULL_IDX &&
                (!egui__node_alive(ctx, ctx->tooltip_node) ||
                 egui__ancestor_hidden_in_overlay(ctx, ctx->tooltip_node))) {
                egui__hide_active_tooltip(ctx);
            }
        }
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
    if (!ctx || ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) return;
    if (!rect_valid(r)) return;
    if (r.x1 < 0) r.x1 = 0;
    if (r.y1 < 0) r.y1 = 0;
    if (r.x2 >= ctx->hal.screen_w) r.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (r.y2 >= ctx->hal.screen_h) r.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (!rect_valid(r)) return;
    if (!ctx->has_dirty) {
        ctx->dirty_rect = r;
        ctx->dirty_rects[0] = r;
        ctx->dirty_count = 1u;
        ctx->has_dirty = true;
        return;
    }
    rect_merge(&ctx->dirty_rect, r);
    if (ctx->dirty_count == 0u) {
        ctx->dirty_rects[0] = ctx->dirty_rect;
        ctx->dirty_count = 1u;
        return;
    }
    for (uint8_t i = 0u; i < ctx->dirty_count; i++) {
        if (rect_contains(ctx->dirty_rects[i], r)) return;
    }
    uint8_t best_close = 0xFFu;
    int32_t best_close_waste = 1025;
    for (uint8_t i = 0u; i < ctx->dirty_count; i++) {
        if (rect_touches_or_overlaps(ctx->dirty_rects[i], r)) {
            best_close = i;
            break;
        }
        int32_t w = rect_merge_waste(ctx->dirty_rects[i], r);
        if (w < best_close_waste) {
            best_close_waste = w;
            best_close = i;
        }
    }
    if (best_close != 0xFFu) {
        rect_merge(&ctx->dirty_rects[best_close], r);
        dirty_collapse_overlaps(ctx);
        return;
    }
    if (ctx->dirty_count < (uint8_t)EGUI_MAX_DIRTY_RECTS) {
        ctx->dirty_rects[ctx->dirty_count++] = r;
        return;
    }
    uint8_t best_i = 0u;
    int32_t best_waste = rect_merge_waste(ctx->dirty_rects[0], r);
    for (uint8_t i = 1u; i < ctx->dirty_count; i++) {
        int32_t w = rect_merge_waste(ctx->dirty_rects[i], r);
        if (w < best_waste) {
            best_waste = w;
            best_i = i;
        }
    }
    rect_merge(&ctx->dirty_rects[best_i], r);
    dirty_collapse_overlaps(ctx);
}

/**
 * Return the number of disjoint dirty rectangles pending for the next frame.
 * @param ctx  Context (NULL or clean context returns 0).
 * @return     Dirty rectangle count in `[0, EGUI_MAX_DIRTY_RECTS]`.
 */
uint8_t egui_dirty_rect_count(const GuiCtx *ctx)
{
    if (!ctx || !ctx->has_dirty) return 0u;
    return (ctx->dirty_count > 0u) ? ctx->dirty_count : 1u;
}

/**
 * Retrieve the pending dirty rectangle at `index`.
 * @param ctx       Context.
 * @param index     Zero-based index `< egui_dirty_rect_count(ctx)`.
 * @param out_rect  Output dirty rectangle in screen coordinates.
 * @return          true on success; false if clean or `index` is out of range.
 */
bool egui_dirty_rect_at(const GuiCtx *ctx, uint8_t index, GuiRect *out_rect)
{
    if (!ctx || !ctx->has_dirty || !out_rect) return false;
    if (ctx->dirty_count == 0u) {
        if (index != 0u) return false;
        *out_rect = ctx->dirty_rect;
        return true;
    }
    if (index >= ctx->dirty_count) return false;
    *out_rect = ctx->dirty_rects[index];
    return true;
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
    int16_t x1 = n->x;
    int16_t y1 = n->y;
    int16_t x2 = egui__clamp_i16((int32_t)n->x + n->w - 1);
    int16_t y2 = egui__clamp_i16((int32_t)n->y + n->h - 1);
#if EGUI_DESKTOP
    if (ctx->sheet && n->tag != TAG_MODAL && n->tag != TAG_POPOVER) {
        static const int16_t k_spread[4] = {0, 6, 12, 20};
        static const int16_t k_dy[4] = {0, 2, 4, 8};
        CssComputed st;
        egui_resolve_style(ctx, n, &st);
        if (st.elevation > 0u) {
            uint8_t el = (st.elevation > 3u) ? 3u : st.elevation;
            int16_t spread = k_spread[el];
            int16_t dy = k_dy[el];
            int16_t top = (spread > dy) ? (int16_t)(spread - dy) : 0;
            x1 = egui__clamp_i16((int32_t)x1 - spread);
            y1 = egui__clamp_i16((int32_t)y1 - top);
            x2 = egui__clamp_i16((int32_t)x2 + spread);
            y2 = egui__clamp_i16((int32_t)y2 + spread + dy);
        }
    }
#endif
    egui_invalidate(ctx, (GuiRect){x1, y1, x2, y2});
}

/**
 * Enable or disable runtime debug overlays (`EGUI_DEBUG_BOUNDS`, `EGUI_DEBUG_DIRTY`,
 * `EGUI_DEBUG_HUD`) and invalidate the screen when the bitmask changes.
 * @param ctx    Context.
 * @param flags  Bitmask of `EGUI_DEBUG_*` flags.
 */
void egui_set_debug_flags(GuiCtx *ctx, uint8_t flags)
{
    if (!ctx) return;
    if (ctx->debug_flags != flags) {
        ctx->debug_flags = flags;
        egui_invalidate(ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                       (int16_t)(ctx->hal.screen_h - 1)});
    }
}

/**
 * Read the active `EGUI_DEBUG_*` debug overlay flags on `ctx`.
 * @param ctx  Context.
 * @return     Current debug bitmask (0 if `ctx` is NULL).
 */
uint8_t egui_get_debug_flags(const GuiCtx *ctx)
{
    return ctx ? ctx->debug_flags : 0u;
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
    egui_invalidate(
        ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1)});
    return true;
}

/* ------------------------- tree & overlay queries ------------------------- */
/**
 * Walk the parent chain from @p idx to find the nearest ancestor
 * (including idx itself) that is a MODAL, POPOVER, or DRAWER.
 *
 * @param ctx  Context.
 * @param idx  Node to start from.
 * @return      Overlay ancestor, or EGUI_NULL_IDX.
 */
GuiIdx egui__node_overlay_ancestor(const GuiCtx *ctx, GuiIdx idx)
{
    for (GuiIdx cur = idx; cur != EGUI_NULL_IDX && node_alive(ctx, cur);
         cur = ctx->nodes[cur].parent) {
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
bool egui__ancestor_hidden(const GuiCtx *ctx, GuiIdx idx)
{
    for (GuiIdx cur = idx; cur != EGUI_NULL_IDX && node_alive(ctx, cur);
         cur = ctx->nodes[cur].parent) {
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
 * Like `egui__ancestor_hidden`, but stops ascending once it reaches an actively open
 * modal/popover/drawer overlay after checking that overlay node's own visibility.
 */
bool egui__ancestor_hidden_in_overlay(const GuiCtx *ctx, GuiIdx idx)
{
    for (GuiIdx cur = idx; cur != EGUI_NULL_IDX && node_alive(ctx, cur);
         cur = ctx->nodes[cur].parent) {
        const GuiNode *cn = &ctx->nodes[cur];
        if (cn->reserved & EGUI_NODE_FREE) return true;
        if (cn->reserved & EGUI_NODE_HIDDEN) return true;
        CssComputed cst;
        egui_resolve_style(ctx, cn, &cst);
        if (cst.display == 1) return true;
        if (cn->tag == TAG_MODAL && egui__modal_contains(ctx, cur) && cur == egui_modal_top(ctx)) {
            return false;
        }
#if EGUI_USE_POPOVER_DRAWER
        if (cn->tag == TAG_POPOVER && egui_popover_is_open(ctx) && ctx->popover.node == cur) {
            return false;
        }
        if (cn->tag == TAG_DRAWER && egui_drawer_is_open(ctx) && ctx->drawer.node == cur) {
            return false;
        }
#endif
    }
    return false;
}
