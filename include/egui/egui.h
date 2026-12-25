/*
 * egui.h - embedded, CSS-compatible GUI core for Cortex-M4/M7, ESP32(-S3) and
 * RISC-V MCUs. C11, no float, no malloc, styles pre-compiled by tools/css2c.py.
 *
 * See README.md for the architecture.
 *
 * This is the umbrella public header of the toolkit. It pulls in:
 *   - egui_config.h  (configuration limits, EGUI_DESKTOP, EGUI_USE_* feature flags)
 *   - egui_types.h   (core types, tags, stylesheet/layout/render descriptors, node, HAL)
 *   - egui_widgets.h (per-widget slot structs, overlay states, GuiCtx)
 * and declares every public egui_* function the application layer needs.
 *
 * Conventions used throughout this header:
 *   - All coordinates are integer screen pixels (int16_t); the layout engine
 *     never uses floats or allocates memory.
 *   - Widgets are identified by a pool index (GuiIdx), never by pointer.
 *   - Callbacks receive `node` = the owning GuiIdx and `user` = ctx->user_data
 *     (see egui_set_user_data).
 *   - Functions that return bool report success/failure of the configuration
 *     call itself (e.g. "a slot was available"), not of the widget behaviour.
 */
#ifndef EGUI_H
#define EGUI_H

#include "egui/egui_config.h"
#include "egui/egui_types.h"
#include "egui/egui_version.h"
#include "egui/egui_widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------- API */

/* Core lifecycle and node management.
 *
 * egui_init initializes a zeroed GuiCtx: sets up the free list, stores hal,
 * sheet and user_data. Call once before any other egui_* function.
 *
 * egui_clear tears down the node tree and frees all slots, but keeps hal,
 * sheet, font and widget pools. Safe to call between sessions.
 *
 * egui_resize updates the viewport size and marks the root dirty.
 *
 * egui_set_theme swaps the active stylesheet at runtime.
 *
 * egui_set_font selects the static font atlas; egui_set_font_backend
 * (desktop only) selects a dynamic backend (e.g. FreeType).
 *
 * egui_add_node allocates a slot from the pool and attaches it as the last
 * child of `parent`. Returns the GuiIdx, or EGUI_NULL_IDX if the pool is
 * exhausted. The node is in "hidden" state until layout makes it visible.
 *
 * egui_remove_node detaches and returns the slot to the free list.
 *
 * egui_set_size pins the node's w/h (sets EGUI_SIZE_PINNED) so layout will
 * not re-resolve them from the stylesheet `auto` values.
 *
 * egui_add_class / egui_remove_class / egui_toggle_class modify the node's
 * class_mask, which affects style resolution on the next layout pass.
 *
 * egui_set_state / egui_toggle_state set or flip a single ST_* state bit.
 *
 * egui_set_visible marks a node and its subtree hidden/visible.
 *
 * egui_invalidate unions a screen rect into the dirty region for the next
 * paint. egui_invalidate_node does the same for the node's bounding box.
 *
 * egui_request_relayout forces a full layout pass on the next frame;
 * returns true if a relayout was actually needed (and requested). */
/* Version and ABI self-check helpers. */
EGUI_API const char *egui_version_string(void);
EGUI_API uint32_t egui_version_number(void);
EGUI_API uint32_t egui_abi_fingerprint(void);

static inline uint32_t egui_caller_abi_fingerprint(void)
{
    const uint32_t words[8] = {
        (uint32_t)EGUI_VERSION_HEX, (uint32_t)EGUI_DESKTOP,   (uint32_t)EGUI_COLOR_DEPTH,
        (uint32_t)EGUI_CLASS_BITS,  (uint32_t)EGUI_TILE_H,    (uint32_t)TAG_COUNT,
        (uint32_t)sizeof(GuiNode),  (uint32_t)sizeof(GuiCtx),
    };
    uint32_t h = 2166136261u;
    for (uint32_t i = 0u; i < 8u; i++) {
        uint32_t w = words[i];
        for (uint32_t b = 0u; b < 4u; b++) {
            h ^= (w & 0xFFu);
            h *= 16777619u;
            w >>= 8u;
        }
    }
    return h;
}

EGUI_API bool egui_init_checked(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet,
                                uint32_t expected_abi);

#define EGUI_INIT_CHECKED(ctx, hal, sheet) \
    egui_init_checked((ctx), (hal), (sheet), egui_caller_abi_fingerprint())

EGUI_API void egui_init(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet);
EGUI_API void egui_clear(GuiCtx *ctx);
EGUI_API void egui_resize(GuiCtx *ctx, int16_t w, int16_t h);
EGUI_API void egui_set_theme(GuiCtx *ctx, const GuiStylesheet *sheet);
EGUI_API void egui_set_font(GuiCtx *ctx, const GuiFont *font);
#if EGUI_DESKTOP
EGUI_API void egui_set_font_backend(GuiCtx *ctx, const GuiFontBackend *backend);
EGUI_API void egui_set_render_backend(GuiCtx *ctx, const GuiRenderBackend *backend);
EGUI_API void egui_set_dpi_scale(GuiCtx *ctx, uint16_t scale_q8);
EGUI_API void egui_set_icon(GuiCtx *ctx, GuiIdx idx, GuiIconId icon);
#endif
EGUI_API void egui_set_user_data(GuiCtx *ctx, void *user);
EGUI_API GuiIdx egui_add_node(GuiCtx *ctx, GuiIdx parent, uint8_t tag, GuiClassMask class_mask);
EGUI_API void egui_remove_node(GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
EGUI_API void egui_set_on_click(GuiCtx *ctx, GuiIdx idx, void (*on_click)(GuiIdx node, void *user));
EGUI_API void egui_set_size(GuiCtx *ctx, GuiIdx idx, int16_t w, int16_t h);
EGUI_API void egui_clear_size(GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_add_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls);
EGUI_API void egui_remove_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls);
EGUI_API void egui_toggle_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls);
EGUI_API void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on);
EGUI_API void egui_toggle_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit);
EGUI_API void egui_set_visible(GuiCtx *ctx, GuiIdx idx, bool visible);
EGUI_API bool egui_is_visible(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_invalidate(GuiCtx *ctx, GuiRect r);
EGUI_API void egui_invalidate_node(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint8_t egui_dirty_rect_count(const GuiCtx *ctx);
EGUI_API bool egui_dirty_rect_at(const GuiCtx *ctx, uint8_t index, GuiRect *out_rect);
EGUI_API bool egui_request_relayout(GuiCtx *ctx);

/* Style resolution and layout.
 *
 * egui_resolve_style walks the active stylesheet rules (pre-scan + full
 * pass) and fills `out` (a stack-allocated CssComputed) with the node's
 * final computed values.
 *
 * egui_layout performs a full measure + place pass over the visible tree,
 * updating every node's x/y/w/h.
 *
 * egui_layout_subtree re-lays out only the subtree rooted at `idx`. */
EGUI_API void egui_resolve_style(const GuiCtx *ctx, const GuiNode *n, CssComputed *out);
EGUI_API void egui_layout(GuiCtx *ctx);
EGUI_API void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx);

/* Input dispatch. */
EGUI_API void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
EGUI_API void egui_input_pointer_move(GuiCtx *ctx, int16_t x, int16_t y);
EGUI_API void egui_input_pointer_leave(GuiCtx *ctx);
EGUI_API GuiCursor egui_get_cursor(const GuiCtx *ctx);
EGUI_API void egui_input_focus_next(GuiCtx *ctx);
EGUI_API void egui_input_focus_prev(GuiCtx *ctx);
EGUI_API void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed);
EGUI_API void egui_input_key_mod(GuiCtx *ctx, GuiKey key, uint8_t mods, bool pressed);
EGUI_API uint8_t egui_input_get_mods(const GuiCtx *ctx);
EGUI_API uint8_t egui_input_click_count(const GuiCtx *ctx);
EGUI_API void egui_set_on_shortcut(GuiCtx *ctx, GuiShortcutFn cb);
EGUI_API GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from);
EGUI_API GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from);
EGUI_API GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y);

