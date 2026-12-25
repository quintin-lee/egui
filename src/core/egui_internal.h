/*
 * egui_internal.h - internal helpers shared across modular eGUI translation units.
 *
 * DO NOT INCLUDE from user code. This header is for eGUI's own .c files
 * only. All functions are prefixed with egui__ (double underscore) to
 * avoid collisions with the public API.
 *
 * Organisation:
 *   - Static inline geometry & UTF-8 helpers (top of file)
 *   - Per-widget internal hooks, grouped by milestone (T2.x–T5.x)
 *   - Each widget group follows the same pattern:
 *       _init   – register widget slots into the GuiCtx pools
 *       _free   – release a specific slot
 *       _measure– compute intrinsic size
 *       _layout – place child nodes
 *       _hover / _clear_hover / _click / _key – event dispatch
 *       _paint  – render into a tile buffer
 */
#ifndef EGUI_INTERNAL_H
#define EGUI_INTERNAL_H

#include "egui/egui.h"

/* True if `idx` refers to a live (non-free) node in the pool. */
static inline bool egui__node_alive(const GuiCtx *ctx, GuiIdx idx)
{
    return ctx && idx < ctx->node_count && idx < EGUI_MAX_NODES &&
           !(ctx->nodes[idx].reserved & EGUI_NODE_FREE);
}

/* True if point (x, y) is inside rect `r` (inclusive of both edges). */
static inline bool egui__pt_in_rect(GuiRect r, int16_t x, int16_t y)
{
    return x >= r.x1 && x <= r.x2 && y >= r.y1 && y <= r.y2;
}

static inline bool egui__rect_intersect(GuiRect a, GuiRect b, GuiRect *out)
{
    int16_t x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    int16_t y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    int16_t x2 = a.x2 < b.x2 ? a.x2 : b.x2;
    int16_t y2 = a.y2 < b.y2 ? a.y2 : b.y2;
    if (x1 > x2 || y1 > y2) return false;
    out->x1 = x1;
    out->y1 = y1;
    out->x2 = x2;
    out->y2 = y2;
    return true;
}

static inline int16_t egui__clamp_i16(int32_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

static inline GuiRect egui__to_local(GuiRect r, const GuiRect *tile)
{
    GuiRect o = {egui__clamp_i16((int32_t)r.x1 - (int32_t)tile->x1),
                 egui__clamp_i16((int32_t)r.y1 - (int32_t)tile->y1),
                 egui__clamp_i16((int32_t)r.x2 - (int32_t)tile->x1),
                 egui__clamp_i16((int32_t)r.y2 - (int32_t)tile->y1)};
    return o;
}

/* Generic node / tree helpers.
 *
 * egui__ancestor_hidden walks up from `idx` and returns true if any
 * ancestor is hidden.
 *
 * egui__set_focus sets keyboard focus to `idx`, updating ctx->focused_node.
 *
 * egui__measure_with_width computes intrinsic size given a known width
 * (used for text-wrapping widgets).
 *
 * egui__layout_node places a node at (x, y) with size (w, h).
 *
 * egui__hide_subtree marks `idx` and all descendants as hidden. */
bool egui__ancestor_hidden(const GuiCtx *ctx, GuiIdx idx);
bool egui__ancestor_hidden_in_overlay(const GuiCtx *ctx, GuiIdx idx);
void egui__cancel_active_drags(GuiCtx *ctx);
void egui__set_focus(GuiCtx *ctx, GuiIdx idx);
void egui__measure_with_width(const GuiCtx *ctx, GuiIdx idx, int16_t known_w, int16_t *w,
                              int16_t *h);
void egui__layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h);
void egui__hide_subtree(GuiCtx *ctx, GuiIdx idx);

/* UTF-8 string helpers (all byte-offset based, not codepoint-indexed).
 *
 * egui__utf8_prev returns the byte offset of the codepoint before `pos`.
 *
 * egui__utf8_next returns the byte offset of the codepoint after `pos`.
 *
 * egui__utf8_decode_cp decodes the codepoint at `pos` into `*out_cp`;
 * returns the byte length of that codepoint.
 *
 * egui__cp_width returns the pixel width of the codepoint at `p`;
 * sets `*byte_len` to its byte length.
 *
 * egui__caret_x returns the x pixel offset of the caret at byte `pos`.
 *
 * egui__hit_byte returns the byte offset of the character under
 * `rel_x` (relative to the text start).
 *
 * egui__paint_str_at renders `s` starting at (pen_x, pen_y) in a tile. */
uint16_t egui__utf8_prev(const char *s, uint16_t pos);
uint16_t egui__utf8_next(const char *s, uint16_t len, uint16_t pos);
uint16_t egui__utf8_decode_cp(const char *s, uint16_t len, uint16_t pos, uint32_t *out_cp);
bool egui__utf8_is_word_cp(uint32_t cp);
void egui__utf8_word_bounds(const char *s, uint16_t len, uint16_t pos, uint16_t *out_start,
                            uint16_t *out_end);
