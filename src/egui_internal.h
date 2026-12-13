/*
 * egui_internal.h - internal helpers shared across modular eGUI translation units.
 */
#ifndef EGUI_INTERNAL_H
#define EGUI_INTERNAL_H

#include "egui.h"

static inline bool egui__node_alive(const GuiCtx *ctx, GuiIdx idx)
{
    return ctx && idx < ctx->node_count && !(ctx->nodes[idx].reserved & EGUI_NODE_FREE);
}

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

bool egui__ancestor_hidden(const GuiCtx *ctx, GuiIdx idx);
void egui__set_focus(GuiCtx *ctx, GuiIdx idx);
void egui__measure_with_width(const GuiCtx *ctx, GuiIdx idx, int16_t known_w,
                              int16_t *w, int16_t *h);
void egui__layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h);
void egui__hide_subtree(GuiCtx *ctx, GuiIdx idx);
uint16_t egui__utf8_prev(const char *s, uint16_t pos);
uint16_t egui__utf8_next(const char *s, uint16_t len, uint16_t pos);
uint16_t egui__utf8_decode_cp(const char *s, uint16_t len, uint16_t pos, uint32_t *out_cp);
int16_t egui__cp_width(const GuiCtx *ctx, const char *p, uint16_t *byte_len, uint8_t font_size);
int16_t egui__caret_x(const GuiCtx *ctx, const char *s, uint16_t pos, uint8_t font_size);
uint16_t egui__hit_byte(const GuiCtx *ctx, const char *s, uint16_t len,
                        int16_t rel_x, uint8_t font_size);
void egui__paint_str_at(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                        const char *s, uint8_t font_size, GuiColor color);

/* T2.1: splitter internal hooks */
void egui__splitter_init(GuiCtx *ctx);
void egui__splitter_free(GuiCtx *ctx, GuiIdx idx);
void egui__splitter_defaults(const GuiCtx *ctx, GuiIdx idx, uint8_t *out_orient,
                             int16_t *out_ratio, int16_t *out_sash,
                             int16_t *out_min_a, int16_t *out_min_b);
bool egui__splitter_compute_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_a,
                                  GuiRect *out_sash, GuiRect *out_b);
GuiIdx egui__splitter_hit_sash(const GuiCtx *ctx, GuiIdx hit_leaf, int16_t x, int16_t y);
void egui__splitter_drag_start(GuiCtx *ctx, GuiIdx sp, int16_t x, int16_t y);
void egui__splitter_drag_move(GuiCtx *ctx, int16_t x, int16_t y);
void egui__splitter_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);

/* T2.2: accordion internal hooks */
void egui__accordion_init(GuiCtx *ctx);
void egui__accordion_free(GuiCtx *ctx, GuiIdx idx);
void egui__accordion_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                             int16_t avail_w, int32_t *out_w, int32_t *out_h);
void egui__accordion_layout(GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                            int16_t inset, int16_t inner_w, int16_t inner_h);
int16_t egui__accordion_hit_header(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__accordion_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__accordion_clear_hover(GuiCtx *ctx, GuiIdx idx);
bool egui__accordion_is_header_hovered(const GuiCtx *ctx, GuiIdx idx);
void egui__accordion_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__accordion_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__accordion_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip,
                           const GuiNode *n, const CssComputed *st);

/* T2.3: tree internal hooks */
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
                      const GuiRect *tile, const GuiRect *clip,
                      const GuiNode *n, const CssComputed *st);

/* T2.4: textarea internal hooks */
void egui__textarea_init(GuiCtx *ctx);
void egui__textarea_free(GuiCtx *ctx, GuiIdx idx);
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
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);

/* T3.1: keyboard internal hooks */
void egui__keyboard_init(GuiCtx *ctx);
void egui__keyboard_free(GuiCtx *ctx, GuiIdx idx);
void egui__keyboard_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__keyboard_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__keyboard_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__keyboard_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__keyboard_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside);
void egui__keyboard_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);

/* T3.2: roller internal hooks */
void egui__roller_init(GuiCtx *ctx);
void egui__roller_free(GuiCtx *ctx, GuiIdx idx);
void egui__roller_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                         int32_t *out_w, int32_t *out_h);
void egui__roller_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__roller_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__roller_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside);
bool egui__roller_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy);
void egui__roller_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__roller_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip,
                        const GuiNode *n, const CssComputed *st);

/* T3.3: pageview internal hooks */
void egui__pageview_init(GuiCtx *ctx);
void egui__pageview_free(GuiCtx *ctx, GuiIdx idx);
void egui__pageview_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                           int16_t avail_w, int32_t *out_w, int32_t *out_h);
void egui__pageview_layout(GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                          int16_t inset, int16_t inner_w, int16_t inner_h);
bool egui__pageview_content_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out);
GuiIdx egui__pageview_find_ancestor(const GuiCtx *ctx, GuiIdx raw_hit);
void egui__pageview_drag_begin(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__pageview_drag_move(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__pageview_drag_end(GuiCtx *ctx, GuiIdx idx);
void egui__pageview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__pageview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__pageview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);

/* T3.4: arc knob & status LED internal hooks */
void egui__arc_pt(int16_t cx, int16_t cy, int16_t r, int32_t deg, int16_t *ox, int16_t *oy);
void egui__arc_led_init(GuiCtx *ctx);
void egui__arc_led_free(GuiCtx *ctx, GuiIdx idx);
bool egui__arc_is_readonly(const GuiCtx *ctx, GuiIdx idx);
void egui__arc_touch_at(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__arc_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy);
void egui__arc_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__arc_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                     const GuiRect *tile, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st);
bool egui__led_is_blinking(const GuiCtx *ctx, GuiIdx idx);
void egui__led_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                     const GuiRect *tile, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st);