/* Single-line text input (TAG_INPUT) configuration and query. */
EGUI_API bool egui_input_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap,
                              const char *placeholder);
EGUI_API void egui_input_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                       void (*on_change)(GuiIdx node, const char *text, void *user),
                                       void (*on_submit)(GuiIdx node, const char *text,
                                                         void *user));
EGUI_API void egui_input_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_input_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_input_set_filter(GuiCtx *ctx, GuiIdx idx, GuiInputFilterFn filter);
EGUI_API void egui_input_text(GuiCtx *ctx, const char *utf8);
EGUI_API bool egui_input_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start,
                                       uint16_t *end);
EGUI_API bool egui_input_undo(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_input_redo(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_input_can_undo(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_input_can_redo(const GuiCtx *ctx, GuiIdx idx);

#if EGUI_DESKTOP
/* Desktop-only mouse wheel and IME input. */
EGUI_API void egui_input_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dx, int16_t dy);
EGUI_API void egui_input_set_composition(GuiCtx *ctx, const char *utf8);
EGUI_API void egui_input_set_composition_ex(GuiCtx *ctx, const char *utf8, int32_t cursor_cp,
                                            int32_t sel_len_cp);
EGUI_API bool egui_input_get_ime_rect(const GuiCtx *ctx, GuiRect *out);
#endif

/* Range / progress widgets (TAG_PROGRESS, TAG_SLIDER). */
EGUI_API bool egui_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                             int16_t value, int16_t step);
EGUI_API void egui_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
EGUI_API int16_t egui_get_value(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_set_on_value_change(GuiCtx *ctx, GuiIdx idx,
                                       void (*on_change)(GuiIdx node, int16_t value, void *user));

/* Dual-thumb range slider helpers (TAG_SLIDER). */
EGUI_API bool egui_slider_set_dual(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high);
EGUI_API bool egui_slider_is_dual(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_slider_set_values(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high);
EGUI_API bool egui_slider_get_values(const GuiCtx *ctx, GuiIdx idx, int16_t *out_low,
                                     int16_t *out_high);
EGUI_API void egui_slider_set_on_range_change(GuiCtx *ctx, GuiIdx idx,
                                              void (*on_change)(GuiIdx node, int16_t low,
                                                                int16_t high, void *user));

/* Select dropdown (TAG_SELECT). */
EGUI_API bool egui_select_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                                      uint16_t count, uint16_t selected);
EGUI_API uint16_t egui_select_get_index(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_select_set_index(GuiCtx *ctx, GuiIdx idx, uint16_t index);
EGUI_API void egui_select_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                        void (*on_change)(GuiIdx node, uint16_t index, void *user));
EGUI_API bool egui_has_open_popup(const GuiCtx *ctx);
EGUI_API bool egui_select_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect,
                                     int16_t *out_item_h);

/* Image widget (TAG_IMAGE) & bitmap blitter. */
EGUI_API bool egui_image_set(GuiCtx *ctx, GuiIdx idx, const GuiImage *img);
EGUI_API const GuiImage *egui_image_get(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_draw_image(GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, int16_t dst_x, int16_t dst_y,
                              const GuiImage *img, GuiColor tint);

/* Unified overlay layer: modal, popover, drawer, tooltip, toast & timer tick. */
EGUI_API void egui_modal_open(GuiCtx *ctx, GuiIdx modal_node, bool dismiss_backdrop,
                              void (*on_close)(GuiIdx modal_node, void *user));
EGUI_API void egui_modal_close(GuiCtx *ctx);
EGUI_API bool egui_modal_is_open(const GuiCtx *ctx);
EGUI_API uint8_t egui_modal_depth(const GuiCtx *ctx);
EGUI_API GuiIdx egui_modal_top(const GuiCtx *ctx);

#if EGUI_USE_POPOVER_DRAWER
EGUI_API void egui_popover_open(GuiCtx *ctx, GuiIdx popover_node, GuiIdx anchor_node,
                                GuiPopoverPlacement placement,
                                void (*on_close)(GuiIdx popover_node, void *user));
EGUI_API void egui_popover_close(GuiCtx *ctx);
EGUI_API bool egui_popover_is_open(const GuiCtx *ctx);
EGUI_API void egui_popover_set_arrow(GuiCtx *ctx, bool show_arrow);
EGUI_API bool egui_popover_rect(const GuiCtx *ctx, GuiRect *out_rect);

EGUI_API void egui_drawer_open(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                               bool dismiss_backdrop,
                               void (*on_close)(GuiIdx drawer_node, void *user));
EGUI_API void egui_drawer_open_animated(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge,
                                        int16_t size_px, bool dismiss_backdrop,
                                        uint16_t duration_ms,
                                        void (*on_close)(GuiIdx drawer_node, void *user));
EGUI_API void egui_drawer_close(GuiCtx *ctx);
EGUI_API void egui_drawer_close_animated(GuiCtx *ctx, uint16_t duration_ms);
EGUI_API bool egui_drawer_is_open(const GuiCtx *ctx);
EGUI_API bool egui_drawer_rect(const GuiCtx *ctx, GuiRect *out_rect);
EGUI_API int16_t egui_drawer_get_offset(const GuiCtx *ctx);
#endif

#if EGUI_USE_MENU
EGUI_API void egui_menu_open(GuiCtx *ctx, int16_t x, int16_t y, const GuiMenuItem *items,
                             uint16_t count, void (*on_select)(uint16_t index, void *user));
EGUI_API void egui_menu_close(GuiCtx *ctx);
EGUI_API bool egui_menu_is_open(const GuiCtx *ctx);
EGUI_API bool egui_menu_rect(const GuiCtx *ctx, GuiRect *out_rect);
EGUI_API bool egui_menu_level_rect(const GuiCtx *ctx, uint8_t level, GuiRect *out_rect);
EGUI_API uint8_t egui_menu_depth(const GuiCtx *ctx);
EGUI_API void egui_menu_set_on_select_path(GuiCtx *ctx, void (*cb)(const uint16_t *path,
                                                                   uint8_t depth, void *user));
EGUI_API bool egui_menubar_set_menus(GuiCtx *ctx, GuiIdx idx, const GuiMenubarMenu *menus,
                                     uint16_t count, GuiMenubarSelectFn on_select);
EGUI_API bool egui_menubar_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t menu_idx,
                                     GuiRect *out_rect);
EGUI_API void egui_set_on_context_menu(GuiCtx *ctx, void (*cb)(GuiIdx hit_node, int16_t x,
                                                               int16_t y, void *user));
EGUI_API void egui_input_context_menu(GuiCtx *ctx, int16_t x, int16_t y);
#endif

EGUI_API bool egui_set_tooltip(GuiCtx *ctx, GuiIdx idx, const char *text);
EGUI_API const char *egui_get_tooltip(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_tooltip_rect(const GuiCtx *ctx, GuiRect *out_rect);

/* Zero-malloc Drag & Drop API. */
EGUI_API void egui_dnd_set_handler(GuiCtx *ctx, GuiDndFn on_dnd);
EGUI_API bool egui_dnd_begin(GuiCtx *ctx, GuiIdx source, uint32_t payload_id, void *payload_ptr,
                             const char *label, bool immediate);
EGUI_API void egui_dnd_cancel(GuiCtx *ctx);
EGUI_API bool egui_dnd_is_active(const GuiCtx *ctx);
EGUI_API GuiIdx egui_dnd_source(const GuiCtx *ctx);
EGUI_API GuiIdx egui_dnd_target(const GuiCtx *ctx);
EGUI_API uint32_t egui_dnd_payload_id(const GuiCtx *ctx);
EGUI_API void *egui_dnd_payload_ptr(const GuiCtx *ctx);

EGUI_API void egui_toast_show(GuiCtx *ctx, const char *msg, GuiToastKind kind,
                              uint32_t duration_ms);
EGUI_API void egui_toast_hide(GuiCtx *ctx);
EGUI_API bool egui_toast_is_visible(const GuiCtx *ctx);
EGUI_API uint8_t egui_toast_count(const GuiCtx *ctx);
EGUI_API bool egui_toast_rect(const GuiCtx *ctx, GuiRect *out_rect);
EGUI_API bool egui_toast_rect_at(const GuiCtx *ctx, uint8_t index, GuiRect *out_rect);

EGUI_API bool egui_tick(GuiCtx *ctx, uint32_t dt_ms);

/* Pure-integer easing animations (driven by egui_tick). */
EGUI_API int32_t egui_ease_eval(GuiEase ease, int32_t start_val, int32_t end_val,
                                uint32_t elapsed_ms, uint32_t duration_ms);
EGUI_API bool egui_anim_start(GuiCtx *ctx, GuiIdx node, uint16_t tag, int32_t start_val,
                              int32_t end_val, uint32_t duration_ms, GuiEase ease,
                              GuiAnimStepFn on_step, GuiAnimDoneFn on_done);
EGUI_API void egui_anim_stop(GuiCtx *ctx, GuiIdx node, uint16_t tag);
EGUI_API void egui_anim_stop_node(GuiCtx *ctx, GuiIdx node);
EGUI_API bool egui_anim_is_running(const GuiCtx *ctx, GuiIdx node, uint16_t tag);
#if EGUI_USE_TRANSITIONS
EGUI_API void egui_transition_stop_node(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_transition_is_running(const GuiCtx *ctx, GuiIdx idx);
#endif

#if EGUI_USE_TABS
/* Tabs widget (TAG_TABS). */
EGUI_API bool egui_tabs_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *labels,
                                  uint16_t count, uint16_t active);
EGUI_API void egui_tabs_set_panels(GuiCtx *ctx, GuiIdx idx, const GuiIdx *panels, uint16_t count);
EGUI_API uint16_t egui_tabs_get_active(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tabs_set_active(GuiCtx *ctx, GuiIdx idx, uint16_t index);
EGUI_API void egui_tabs_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_change)(GuiIdx node, uint16_t index, void *user));
EGUI_API void egui_tabs_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_tabs_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tabs_set_on_close(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_close)(GuiIdx node, uint16_t index, void *user));
EGUI_API void egui_tabs_set_scroll(GuiCtx *ctx, GuiIdx idx, int16_t offset);
EGUI_API int16_t egui_tabs_get_scroll(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_tabs_scroll_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_vp,
                                    GuiRect *out_prev, GuiRect *out_next, int16_t *out_max_scroll);