uint16_t egui__utf8_word_prev(const char *s, uint16_t len, uint16_t pos);
uint16_t egui__utf8_word_next(const char *s, uint16_t len, uint16_t pos);
int16_t egui__cp_width(const GuiCtx *ctx, const char *p, uint16_t *byte_len, uint8_t font_size);
int16_t egui__caret_x(const GuiCtx *ctx, const char *s, uint16_t pos, uint8_t font_size);
uint16_t egui__hit_byte(const GuiCtx *ctx, const char *s, uint16_t len, int16_t rel_x,
                        uint8_t font_size);
void egui__paint_str_at(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, int16_t pen_x, int16_t pen_y, const char *s,
                        uint8_t font_size, GuiColor color);

/* T2.1: Splitter (TAG_SPLITTER) internal hooks.
 *
 * _init / _free manage the splitter slot.
 * _defaults fills all configuration fields from defaults.
 * _compute_rects splits the available space into pane A, sash and pane B.
 * _hit_sash returns the splitter index if the point is on the sash.
 * _drag_start / _drag_move implement the sash-drag interaction.
 * _paint renders both panes and the sash. */
void egui__splitter_init(GuiCtx *ctx);
void egui__splitter_free(GuiCtx *ctx, GuiIdx idx);
void egui__splitter_defaults(const GuiCtx *ctx, GuiIdx idx, uint8_t *out_orient, int16_t *out_ratio,
                             int16_t *out_sash, int16_t *out_min_a, int16_t *out_min_b);
bool egui__splitter_compute_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_a, GuiRect *out_sash,
                                  GuiRect *out_b);
GuiIdx egui__splitter_hit_sash(const GuiCtx *ctx, GuiIdx hit_leaf, int16_t x, int16_t y);
void egui__splitter_drag_start(GuiCtx *ctx, GuiIdx sp, int16_t x, int16_t y);
void egui__splitter_drag_move(GuiCtx *ctx, int16_t x, int16_t y);
void egui__splitter_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);

/* T2.2: Accordion (TAG_ACCORDION) internal hooks.
 *
 * _measure computes the total intrinsic height.
 * _layout places each section header and panel.
 * _hit_header returns the section index under (x, y), or -1.
 * _click toggles the clicked section (respecting EGUI_ACC_MULTI).
 * _key navigates between sections with arrow keys.
 * _paint renders all visible sections. */
void egui__accordion_init(GuiCtx *ctx);
void egui__accordion_free(GuiCtx *ctx, GuiIdx idx);
void egui__accordion_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                             int32_t *out_w, int32_t *out_h);
void egui__accordion_layout(GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t inset_x,
                            int16_t inset_y, int16_t inner_w, int16_t inner_h);
int16_t egui__accordion_hit_header(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__accordion_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__accordion_clear_hover(GuiCtx *ctx, GuiIdx idx);
bool egui__accordion_is_header_hovered(const GuiCtx *ctx, GuiIdx idx);
void egui__accordion_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__accordion_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__accordion_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                           const CssComputed *st);

/* T2.3: Tree (TAG_TREE) internal hooks.
 *
 * _scrollbar_info returns the body rect, max scroll and total content height.
 * _click toggles expansion or selects depending on the hit target
 * (chevron vs. label).
 * _key navigates with arrow / home / end keys.
 * _paint renders the visible rows. */
void egui__tree_init(GuiCtx *ctx);
void egui__tree_free(GuiCtx *ctx, GuiIdx idx);
bool egui__tree_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                               int32_t *out_max_scroll, int64_t *out_total_h,
                               int32_t *out_scroll_y);
void egui__tree_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__tree_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__tree_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__tree_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__tree_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                      const CssComputed *st);

/* T2.4: Textarea (TAG_TEXTAREA) internal hooks.
 *
 * _touch_down / _touch_drag implement caret placement and text selection.
 * _text inserts UTF-8 text at the caret position.
 * _ime_rect (desktop) returns the IME composition window rect.
 * _paint renders the text, caret and selection highlight. */
void egui__textarea_init(GuiCtx *ctx);
void egui__textarea_free(GuiCtx *ctx, GuiIdx idx);
bool egui__textarea_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t avail_w,
                            int32_t *out_w, int32_t *out_h);
bool egui__textarea_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                   int32_t *out_max_scroll, int64_t *out_total_h,
                                   int32_t *out_scroll_y);
void egui__textarea_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__textarea_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__textarea_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__textarea_text(GuiCtx *ctx, GuiIdx idx, const char *utf8);
#if EGUI_DESKTOP
bool egui__textarea_ime_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out);
#endif
void egui__textarea_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);

/* T3.1: Virtual keyboard (TAG_KEYBOARD) internal hooks.
 *
 * _touch_down / _touch_drag / _touch_up implement key press and drag.
 * _paint renders the key rows for the active mode. */
void egui__keyboard_init(GuiCtx *ctx);
void egui__keyboard_free(GuiCtx *ctx, GuiIdx idx);
void egui__keyboard_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__keyboard_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__keyboard_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__keyboard_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__keyboard_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside);
void egui__keyboard_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);