/* T4.1: multi-series chart internal hooks */
void egui__chart_init(GuiCtx *ctx);
void egui__chart_free(GuiCtx *ctx, GuiIdx idx);
void egui__chart_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chart_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__chart_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chart_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__chart_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st);

/* T4.2: instrument dial / gauge internal hooks */
void egui__gauge_init(GuiCtx *ctx);
void egui__gauge_free(GuiCtx *ctx, GuiIdx idx);
void egui__gauge_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st);

/* T4.3: editable filterable combobox internal hooks */
void egui__close_select_popup(GuiCtx *ctx);
void egui__combobox_init(GuiCtx *ctx);
void egui__combobox_free(GuiCtx *ctx, GuiIdx idx);
bool egui__combobox_has_popup(const GuiCtx *ctx);
bool egui__combobox_popup_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
bool egui__combobox_popup_move(GuiCtx *ctx, int16_t x, int16_t y);
bool egui__combobox_popup_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
void egui__combobox_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__combobox_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__combobox_text(GuiCtx *ctx, GuiIdx idx, const char *utf8);
GuiCursor egui__combobox_cursor(const GuiCtx *ctx, GuiIdx idx);
#if EGUI_DESKTOP
bool egui__combobox_ime_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out);
#endif
void egui__combobox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);
void egui__combobox_paint_popup(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

/* T4.4: datepicker & colorpicker internal hooks */
void egui__pickers_init(GuiCtx *ctx);
void egui__pickers_free(GuiCtx *ctx, GuiIdx idx);
void egui__datepicker_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__datepicker_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__datepicker_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__datepicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__datepicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            const GuiNode *n, const CssComputed *st);
void egui__colorpicker_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__colorpicker_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__colorpicker_touch_up(GuiCtx *ctx, GuiIdx idx);
void egui__colorpicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__colorpicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             const GuiNode *n, const CssComputed *st);

/* T5.1: anchored popover & edge-sliding drawer internal hooks */
void egui__paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds,
                      GuiColor *buf, int16_t stride);
void egui__paint_backdrop(GuiRect tile, GuiColor *buf, int16_t stride);
void egui__close_all_popups(GuiCtx *ctx);
void egui__clear_hover(GuiCtx *ctx);
bool egui__is_focusable(const GuiCtx *ctx, GuiIdx idx);
void egui__overlays_init(GuiCtx *ctx);
void egui__overlays_free(GuiCtx *ctx, GuiIdx idx);
void egui__overlays_layout(GuiCtx *ctx);
void egui__popover_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);
void egui__drawer_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

/* T5.2: segmented, chip, breadcrumb & pagination internal hooks */
void egui__nav_init(GuiCtx *ctx);
void egui__nav_free(GuiCtx *ctx, GuiIdx idx);
void egui__segmented_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                             int32_t *out_w, int32_t *out_h);
void egui__segmented_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__segmented_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__segmented_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__segmented_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__segmented_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip,
                           const GuiNode *n, const CssComputed *st);
void egui__chip_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                        int32_t *out_w, int32_t *out_h);
void egui__chip_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chip_clear_hover(GuiCtx *ctx, GuiIdx idx);
bool egui__chip_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__chip_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__chip_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip,
                      const GuiNode *n, const CssComputed *st);
void egui__breadcrumb_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                              int32_t *out_w, int32_t *out_h);
void egui__breadcrumb_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__breadcrumb_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__breadcrumb_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__breadcrumb_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__breadcrumb_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            const GuiNode *n, const CssComputed *st);
void egui__pagination_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                              int32_t *out_w, int32_t *out_h);
void egui__pagination_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__pagination_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__pagination_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__pagination_key(GuiCtx *ctx, GuiIdx idx, GuiKey key);
void egui__pagination_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            const GuiNode *n, const CssComputed *st);

/* T5.3: virtualized 2D gridview internal hooks */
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
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);

/* T5.4: richtext, messagebox & file dialog internal hooks */
void egui__richtext_init(GuiCtx *ctx);
void egui__richtext_free(GuiCtx *ctx, GuiIdx idx);
void egui__richtext_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                            int16_t avail_w, int32_t *out_w, int32_t *out_h);
void egui__richtext_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui__richtext_clear_hover(GuiCtx *ctx, GuiIdx idx);
void egui__richtext_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
bool egui__richtext_has_hover_link(const GuiCtx *ctx, GuiIdx idx);
void egui__richtext_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st);
bool egui__msgbox_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
bool egui__msgbox_move(GuiCtx *ctx, int16_t x, int16_t y);
bool egui__msgbox_key(GuiCtx *ctx, GuiKey key, bool pressed);
void egui__msgbox_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride);

#endif /* EGUI_INTERNAL_H */