EGUI_API bool egui_tabs_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t tab_index,
                                  GuiRect *out_tab, GuiRect *out_close);
#endif

/* Custom canvas widget (TAG_CANVAS) & 2D integer vector primitives. */
EGUI_API bool egui_canvas_set_draw(GuiCtx *ctx, GuiIdx idx, GuiCanvasDrawFn on_draw);
EGUI_API void egui_draw_rect(GuiColor *buf, int16_t stride, const GuiRect *tile,
                             const GuiRect *clip, GuiRect r, GuiColor color);
EGUI_API void egui_draw_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, GuiRect r, uint8_t radius, GuiColor color);
EGUI_API void egui_draw_rrect_border(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                     const GuiRect *clip, GuiRect r, uint8_t radius,
                                     uint8_t border_w, GuiColor color);
EGUI_API void egui_draw_shadow_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                     const GuiRect *clip, GuiRect r, uint8_t radius,
                                     uint8_t elevation);
EGUI_API void egui_paint_icon(GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, GuiRect box, GuiIconId icon, GuiColor color);
EGUI_API void egui_draw_line(GuiColor *buf, int16_t stride, const GuiRect *tile,
                             const GuiRect *clip, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                             uint8_t thickness, GuiColor color);
EGUI_API void egui_draw_circle(GuiColor *buf, int16_t stride, const GuiRect *tile,
                               const GuiRect *clip, int16_t cx, int16_t cy, int16_t radius,
                               GuiColor color, bool filled);
EGUI_API void egui_draw_arc(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            int16_t cx, int16_t cy, int16_t radius, uint8_t thickness,
                            int16_t start_deg, int16_t sweep_deg, GuiColor color);