/* T3.2: Roller picker (TAG_ROLLER) internal hooks.
 *
 * _touch_down / _drag / _up implement the spin-wheel interaction.
 * _wheel handles desktop scroll-wheel input; returns true if consumed.
 * _key navigates with up/down arrows.
 * _paint renders the visible rows with the center highlight. */
void egui__roller_init(GuiCtx *ctx);
void egui__roller_free(GuiCtx *ctx, GuiIdx idx);
void egui__roller_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t *out_w,
                          int32_t *out_h);
void egui__roller_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__roller_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__roller_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside);
bool egui__roller_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy);
void egui__roller_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__roller_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st);

/* T3.3: PageView (TAG_PAGEVIEW) internal hooks.
 *
 * _measure / _layout handle the carousel container geometry.
 * _drag_begin / _drag_move / _drag_end implement horizontal swipe.
 * _click / _key navigate pages (click on dots, arrow keys).
 * _paint renders the current page with the indicator dots. */
void egui__pageview_init(GuiCtx *ctx);
void egui__pageview_free(GuiCtx *ctx, GuiIdx idx);
void egui__pageview_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                            int32_t *out_w, int32_t *out_h);
void egui__pageview_layout(GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t inset_x,
                           int16_t inset_y, int16_t inner_w, int16_t inner_h);
bool egui__pageview_content_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out);
GuiIdx egui__pageview_find_ancestor(const GuiCtx *ctx, GuiIdx raw_hit);
void egui__pageview_drag_begin(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__pageview_drag_move(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__pageview_drag_end(GuiCtx *ctx, GuiIdx idx);
void egui__pageview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__pageview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__pageview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);

/* T3.4: Arc knob (TAG_ARC) & status LED (TAG_LED) internal hooks.
 *
 * _arc_pt is a pure geometry helper: given center, radius and angle
 * (degrees, 0 = up, clockwise), returns the point on the arc.
 * _arc_touch_at sets the value by dragging the thumb.
 * _arc_wheel / _arc_key adjust the value.
 * _led_is_blinking returns true if the blink period is active.
 * _arc_paint / _led_paint render the respective widget. */
void egui__arc_pt(int16_t cx, int16_t cy, int16_t r, int32_t deg, int16_t *ox, int16_t *oy);
void egui__arc_led_init(GuiCtx *ctx);
void egui__arc_led_free(GuiCtx *ctx, GuiIdx idx);
bool egui__arc_is_readonly(const GuiCtx *ctx, GuiIdx idx);
void egui__arc_touch_at(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__arc_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy);
void egui__arc_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__arc_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                     const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                     const CssComputed *st);
bool egui__led_is_blinking(const GuiCtx *ctx, GuiIdx idx);
void egui__led_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                     const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                     const CssComputed *st);

/* T4.1: Multi-series chart (TAG_CHART) internal hooks.
 *
 * _click selects the nearest data point.
 * _key navigates between points with left/right arrows.
 * _paint renders all visible series, axes and grid. */
void egui__chart_init(GuiCtx *ctx);
void egui__chart_free(GuiCtx *ctx, GuiIdx idx);
void egui__chart_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chart_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__chart_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chart_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__chart_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st);

/* T4.2: Instrument dial / gauge (TAG_GAUGE) internal hooks.
 *
 * _paint renders the dial, zones, ticks, value text and needle.
 * Needle animation is driven by egui_tick via the animation slot. */
void egui__gauge_init(GuiCtx *ctx);
void egui__gauge_free(GuiCtx *ctx, GuiIdx idx);
void egui__gauge_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st);

/* T4.3: Editable filterable combobox (TAG_COMBOBOX) internal hooks.
 *
 * _close_select_popup closes any open select or combobox popup.
 * _popup_touch / _popup_move / _popup_wheel handle interaction with
 * the open popup; they return true if the event was consumed.
 * _touch_down / _key / _text drive the text field portion.
 * _paint renders the text field and indicator.
 * _paint_popup renders the filterable item list. */
void egui__close_select_popup(GuiCtx *ctx);
void egui__combobox_init(GuiCtx *ctx);
void egui__combobox_free(GuiCtx *ctx, GuiIdx idx);
bool egui__combobox_has_popup(const GuiCtx *ctx);
bool egui__combobox_popup_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
bool egui__combobox_popup_move(GuiCtx *ctx, int16_t x, int16_t y);
bool egui__combobox_popup_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
void egui__combobox_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__combobox_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x);
void egui__combobox_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__combobox_text(GuiCtx *ctx, GuiIdx idx, const char *utf8);
GuiCursor egui__combobox_cursor(const GuiCtx *ctx, GuiIdx idx);
#if EGUI_DESKTOP
bool egui__combobox_ime_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out);
#endif
void egui__combobox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);
void egui__combobox_paint_popup(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

/* T4.4: Datepicker (TAG_DATEPICKER) & colorpicker (TAG_COLORPICKER) internal hooks.
 *
 * Datepicker: _click selects a day or navigates months; _key navigates
 * with arrow keys; _paint renders the calendar grid.
 * Colorpicker: _touch_down/_drag/_up drive the SV plane, hue bar and
 * swatch interactions; _paint renders all picker sub-widgets. */
void egui__datepicker_init(GuiCtx *ctx);
void egui__datepicker_free(GuiCtx *ctx, GuiIdx idx);
void egui__colorpicker_init(GuiCtx *ctx);
void egui__colorpicker_free(GuiCtx *ctx, GuiIdx idx);
void egui__datepicker_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__datepicker_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__datepicker_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__datepicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__datepicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                            const CssComputed *st);
void egui__colorpicker_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__colorpicker_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__colorpicker_touch_up(GuiCtx *ctx, GuiIdx idx);
void egui__colorpicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__colorpicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                             const CssComputed *st);