#if EGUI_USE_LIST
/* Virtualized list / multi-column table widget (TAG_LIST). */
EGUI_API bool egui_list_configure(GuiCtx *ctx, GuiIdx idx, uint32_t row_count, int16_t row_height,
                                  GuiListCellFn get_cell);
EGUI_API bool egui_list_set_columns(GuiCtx *ctx, GuiIdx idx, uint8_t col_count,
                                    const char *const *headers, const uint16_t *col_widths,
                                    int16_t header_height);
EGUI_API void egui_list_set_row_count(GuiCtx *ctx, GuiIdx idx, uint32_t row_count);
EGUI_API void egui_list_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t row);
EGUI_API int32_t egui_list_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_list_scroll_to_row(GuiCtx *ctx, GuiIdx idx, uint32_t row);
EGUI_API void egui_list_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
EGUI_API int32_t egui_list_get_scroll(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_list_set_scroll_x(GuiCtx *ctx, GuiIdx idx, int32_t scroll_x);
EGUI_API int32_t egui_list_get_scroll_x(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_list_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_select)(GuiIdx node, uint32_t row, void *user),
                                      void (*on_activate)(GuiIdx node, uint32_t row, void *user));
EGUI_API void egui_list_set_sort(GuiCtx *ctx, GuiIdx idx, int8_t col, GuiSortDir dir);
EGUI_API int8_t egui_list_get_sort_col(const GuiCtx *ctx, GuiIdx idx);
EGUI_API GuiSortDir egui_list_get_sort_dir(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_list_set_on_header_click(GuiCtx *ctx, GuiIdx idx,
                                            void (*on_header_click)(GuiIdx node, uint8_t col,
                                                                    void *user));
EGUI_API void egui_list_set_resizable(GuiCtx *ctx, GuiIdx idx, bool resizable);
EGUI_API void egui_list_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiListDrawCellFn draw_cell);
EGUI_API void egui_list_set_multi_select(GuiCtx *ctx, GuiIdx idx, bool enabled);
EGUI_API bool egui_list_is_row_selected(const GuiCtx *ctx, GuiIdx idx, uint32_t row);
EGUI_API void egui_list_toggle_row_selected(GuiCtx *ctx, GuiIdx idx, uint32_t row);
EGUI_API void egui_list_clear_selection(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint16_t egui_list_get_selected_count(const GuiCtx *ctx, GuiIdx idx);
EGUI_API uint8_t egui_list_col_rects(const GuiCtx *ctx, GuiIdx idx,
                                     int16_t out_x[EGUI_LIST_MAX_COLS],
                                     int16_t out_w[EGUI_LIST_MAX_COLS]);
EGUI_API bool egui_list_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                 int32_t *out_max_scroll);
#endif
EGUI_API bool egui_scrollbar_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track,
                                   GuiRect *out_thumb, int32_t *out_max_scroll);
EGUI_API bool egui_scrollbar_h_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track,
                                     GuiRect *out_thumb, int32_t *out_max_scroll);

#if EGUI_USE_SPLITTER
/* Splitter container (TAG_SPLITTER). */
EGUI_API bool egui_splitter_configure(GuiCtx *ctx, GuiIdx idx, uint8_t orientation, int16_t ratio);
EGUI_API void egui_splitter_set_ratio(GuiCtx *ctx, GuiIdx idx, int16_t ratio);
EGUI_API int16_t egui_splitter_get_ratio(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_splitter_set_min_sizes(GuiCtx *ctx, GuiIdx idx, int16_t min_a, int16_t min_b);
EGUI_API void egui_splitter_set_sash_size(GuiCtx *ctx, GuiIdx idx, int16_t sash_size);
EGUI_API void egui_splitter_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                          void (*on_change)(GuiIdx node, int16_t ratio,
                                                            void *user));
EGUI_API void egui_splitter_reset(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_splitter_sash_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sash);
#endif

#if EGUI_USE_ACCORDION
/* Accordion container (TAG_ACCORDION). */
EGUI_API bool egui_accordion_set_sections(GuiCtx *ctx, GuiIdx idx, const char *const *titles,
                                          const GuiIdx *panels, uint16_t count);
EGUI_API void egui_accordion_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_accordion_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_accordion_set_expanded(GuiCtx *ctx, GuiIdx idx, uint16_t index, bool expanded);
EGUI_API bool egui_accordion_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t index);
EGUI_API void egui_accordion_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t index);
EGUI_API void egui_accordion_set_header_height(GuiCtx *ctx, GuiIdx idx, int16_t height);
EGUI_API void egui_accordion_set_on_toggle(GuiCtx *ctx, GuiIdx idx,
                                           void (*on_toggle)(GuiIdx node, uint16_t index,
                                                             bool expanded, void *user));
EGUI_API bool egui_accordion_header_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t index,
                                         GuiRect *out_rect);
#endif

#if EGUI_USE_TREE
/* Virtualized tree view widget (TAG_TREE). */
EGUI_API bool egui_tree_set_items(GuiCtx *ctx, GuiIdx idx, GuiTreeItem *items, uint16_t count);
EGUI_API void egui_tree_set_row_height(GuiCtx *ctx, GuiIdx idx, int16_t row_height);
EGUI_API void egui_tree_set_indent(GuiCtx *ctx, GuiIdx idx, int16_t indent_px);
EGUI_API void egui_tree_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_index);
EGUI_API int32_t egui_tree_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tree_set_expanded(GuiCtx *ctx, GuiIdx idx, uint16_t item_index, bool expanded);
EGUI_API bool egui_tree_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
EGUI_API void egui_tree_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
EGUI_API void egui_tree_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
EGUI_API int32_t egui_tree_get_scroll(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tree_set_scroll_x(GuiCtx *ctx, GuiIdx idx, int32_t scroll_x);
EGUI_API int32_t egui_tree_get_scroll_x(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tree_set_multi_select(GuiCtx *ctx, GuiIdx idx, bool enabled);
EGUI_API bool egui_tree_is_item_selected(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
EGUI_API void egui_tree_toggle_item_selected(GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
EGUI_API void egui_tree_clear_selection(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint16_t egui_tree_get_selected_count(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tree_scroll_to_item(GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
EGUI_API uint16_t egui_tree_visible_count(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_tree_set_callbacks(
    GuiCtx *ctx, GuiIdx idx, void (*on_select)(GuiIdx node, uint16_t item_index, void *user),
    void (*on_toggle)(GuiIdx node, uint16_t item_index, bool expanded, void *user),
    void (*on_activate)(GuiIdx node, uint16_t item_index, void *user));
EGUI_API bool egui_tree_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                 int32_t *out_max_scroll);
EGUI_API bool egui_tree_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index,
                                  GuiRect *out_row, GuiRect *out_chevron);
#endif

#if EGUI_USE_TEXTAREA
/* Multi-line scrollable textarea widget (TAG_TEXTAREA). */
EGUI_API bool egui_textarea_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap,
                                 const char *placeholder);
EGUI_API void egui_textarea_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
EGUI_API const char *egui_textarea_get_text(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_textarea_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_textarea_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_textarea_set_caret(GuiCtx *ctx, GuiIdx idx, uint16_t byte_pos);
EGUI_API uint16_t egui_textarea_get_caret(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_textarea_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start,
                                          uint16_t *end);
EGUI_API void egui_textarea_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
EGUI_API int32_t egui_textarea_get_scroll(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_textarea_set_scroll_x(GuiCtx *ctx, GuiIdx idx, int16_t scroll_x);
EGUI_API int16_t egui_textarea_get_scroll_x(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_textarea_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                          void (*on_change)(GuiIdx node, const char *text,
                                                            void *user));
EGUI_API void egui_textarea_set_on_submit(GuiCtx *ctx, GuiIdx idx,
                                          void (*on_submit)(GuiIdx node, const char *text,
                                                            void *user));
EGUI_API bool egui_textarea_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                     int32_t *out_max_scroll);
EGUI_API bool egui_textarea_is_at_bottom(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_textarea_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_textarea_append(GuiCtx *ctx, GuiIdx idx, const char *utf8, bool follow_bottom);
EGUI_API bool egui_textarea_undo(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_textarea_redo(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_textarea_can_undo(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_textarea_can_redo(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_textarea_clear_history(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_textarea_caret_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect);
EGUI_API bool egui_textarea_replace_range(GuiCtx *ctx, GuiIdx idx, uint16_t start, uint16_t end,
                                          const char *utf8);
EGUI_API void egui_textarea_set_auto_grow(GuiCtx *ctx, GuiIdx idx, bool enable, uint8_t min_rows,
                                          uint8_t max_rows);
#endif

#if EGUI_USE_KEYBOARD
/* On-screen virtual keyboard widget (TAG_KEYBOARD). */
EGUI_API bool egui_keyboard_configure(GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode, GuiIdx target);
EGUI_API void egui_keyboard_set_mode(GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode);
EGUI_API GuiKeyboardMode egui_keyboard_get_mode(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_keyboard_set_target(GuiCtx *ctx, GuiIdx idx, GuiIdx target);
EGUI_API GuiIdx egui_keyboard_get_target(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_keyboard_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_keyboard_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_keyboard_set_callbacks(
    GuiCtx *ctx, GuiIdx idx, void (*on_key)(GuiIdx node, const char *label, void *user),
    void (*on_submit)(GuiIdx node, GuiIdx target, void *user));
EGUI_API uint8_t egui_keyboard_row_count(GuiKeyboardMode mode);
EGUI_API uint8_t egui_keyboard_col_count(GuiKeyboardMode mode, uint8_t row);
EGUI_API const char *egui_keyboard_key_label(GuiKeyboardMode mode, uint8_t row, uint8_t col);
EGUI_API bool egui_keyboard_key_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t row, uint8_t col,
                                     GuiRect *out_rect);
#endif

#if EGUI_USE_ROLLER
/* Touch-friendly roller picker wheel widget (TAG_ROLLER). */
EGUI_API bool egui_roller_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                                      uint16_t count, uint16_t selected);
EGUI_API void egui_roller_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index);
EGUI_API uint16_t egui_roller_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_roller_set_visible_rows(GuiCtx *ctx, GuiIdx idx, uint8_t rows);
EGUI_API void egui_roller_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_roller_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_roller_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                        void (*on_change)(GuiIdx node, uint16_t index, void *user));
EGUI_API bool egui_roller_row_rect(const GuiCtx *ctx, GuiIdx idx, int8_t rel_row,
                                   GuiRect *out_rect);
#endif

#if EGUI_USE_PAGEVIEW
/* Swipeable multi-page carousel container (TAG_PAGEVIEW). */
EGUI_API bool egui_pageview_configure(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API void egui_pageview_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page);
EGUI_API void egui_pageview_scroll_to(GuiCtx *ctx, GuiIdx idx, uint16_t page, uint32_t duration_ms);
EGUI_API uint16_t egui_pageview_get_page(const GuiCtx *ctx, GuiIdx idx);
EGUI_API uint16_t egui_pageview_get_count(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_pageview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_pageview_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_pageview_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                          void (*on_change)(GuiIdx node, uint16_t page,
                                                            void *user));
EGUI_API bool egui_pageview_dot_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t page,
                                     GuiRect *out_rect);
#endif

#if EGUI_USE_ARC_LED
/* Circular arc dial/knob widget (TAG_ARC). */
EGUI_API bool egui_arc_configure(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                                 int16_t value, int16_t step);
EGUI_API void egui_arc_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
EGUI_API int16_t egui_arc_get_value(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_arc_set_angles(GuiCtx *ctx, GuiIdx idx, int16_t start_deg, int16_t sweep_deg);
EGUI_API void egui_arc_set_thickness(GuiCtx *ctx, GuiIdx idx, uint8_t thickness);
EGUI_API void egui_arc_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_arc_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_arc_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_change)(GuiIdx node, int16_t value, void *user));
EGUI_API bool egui_arc_geometry(const GuiCtx *ctx, GuiIdx idx, int16_t *out_cx, int16_t *out_cy,
                                int16_t *out_radius, int16_t *out_thumb_x, int16_t *out_thumb_y);

/* Status indicator LED widget (TAG_LED). */
EGUI_API bool egui_led_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, bool on,
                                 uint8_t brightness);
EGUI_API void egui_led_set_on(GuiCtx *ctx, GuiIdx idx, bool on);
EGUI_API bool egui_led_is_on(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_led_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
EGUI_API GuiColor egui_led_get_color(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_led_set_brightness(GuiCtx *ctx, GuiIdx idx, uint8_t brightness);
EGUI_API uint8_t egui_led_get_brightness(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_led_set_blink(GuiCtx *ctx, GuiIdx idx, uint16_t period_ms);
#endif

#if EGUI_USE_CHART
/* Multi-series integer chart widget (TAG_CHART). */
EGUI_API bool egui_chart_configure(GuiCtx *ctx, GuiIdx idx, GuiChartType type, int16_t min_y,
                                   int16_t max_y, uint8_t flags);
EGUI_API bool egui_chart_set_series(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                                    const int16_t *values, uint16_t count, GuiColor color);
EGUI_API void egui_chart_clear_series(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx);
EGUI_API void egui_chart_set_series_name(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                                         const char *name);
EGUI_API void egui_chart_set_x_labels(GuiCtx *ctx, GuiIdx idx, const char *const *labels,
                                      uint16_t count);
EGUI_API void egui_chart_set_type(GuiCtx *ctx, GuiIdx idx, GuiChartType type);
EGUI_API GuiChartType egui_chart_get_type(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_chart_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_y, int16_t max_y);
EGUI_API void egui_chart_set_grid(GuiCtx *ctx, GuiIdx idx, uint8_t grid_h, uint8_t grid_v);
EGUI_API void egui_chart_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_chart_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_chart_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t point_idx);
EGUI_API int32_t egui_chart_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_chart_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                       void (*on_select)(GuiIdx node, uint16_t point_idx,
                                                         void *user));
EGUI_API bool egui_chart_plot_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_plot,
                                   int16_t *out_eff_min, int16_t *out_eff_max);
EGUI_API bool egui_chart_point_pos(const GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                                   uint16_t point_idx, int16_t *out_x, int16_t *out_y);
#endif

#if EGUI_USE_GAUGE
/* Instrument dial / gauge widget (TAG_GAUGE). */
EGUI_API bool egui_gauge_configure(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                                   int16_t value);
EGUI_API void egui_gauge_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
EGUI_API int16_t egui_gauge_get_value(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_gauge_animate_to(GuiCtx *ctx, GuiIdx idx, int16_t target_value,
                                    uint32_t duration_ms, GuiEase ease);
EGUI_API void egui_gauge_set_angles(GuiCtx *ctx, GuiIdx idx, int16_t start_deg, int16_t sweep_deg);
EGUI_API void egui_gauge_set_ticks(GuiCtx *ctx, GuiIdx idx, uint8_t major_ticks,
                                   uint8_t minor_ticks);
EGUI_API bool egui_gauge_set_zone(GuiCtx *ctx, GuiIdx idx, uint8_t zone_idx, int16_t from_val,
                                  int16_t to_val, GuiColor color);
EGUI_API void egui_gauge_clear_zones(GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_gauge_set_unit(GuiCtx *ctx, GuiIdx idx, const char *unit);
EGUI_API void egui_gauge_set_needle_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
EGUI_API void egui_gauge_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_gauge_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_gauge_geometry(const GuiCtx *ctx, GuiIdx idx, int16_t *out_cx, int16_t *out_cy,
                                  int16_t *out_radius, int16_t *out_tip_x, int16_t *out_tip_y);
#endif

#if EGUI_USE_COMBOBOX
/* Editable filterable combobox dropdown widget (TAG_COMBOBOX). */
EGUI_API bool egui_combobox_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap,
                                 const char *placeholder);
EGUI_API bool egui_combobox_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *items,
                                      uint16_t count);
EGUI_API void egui_combobox_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
EGUI_API const char *egui_combobox_get_text(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_combobox_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start,
                                          uint16_t *end);
EGUI_API void egui_combobox_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx);
EGUI_API int32_t egui_combobox_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_combobox_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_combobox_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_combobox_open(GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_combobox_close(GuiCtx *ctx);
EGUI_API bool egui_combobox_is_open(const GuiCtx *ctx, GuiIdx idx);
EGUI_API uint16_t egui_combobox_filtered_count(const GuiCtx *ctx, GuiIdx idx);
EGUI_API int32_t egui_combobox_filtered_item(const GuiCtx *ctx, GuiIdx idx, uint16_t visible_idx);
EGUI_API bool egui_combobox_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect,
                                       int16_t *out_item_h, uint16_t *out_visible_count);
EGUI_API void egui_combobox_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                          void (*on_select)(GuiIdx node, uint16_t item_idx,
                                                            const char *text, void *user),
                                          void (*on_change)(GuiIdx node, const char *text,
                                                            void *user));
#endif

#if EGUI_USE_PICKERS
/* Calendar datepicker widget (TAG_DATEPICKER). */
EGUI_API bool egui_datepicker_configure(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month,
                                        uint8_t day);
EGUI_API void egui_datepicker_set_date(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month,
                                       uint8_t day);
EGUI_API bool egui_datepicker_get_date(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year,
                                       uint8_t *out_month, uint8_t *out_day);
EGUI_API void egui_datepicker_set_view(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month);
EGUI_API bool egui_datepicker_get_view(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year,
                                       uint8_t *out_month);
EGUI_API void egui_datepicker_set_bounds(GuiCtx *ctx, GuiIdx idx, int16_t min_year,
                                         uint8_t min_month, uint8_t min_day, int16_t max_year,
                                         uint8_t max_month, uint8_t max_day);
EGUI_API void egui_datepicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                            void (*on_change)(GuiIdx node, int16_t year,
                                                              uint8_t month, uint8_t day,
                                                              void *user));
EGUI_API bool egui_datepicker_nav_rect(const GuiCtx *ctx, GuiIdx idx, bool next, GuiRect *out_rect);
EGUI_API bool egui_datepicker_day_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t day,
                                       GuiRect *out_rect);

/* Integer HSV/RGB/swatch colorpicker widget (TAG_COLORPICKER). */
EGUI_API bool egui_colorpicker_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, uint8_t flags);
EGUI_API void egui_colorpicker_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
EGUI_API GuiColor egui_colorpicker_get_color(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_colorpicker_set_hsv(GuiCtx *ctx, GuiIdx idx, uint16_t hue, uint8_t sat,
                                       uint8_t val);
EGUI_API bool egui_colorpicker_get_hsv(const GuiCtx *ctx, GuiIdx idx, uint16_t *out_hue,
                                       uint8_t *out_sat, uint8_t *out_val);
EGUI_API void egui_colorpicker_set_swatches(GuiCtx *ctx, GuiIdx idx, const GuiColor *swatches,
                                            uint8_t count);
EGUI_API void egui_colorpicker_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_colorpicker_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_colorpicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                             void (*on_change)(GuiIdx node, GuiColor color,
                                                               void *user));
EGUI_API bool egui_colorpicker_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sv,
                                     GuiRect *out_hue, GuiRect *out_preview);