/* T5.1: Anchored popover & edge-sliding drawer internal hooks.
 *
 * _paint_node renders a node and its subtree into a tile.
 * _paint_backdrop renders the modal/popup scrim.
 * _close_all_popups dismisses all open overlays.
 * _clear_hover clears all hover state.
 * _is_focusable checks if a node can receive keyboard focus.
 * _popover_paint / _drawer_paint render the respective overlays. */
void egui__paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds, GuiColor *buf,
                      int16_t stride);
void egui__paint_backdrop(GuiRect tile, GuiColor *buf, int16_t stride);
void egui__close_all_popups(GuiCtx *ctx);
void egui__clear_hover(GuiCtx *ctx);
bool egui__is_focusable(const GuiCtx *ctx, GuiIdx idx);
void egui__overlays_init(GuiCtx *ctx);
void egui__overlays_free(GuiCtx *ctx, GuiIdx idx);
void egui__overlays_layout(GuiCtx *ctx);
void egui__popover_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);
void egui__drawer_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

/* T5.2: Segmented, chip, breadcrumb & pagination internal hooks.
 *
 * Each widget follows the same pattern: _measure, _hover / _clear_hover,
 * _click, _key, _paint. _nav_init / _nav_free register the slot pools.
 * _chip_click returns true if the chip was toggled. */
void egui__nav_init(GuiCtx *ctx);
void egui__nav_free(GuiCtx *ctx, GuiIdx idx);
void egui__segmented_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t *out_w,
                             int32_t *out_h);
void egui__segmented_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__segmented_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__segmented_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__segmented_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__segmented_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                           const CssComputed *st);
void egui__chip_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t *out_w,
                        int32_t *out_h);
void egui__chip_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chip_clear_hover(GuiCtx *ctx, GuiIdx idx);
bool egui__chip_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chip_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__chip_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                      const CssComputed *st);
void egui__breadcrumb_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t *out_w,
                              int32_t *out_h);
void egui__breadcrumb_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__breadcrumb_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__breadcrumb_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__breadcrumb_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__breadcrumb_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                            const CssComputed *st);
void egui__pagination_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t *out_w,
                              int32_t *out_h);
void egui__pagination_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__pagination_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__pagination_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__pagination_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__pagination_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                            const CssComputed *st);

/* T5.3: Virtualized 2D gridview (TAG_GRIDVIEW) internal hooks.
 *
 * _scrollbar_info returns the body rect, max scroll and total height.
 * _click selects a cell; _key navigates with arrow keys.
 * _paint renders the visible tile cells. */
void egui__gridview_init(GuiCtx *ctx);
void egui__gridview_free(GuiCtx *ctx, GuiIdx idx);
bool egui__gridview_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                   int32_t *out_max_scroll, int64_t *out_total_h,
                                   int32_t *out_scroll_y);
void egui__gridview_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__gridview_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__gridview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__gridview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__gridview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);

/* T5.4: Rich text, message box & file dialog internal hooks.
 *
 * Rich text: _measure computes the wrapped height; _click dispatches
 * link events; _paint renders the styled spans.
 * Message box: _touch / _move / _key handle button interaction;
 * _paint renders the dialog. */
void egui__richtext_init(GuiCtx *ctx);
void egui__richtext_free(GuiCtx *ctx, GuiIdx idx);
void egui__richtext_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                            int32_t *out_w, int32_t *out_h);
void egui__richtext_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__richtext_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__richtext_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__richtext_has_hover_link(const GuiCtx *ctx, GuiIdx idx);
bool egui__richtext_is_selectable(const GuiCtx *ctx, GuiIdx idx);
void egui__richtext_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__richtext_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__richtext_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__richtext_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);
bool egui__msgbox_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
bool egui__msgbox_move(GuiCtx *ctx, int16_t x, int16_t y);
bool egui__msgbox_key(GuiCtx *ctx, GuiKey key, bool pressed);
void egui__msgbox_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

/* Stage 4: Virtualized streaming document view (TAG_DOCVIEW) internal hooks. */
void egui__docview_init(GuiCtx *ctx);
void egui__docview_free(GuiCtx *ctx, GuiIdx idx);
void egui__docview_on_layout(GuiCtx *ctx, GuiIdx idx);
bool egui__docview_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                  int32_t *out_max_scroll, int64_t *out_total_h,
                                  int32_t *out_scroll_y);