EGUI_API bool egui_colorpicker_swatch_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t swatch_idx,
                                           GuiRect *out_rect);
#endif

#if EGUI_USE_NAV
/* Segmented control, chip, breadcrumb and pagination widgets. */
EGUI_API bool egui_segmented_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                                         uint16_t count, uint16_t selected);
EGUI_API void egui_segmented_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index);
EGUI_API uint16_t egui_segmented_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_segmented_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                           void (*on_change)(GuiIdx node, uint16_t index,
                                                             void *user));
EGUI_API bool egui_segmented_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_idx,
                                       GuiRect *out_rect);

EGUI_API void egui_chip_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API void egui_chip_set_checked(GuiCtx *ctx, GuiIdx idx, bool checked);
EGUI_API bool egui_chip_is_checked(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_chip_set_on_close(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_close)(GuiIdx node, void *user));
EGUI_API bool egui_chip_close_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect);

EGUI_API bool egui_breadcrumb_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *items,
                                        uint16_t count);
EGUI_API void egui_breadcrumb_set_separator(GuiCtx *ctx, GuiIdx idx, const char *separator);
EGUI_API void egui_breadcrumb_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                            void (*on_select)(GuiIdx node, uint16_t index,
                                                              void *user));
EGUI_API bool egui_breadcrumb_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_idx,
                                        GuiRect *out_rect);

EGUI_API bool egui_pagination_set_total(GuiCtx *ctx, GuiIdx idx, uint16_t total_pages,
                                        uint16_t current_page);
EGUI_API void egui_pagination_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page);
EGUI_API uint16_t egui_pagination_get_page(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_pagination_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                            void (*on_change)(GuiIdx node, uint16_t page,
                                                              void *user));
EGUI_API bool egui_pagination_btn_rect(const GuiCtx *ctx, GuiIdx idx, int32_t btn_id,
                                       GuiRect *out_rect);
#endif

#if EGUI_USE_GRIDVIEW
/* Virtualized 2D tile gridview widget (TAG_GRIDVIEW). */
EGUI_API bool egui_gridview_set_model(GuiCtx *ctx, GuiIdx idx, uint32_t item_count,
                                      GuiGridLabelFn get_label);
EGUI_API void egui_gridview_set_cell_size(GuiCtx *ctx, GuiIdx idx, int16_t cell_w, int16_t cell_h,
                                          int16_t gap);
EGUI_API void egui_gridview_set_cols(GuiCtx *ctx, GuiIdx idx, uint16_t cols);
EGUI_API void egui_gridview_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiGridDrawCellFn draw_cell);
EGUI_API void egui_gridview_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                          void (*on_select)(GuiIdx node, uint32_t item_idx,
                                                            void *user));
EGUI_API void egui_gridview_set_on_activate(GuiCtx *ctx, GuiIdx idx,
                                            void (*on_activate)(GuiIdx node, uint32_t item_idx,
                                                                void *user));
EGUI_API void egui_gridview_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx);
EGUI_API int32_t egui_gridview_get_selected(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_gridview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
EGUI_API int32_t egui_gridview_get_scroll(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_gridview_scroll_to(GuiCtx *ctx, GuiIdx idx, uint32_t item_idx);
EGUI_API uint16_t egui_gridview_effective_cols(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_gridview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                     int32_t *out_max_scroll);
EGUI_API bool egui_gridview_item_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t item_idx,
                                      GuiRect *out_rect);
#endif

#if EGUI_USE_RICHTEXT
/* Inline rich text widget (TAG_RICHTEXT). */
EGUI_API bool egui_richtext_set_spans(GuiCtx *ctx, GuiIdx idx, const GuiRichSpan *spans,
                                      uint16_t count);
EGUI_API void egui_richtext_set_on_link(GuiCtx *ctx, GuiIdx idx,
                                        void (*on_link)(GuiIdx node, uint16_t link_id, void *user));
EGUI_API int32_t egui_richtext_hit_link(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
EGUI_API void egui_richtext_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_richtext_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_richtext_get_selection(const GuiCtx *ctx, GuiIdx idx, uint32_t *out_start,
                                          uint32_t *out_end);
EGUI_API void egui_richtext_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start, uint32_t end);
EGUI_API void egui_richtext_clear_selection(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint16_t egui_richtext_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out,
                                               uint16_t cap);
#endif

#if EGUI_USE_DOCVIEW
/* Virtualized variable-height streaming AI document widget (TAG_DOCVIEW) &
 * zero-malloc incremental Markdown parser. */
EGUI_API bool egui_docview_set_blocks(GuiCtx *ctx, GuiIdx idx, const GuiDocBlock *blocks,
                                      uint32_t count);
EGUI_API void egui_docview_notify_changed(GuiCtx *ctx, GuiIdx idx, bool follow_bottom);
EGUI_API void egui_docview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
EGUI_API uint8_t egui_docview_get_flags(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_docview_set_on_copy_code(GuiCtx *ctx, GuiIdx idx,
                                            void (*on_copy_code)(GuiIdx node, uint32_t block_idx,
                                                                 const char *code, uint32_t len,
                                                                 void *user));
EGUI_API void egui_docview_set_on_toggle_block(GuiCtx *ctx, GuiIdx idx,
                                               void (*on_toggle_block)(GuiIdx node,
                                                                       uint32_t block_idx,
                                                                       bool collapsed, void *user));
EGUI_API void egui_docview_set_on_link_click(
    GuiCtx *ctx, GuiIdx idx,
    void (*on_link_click)(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                          const char *label, uint32_t label_len, void *user));
EGUI_API void egui_docview_set_on_block_action(
    GuiCtx *ctx, GuiIdx idx,
    void (*on_block_action)(GuiIdx node, uint32_t block_idx, uint32_t block_id, uint32_t action_id,
                            void *user));
EGUI_API bool egui_docview_action_btn_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                           uint8_t action_idx, GuiRect *out_rect);
EGUI_API void egui_docview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
EGUI_API void egui_docview_scroll_to(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
EGUI_API void egui_docview_scroll_to_block(GuiCtx *ctx, GuiIdx idx, uint32_t block_idx);
EGUI_API int32_t egui_docview_get_scroll(const GuiCtx *ctx, GuiIdx idx);
EGUI_API void egui_docview_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_docview_is_at_bottom(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_docview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                    int32_t *out_max_scroll, int32_t *out_total_h);
EGUI_API bool egui_docview_block_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                      GuiRect *out_rect);
EGUI_API bool egui_docview_copy_btn_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                         GuiRect *out_rect);
EGUI_API bool egui_docview_is_block_collapsed(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx);
EGUI_API void egui_docview_set_block_collapsed(GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                               bool collapsed);
EGUI_API bool egui_docview_get_selection(const GuiCtx *ctx, GuiIdx idx, uint32_t *out_start_block,
                                         uint32_t *out_start_off, uint32_t *out_end_block,
                                         uint32_t *out_end_off);
EGUI_API void egui_docview_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start_block,
                                         uint32_t start_off, uint32_t end_block, uint32_t end_off);
EGUI_API void egui_docview_clear_selection(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint32_t egui_docview_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out,
                                              uint32_t cap);