void egui__docview_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__docview_clear_hover(GuiCtx *ctx, GuiIdx idx);
GuiCursor egui__docview_cursor(const GuiCtx *ctx, GuiIdx idx);
void egui__docview_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__docview_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__docview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__docview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__docview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st);

#if EGUI_USE_CUSTOM_WIDGETS
void egui__custom_init(GuiCtx *ctx);
void egui__custom_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                          int32_t *out_w, int32_t *out_h);
void egui__custom_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st);
bool egui__custom_touch(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, uint8_t phase);
void egui__custom_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__custom_clear_hover(GuiCtx *ctx, GuiIdx idx);
bool egui__custom_key(GuiCtx *ctx, GuiIdx idx, GuiKey key, bool pressed);
GuiCursor egui__custom_cursor(const GuiCtx *ctx, GuiIdx idx);
bool egui__custom_is_interactive(const GuiCtx *ctx, GuiIdx idx);
bool egui__custom_is_focusable(const GuiCtx *ctx, GuiIdx idx);

typedef struct {
    GuiIdx node;
    void *widget_user;
    void (*on_destroy)(GuiIdx node, void *widget_user, void *ctx_user);
} EguiCustomDeferred;
#endif

/* Deferred user callbacks collected while tearing down a subtree so
 * callbacks only run after every freed node is unlinked and returned to
 * ctx->free_head. */
typedef struct {
    bool has_dnd_cancel;
    GuiIdx dnd_src;
    GuiIdx dnd_tgt;
    int16_t dnd_x;
    int16_t dnd_y;
    uint32_t dnd_pid;
    void *dnd_pptr;
    GuiDndFn dnd_cb;
    void (*ac_on_close)(void *user);
#if EGUI_USE_CUSTOM_WIDGETS
    EguiCustomDeferred custom_destroy[EGUI_MAX_CUSTOM_NODES];
    uint16_t custom_destroy_count;
#endif
} EguiFreeDeferred;

#if EGUI_USE_CUSTOM_WIDGETS
void egui__custom_free(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def);
#endif

/* Stage 8: Command Palette (Ctrl+K) & Prompt Autocomplete internal hooks. */
void egui__palette_init(GuiCtx *ctx);
void egui__palette_free_node(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def);
bool egui__cmdpalette_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
bool egui__cmdpalette_move(GuiCtx *ctx, int16_t x, int16_t y);
bool egui__cmdpalette_key(GuiCtx *ctx, GuiKey key, bool pressed);
bool egui__cmdpalette_text(GuiCtx *ctx, const char *utf8);
bool egui__cmdpalette_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
GuiCursor egui__cmdpalette_cursor(const GuiCtx *ctx);
bool egui__cmdpalette_ime_rect(const GuiCtx *ctx, GuiRect *out);
void egui__cmdpalette_invalidate(GuiCtx *ctx);
void egui__cmdpalette_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

bool egui__autocomplete_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
bool egui__autocomplete_move(GuiCtx *ctx, int16_t x, int16_t y);
bool egui__autocomplete_key(GuiCtx *ctx, GuiKey key, bool pressed);
bool egui__autocomplete_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
GuiCursor egui__autocomplete_cursor(const GuiCtx *ctx);
void egui__autocomplete_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

void egui__resolve_style_raw(const GuiCtx *ctx, const GuiNode *n, CssComputed *out);
void egui__set_node_state_bit(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on);
#if EGUI_USE_TRANSITIONS
typedef struct {
    bool valid;
    CssComputed before;
} EguiTransSnap;

void egui__transition_init(GuiCtx *ctx);
void egui__transition_free(GuiCtx *ctx, GuiIdx idx);
void egui__transition_begin(const GuiCtx *ctx, GuiIdx idx, EguiTransSnap *snap);
void egui__transition_commit(GuiCtx *ctx, GuiIdx idx, const EguiTransSnap *snap);
void egui__transition_apply(const GuiCtx *ctx, const GuiNode *n, CssComputed *out);
bool egui__transition_tick(GuiCtx *ctx, uint32_t dt_ms);
#endif

/* Tree & tooltip helpers shared across core modules */
GuiIdx egui__node_overlay_ancestor(const GuiCtx *ctx, GuiIdx idx);
void egui__hide_active_tooltip(GuiCtx *ctx);

/* Tabs widget (TAG_TABS) internal hooks */
GuiTabsSlot *egui__tabs_find_slot(GuiCtx *ctx, GuiIdx idx);
const GuiTabsSlot *egui__tabs_find_slot_c(const GuiCtx *ctx, GuiIdx idx);
void egui__tabs_ensure_visible(const GuiCtx *ctx, GuiIdx idx, GuiTabsSlot *ts);
int16_t egui__tabs_hit_at(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool *out_close);
void egui__tabs_commit_active(GuiCtx *ctx, GuiIdx idx, uint16_t next);