EGUI_API uint32_t egui_docview_set_search(GuiCtx *ctx, GuiIdx idx, const char *query);
EGUI_API void egui_docview_clear_search(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint32_t egui_docview_search_count(const GuiCtx *ctx, GuiIdx idx);
EGUI_API int32_t egui_docview_search_current(const GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_docview_search_next(GuiCtx *ctx, GuiIdx idx);
EGUI_API bool egui_docview_search_prev(GuiCtx *ctx, GuiIdx idx);
EGUI_API uint32_t egui_md_parse_blocks(const char *src, uint32_t len, GuiDocBlock *out_blocks,
                                       uint32_t max_blocks);
#endif

EGUI_API void egui_msgbox_open(GuiCtx *ctx, const char *title, const char *message,
                               uint8_t buttons_mask, void (*on_result)(uint8_t button, void *user));
EGUI_API void egui_msgbox_close(GuiCtx *ctx);
EGUI_API bool egui_msgbox_is_open(const GuiCtx *ctx);
EGUI_API bool egui_msgbox_rect(const GuiCtx *ctx, GuiRect *out_rect);
EGUI_API bool egui_msgbox_button_rect(const GuiCtx *ctx, uint8_t button, GuiRect *out_rect);

#if EGUI_USE_OVERLAYS
/* Command Palette (Ctrl+K) & Prompt Autocomplete Popup overlays. */
EGUI_API void egui_cmdpalette_open(GuiCtx *ctx, const GuiCmdItem *items, uint16_t count,
                                   const char *placeholder, GuiCmdSelectFn on_select,
                                   void (*on_close)(void *user));
EGUI_API void egui_cmdpalette_close(GuiCtx *ctx);
EGUI_API bool egui_cmdpalette_is_open(const GuiCtx *ctx);
EGUI_API void egui_cmdpalette_set_query(GuiCtx *ctx, const char *query);
EGUI_API const char *egui_cmdpalette_get_query(const GuiCtx *ctx);
EGUI_API uint16_t egui_cmdpalette_match_count(const GuiCtx *ctx);
EGUI_API int16_t egui_cmdpalette_selected_item(const GuiCtx *ctx);
EGUI_API bool egui_cmdpalette_rect(const GuiCtx *ctx, GuiRect *out_rect);
EGUI_API bool egui_cmdpalette_item_rect(const GuiCtx *ctx, uint16_t visible_row, GuiRect *out_rect);

EGUI_API void egui_autocomplete_open(GuiCtx *ctx, GuiIdx owner_node, GuiRect anchor,
                                     const char *header, const GuiAutoItem *items, uint16_t count,
                                     const char *filter, GuiAutoSelectFn on_select,
                                     void (*on_close)(void *user));
EGUI_API void egui_autocomplete_update(GuiCtx *ctx, GuiRect anchor, const char *filter);
EGUI_API void egui_autocomplete_close(GuiCtx *ctx);
EGUI_API bool egui_autocomplete_is_open(const GuiCtx *ctx);
EGUI_API uint16_t egui_autocomplete_match_count(const GuiCtx *ctx);
EGUI_API int16_t egui_autocomplete_selected_item(const GuiCtx *ctx);
EGUI_API bool egui_autocomplete_rect(const GuiCtx *ctx, GuiRect *out_rect);
EGUI_API bool egui_autocomplete_item_rect(const GuiCtx *ctx, uint16_t visible_row,
                                          GuiRect *out_rect);
#endif

EGUI_API void egui_set_file_dialog_handler(GuiCtx *ctx, GuiFileDialogFn handler, void *user);
EGUI_API bool egui_open_file_dialog(GuiCtx *ctx, const GuiFileDialogOpts *opts, char *out_path,
                                    uint16_t out_cap);

/* Rendering and debug overlay flags. */
#define EGUI_DEBUG_NONE 0u
#define EGUI_DEBUG_BOUNDS (1u << 0)
#define EGUI_DEBUG_DIRTY (1u << 1)
#define EGUI_DEBUG_HUD (1u << 2)

EGUI_API void egui_set_debug_flags(GuiCtx *ctx, uint8_t flags);
EGUI_API uint8_t egui_get_debug_flags(const GuiCtx *ctx);

/* Rendering: paints the dirty region into tile buffers. */
EGUI_API void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2]);
EGUI_API void egui_render_rect(GuiCtx *ctx, GuiRect r, GuiColor *tile_bufs[2]);

/* Text measurement and paint. */
EGUI_API uint16_t egui_text_width(const GuiFont *f, const char *s);
EGUI_API void egui_measure_text(const GuiCtx *ctx, const char *s, uint8_t font_size, int16_t *w,
                                int16_t *h);
EGUI_API void egui_measure_text_wrapped(const GuiCtx *ctx, const char *s, uint8_t font_size,
                                        int16_t max_w, int16_t *w, int16_t *h);
EGUI_API int16_t egui_font_line_height(const GuiCtx *ctx, uint8_t font_size);
EGUI_API void egui_paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, const GuiNode *n, const CssComputed *st,
                              const GuiFont *f);
EGUI_API void egui_paint_text_ex(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                                 const CssComputed *st);
EGUI_API void egui_paint_str_in_rect(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                     const GuiRect *tile, const GuiRect *clip, GuiRect box,
                                     const char *text, uint8_t font_size, GuiColor color,
                                     uint8_t text_align);
EGUI_API void egui_paint_str_wrapped(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                     const GuiRect *tile, const GuiRect *clip, GuiRect box,
                                     const char *text, uint8_t font_size, GuiColor color,
                                     uint8_t text_align);
EGUI_API void egui_paint_input(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                               const CssComputed *st);
/* Intrinsic content size of a node: text box or sum of its children + padding. */
EGUI_API void egui_measure(const GuiCtx *ctx, GuiIdx idx, int16_t *w, int16_t *h);

/* HAL helpers shared by real ports and the PC simulator. */
EGUI_API void egui_hal_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c);
EGUI_API void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                                  GuiColor c);

#if EGUI_USE_CUSTOM_WIDGETS
/* Zero-malloc custom widget registry (TAG_CUSTOM).
 * `ops` passed to egui_custom_register must outlive `ctx` (typically static const). */
EGUI_API uint8_t egui_custom_register(GuiCtx *ctx, const GuiCustomWidgetOps *ops);
EGUI_API GuiIdx egui_add_custom_node(GuiCtx *ctx, GuiIdx parent, uint8_t type_id, GuiClassMask cls,
                                     const char *text, void *widget_user);
EGUI_API bool egui_custom_bind(GuiCtx *ctx, GuiIdx idx, uint8_t type_id, void *widget_user);
EGUI_API void *egui_custom_get_user(const GuiCtx *ctx, GuiIdx idx);
EGUI_API uint8_t egui_custom_get_type(const GuiCtx *ctx, GuiIdx idx);
#endif

#ifdef __cplusplus
}
#endif

#endif /* EGUI_H */