/* List widget (TAG_LIST) internal hooks */
GuiListSlot *egui__list_find_slot(GuiCtx *ctx, GuiIdx idx);
const GuiListSlot *egui__list_find_slot_c(const GuiCtx *ctx, GuiIdx idx);
void egui__list_clamp_scroll(const GuiCtx *ctx, GuiIdx idx, GuiListSlot *ls);
int32_t egui__list_max_scroll_x(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls);
int32_t egui__list_row_at_y(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls, int16_t y);
void egui__list_commit_select(GuiCtx *ctx, GuiIdx idx, GuiListSlot *ls, int32_t row);
int8_t egui__list_hit_header_div(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
int8_t egui__list_hit_header_col(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__list_apply_resize(GuiCtx *ctx, int16_t x);
void egui__list_toggle_multi(GuiListSlot *ls, uint32_t row);

/* Menu & Menubar internal hooks */
GuiMenubarSlot *egui__menubar_find_slot(GuiCtx *ctx, GuiIdx idx);
const GuiMenubarSlot *egui__menubar_find_slot_c(const GuiCtx *ctx, GuiIdx idx);
bool egui__menu_item_interactive(const GuiMenuItem *it);
const GuiMenuItem *egui__menu_level_items(const GuiCtx *ctx, uint8_t lv);
uint16_t egui__menu_level_count(const GuiCtx *ctx, uint8_t lv);
int16_t *egui__menu_level_hover_ptr(GuiCtx *ctx, uint8_t lv);
uint16_t *egui__menu_level_scroll_ptr(GuiCtx *ctx, uint8_t lv);
int16_t egui__menu_item_at_level(const GuiCtx *ctx, uint8_t lv, GuiRect mr, int16_t y);
void egui__menu_step_hover_level(GuiCtx *ctx, uint8_t lv, int32_t dir);
void egui__menu_ensure_visible(GuiCtx *ctx, uint8_t lv, uint16_t item_idx);
bool egui__menu_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
void egui__menu_close_from(GuiCtx *ctx, uint8_t from_lv);
void egui__menu_open_sub(GuiCtx *ctx, uint8_t parent_lv, uint16_t item_idx);
void egui__menu_dispatch_pick(GuiCtx *ctx, uint8_t lv, uint16_t item_idx);
int16_t egui__menubar_hit_item(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__menu_open_bar_item(GuiCtx *ctx, GuiIdx bar_idx, uint16_t item_idx);

/* 2D drawing primitives shared with widget/overlay painters */
GuiColor egui__color_blend(GuiColor dst, GuiColor src, uint8_t cov);
GuiColor egui__color_lerp(GuiColor a, GuiColor b, uint8_t t);
#if EGUI_COLOR_DEPTH == 32
void egui__blend_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c);
#endif
void egui__fill_rounded_rect(GuiColor *buf, int16_t stride, GuiRect clip, GuiRect box,
                             int16_t radius, GuiColor c);
void egui__paint_background(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *clip,
                            const GuiRect *box, const CssComputed *st, const GuiRect *tile);
void egui__paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip, const GuiRect *box,
                        const CssComputed *st, const GuiRect *tile);
void egui__draw_box_with_border(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                const GuiRect *clip, GuiRect box, int16_t radius, GuiColor fill_c,
                                bool draw_fill, int16_t bw, GuiColor border_c);
void egui__put_px_raw(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t x, int16_t y, GuiColor c);
#if EGUI_COLOR_DEPTH == 32
void egui__put_px_cov(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t x, int16_t y, GuiColor c, uint8_t cov);
#endif
void egui__put_px_clipped(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                          int16_t x, int16_t y, GuiColor c);
void egui__draw_seg_2px(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                        int16_t x0, int16_t y0, int16_t x1, int16_t y1, GuiColor c);

#if EGUI_DESKTOP
void egui__dpi_begin_tile(uint16_t scale_q8, const GuiRect *phys_tile, int16_t phys_stride);
void egui__dpi_end_tile(void);
uint16_t egui__dpi_scale_q8(void);
GuiRect egui__dpi_phys_tile(void);
int16_t egui__dpi_phys_stride(void);
void egui__gpu_begin_frame(const GuiRenderBackend *backend, uint16_t scale_q8);
void egui__gpu_end_frame(void);
const GuiRenderBackend *egui__gpu_backend(void);
uint16_t egui__gpu_scale_q8(void);
void egui__scrollbar_poke(GuiCtx *ctx, GuiIdx idx);

static inline bool egui__dpi_active(void)
{
    return egui__dpi_scale_q8() > 256u;
}

static inline GuiRect egui__scale_rect_q8(GuiRect r, uint16_t scale_q8)
{
    int32_t s = (scale_q8 > 256u) ? (int32_t)scale_q8 : 256;
    return (GuiRect){egui__clamp_i16((int32_t)(((int64_t)r.x1 * s + 128) >> 8)),
                     egui__clamp_i16((int32_t)(((int64_t)r.y1 * s + 128) >> 8)),
                     egui__clamp_i16((int32_t)((((int64_t)r.x2 + 1) * s + 128) >> 8) - 1),
                     egui__clamp_i16((int32_t)((((int64_t)r.y2 + 1) * s + 128) >> 8) - 1)};
}

static inline int16_t egui__scale_pt_q8(int16_t v, uint16_t scale_q8)
{
    int32_t s = (scale_q8 > 256u) ? (int32_t)scale_q8 : 256;
    return egui__clamp_i16((int32_t)(((int64_t)v * s + 128) >> 8));
}

static inline GuiRect egui__dpi_rect(GuiRect r)
{
    return egui__scale_rect_q8(r, egui__dpi_scale_q8());
}

static inline int16_t egui__dpi_pt(int16_t v)
{
    return egui__scale_pt_q8(v, egui__dpi_scale_q8());
}

static inline int16_t egui__dpi_dim(int16_t v)
{
    if (v <= 0) return 0;
    int64_t d = ((int64_t)v * (int32_t)egui__dpi_scale_q8() + 128) >> 8;
    if (d < 1) return 1;
    if (d > 32767) return 32767;
    return (int16_t)d;
}
#endif
void egui__paint_scrollbar_box(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip, GuiRect track,
                               GuiRect thumb, uint8_t axis);

/* Cross-module input, range, UTF-8, edit, and scroll helpers */
void egui__bytes_copy(char *dst, const char *src, uint16_t n);
void egui__bytes_move(char *dst, const char *src, uint16_t n);
uint16_t egui__cstr_len_cap(const char *s, uint16_t max_len);

bool egui__is_interactive_tag(uint8_t tag);
GuiIdx egui__pressable_from(const GuiCtx *ctx, GuiIdx idx);
void egui__set_hover(GuiCtx *ctx, GuiIdx idx);
void egui__open_select_popup(GuiCtx *ctx, GuiIdx idx);
void egui__commit_select_index(GuiCtx *ctx, GuiIdx idx, uint16_t new_idx);
int16_t egui__popup_item_at(const GuiCtx *ctx, GuiIdx sel_idx, GuiRect pr, int16_t ih, int16_t y);
uint16_t egui__select_popup_vis_count(const GuiCtx *ctx, GuiIdx idx, GuiRect pr, int16_t ih);
void egui__select_ensure_visible(GuiCtx *ctx, GuiIdx idx, uint16_t item);
bool egui__select_popup_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
void egui__activate_toggle_or_radio(GuiCtx *ctx, GuiIdx idx);

int8_t egui__spinbox_hit_part(const GuiCtx *ctx, GuiIdx idx, int16_t x);
GuiRangeSlot *egui__find_range_slot(GuiCtx *ctx, GuiIdx idx);
GuiRangeSlot *egui__ensure_range_slot(GuiCtx *ctx, GuiIdx idx);
void egui__slider_apply_value(GuiCtx *ctx, GuiIdx idx, GuiRangeSlot *s, int32_t v);
void egui__slider_update_from_x(GuiCtx *ctx, GuiIdx idx, int16_t x, bool pick_thumb);
GuiSelectSlot *egui__find_select_slot(GuiCtx *ctx, GuiIdx idx);
const GuiSelectSlot *egui__find_select_slot_c(const GuiCtx *ctx, GuiIdx idx);

GuiInputSlot *egui__get_input_slot(GuiCtx *ctx, GuiIdx idx);
uint16_t egui__input_hit_byte_slot(const GuiCtx *ctx, const GuiInputSlot *slot, int16_t target_x,
                                   uint8_t font_size);
void egui__input_sync_scroll(const GuiCtx *ctx, const GuiNode *n, GuiInputSlot *slot);
void egui__slot_delete_range(GuiInputSlot *slot, uint16_t a, uint16_t b);
void egui__input_undo_clear(GuiCtx *ctx, GuiIdx idx);
GuiTextAreaUndoOp *egui__input_history_begin(GuiCtx *ctx, GuiIdx idx, GuiInputSlot *slot,
                                             uint16_t pos, uint16_t old_len, uint16_t new_len,
                                             uint16_t caret_before, uint16_t anchor_before,
                                             uint16_t caret_after);
void egui__input_history_store_new(GuiCtx *ctx, const GuiInputSlot *slot,
                                   const GuiTextAreaUndoOp *op);

GuiIdx egui__hit_scrollbar(GuiCtx *ctx, int16_t x, int16_t y, GuiRect *out_track,
                           GuiRect *out_thumb, int32_t *out_max_s, uint8_t *out_axis);
void egui__scrollbar_apply_pos(GuiCtx *ctx, GuiIdx idx, uint8_t axis, int16_t pos,
                               int16_t drag_offset);
void egui__set_sb_hover(GuiCtx *ctx, GuiIdx idx, uint8_t axis);
void egui__set_split_hover(GuiCtx *ctx, GuiIdx idx);
bool egui__scroll_node_by(GuiCtx *ctx, GuiIdx idx, int16_t dx, int16_t dy);
GuiIdx egui__find_first_scrollable(const GuiCtx *ctx, GuiIdx idx);

#if EGUI_COLOR_DEPTH == 32 && EGUI_DESKTOP
extern const uint16_t egui__srgb_to_lin[256];
extern const uint8_t egui__lin_to_srgb[4096];
#endif

/*
 * Generate static find_<name>, find_<name>_c, and (with EGUI_DECLARE_SLOT)
 * ensure_<name> helpers for per-widget slot pools inside GuiCtx.
 * Passing TAG_ANY skips the node tag check in find_<name>.
 * EGUI_DECLARE_SLOT calls `reset_fn(s)` on a free slot and binds `s->node = idx`.
 */
#define EGUI_DECLARE_SLOT_FIND(name, SlotType, field, TAG, MAX_CNT)                              \
    static SlotType *find_##name(GuiCtx *ctx, GuiIdx idx)                                        \
    {                                                                                            \
        if (!egui__node_alive(ctx, idx) || ((TAG) != TAG_ANY && ctx->nodes[idx].tag != (TAG))) { \
            return (SlotType *)0;                                                                \
        }                                                                                        \
        for (uint16_t i = 0u; i < (MAX_CNT); i++) {                                              \
            if (ctx->field[i].node == idx) return &ctx->field[i];                                \
        }                                                                                        \
        return (SlotType *)0;                                                                    \
    }                                                                                            \
    static const SlotType *find_##name##_c(const GuiCtx *ctx, GuiIdx idx)                        \
    {                                                                                            \
        if (!egui__node_alive(ctx, idx) || ((TAG) != TAG_ANY && ctx->nodes[idx].tag != (TAG))) { \
            return (const SlotType *)0;                                                          \
        }                                                                                        \
        for (uint16_t i = 0u; i < (MAX_CNT); i++) {                                              \
            if (ctx->field[i].node == idx) return &ctx->field[i];                                \
        }                                                                                        \
        return (const SlotType *)0;                                                              \
    }

#define EGUI_DECLARE_SLOT(name, SlotType, field, TAG, MAX_CNT, reset_fn)                         \
    EGUI_DECLARE_SLOT_FIND(name, SlotType, field, TAG, MAX_CNT)                                  \
    static SlotType *ensure_##name(GuiCtx *ctx, GuiIdx idx)                                      \
    {                                                                                            \
        SlotType *s = find_##name(ctx, idx);                                                     \
        if (s) return s;                                                                         \
        if (!egui__node_alive(ctx, idx) || ((TAG) != TAG_ANY && ctx->nodes[idx].tag != (TAG))) { \
            return (SlotType *)0;                                                                \
        }                                                                                        \
        for (uint16_t i = 0u; i < (MAX_CNT); i++) {                                              \
            if (ctx->field[i].node == EGUI_NULL_IDX) {                                           \
                s = &ctx->field[i];                                                              \
                reset_fn(s);                                                                     \
                s->node = idx;                                                                   \
                return s;                                                                        \
            }                                                                                    \
        }                                                                                        \
        return (SlotType *)0;                                                                    \
    }

/* Uniform widget vtable function signatures and split painter prototypes. */
typedef void (*EguiWidgetPaintFn)(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                                  const CssComputed *st);
typedef void (*EguiWidgetMeasureFn)(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                                    int32_t *out_w, int32_t *out_h);

typedef struct {
    bool interactive;
    void (*on_hover)(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
    void (*on_clear_hover)(GuiCtx *ctx, GuiIdx idx);
    bool (*on_click)(GuiCtx *ctx, GuiIdx idx, int16_t x,
                     int16_t y);                            /* true -> fire node->on_click */
    GuiCursor (*get_cursor)(const GuiCtx *ctx, GuiIdx idx); /* NULL -> default/pointer */
} EguiWidgetOps;

const EguiWidgetOps *egui__widget_ops(uint8_t tag);

void egui__divider_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st);
void egui__image_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st);
void egui__checkbox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);
void egui__radio_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st);
void egui__switch_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st);
void egui__progress_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st);
void egui__slider_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st);
void egui__canvas_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st);
void egui__spinner_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st);
void egui__scrollbar_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip_bounds);
void egui__select_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st);
void egui__select_popup_paint(const GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiColor *buf,
                              int16_t stride);
void egui__tabs_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                      const CssComputed *st);
void egui__spinbox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st);
void egui__list_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                      const CssComputed *st);
void egui__menubar_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st);
void egui__menu_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);
bool egui__modal_contains(const GuiCtx *ctx, GuiIdx idx);
void egui__modal_overlay_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);
void egui__tooltip_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);
void egui__dnd_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);
void egui__dnd_on_node_free(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def);
void egui__toast_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

#if EGUI_DESKTOP
static inline void egui__ime_clear(GuiCtx *ctx)
{
    ctx->ime_comp[0] = '\0';
    ctx->ime_cursor = 0u;
    ctx->ime_sel_len = 0u;
}

void egui__paint_ime_comp(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                          const GuiRect *clip, int16_t x, int16_t y, int16_t lh, uint8_t font_size,
                          GuiColor fg, GuiColor accent, int16_t *out_w, int16_t *out_caret_x);
#endif

#endif /* EGUI_INTERNAL_H */
