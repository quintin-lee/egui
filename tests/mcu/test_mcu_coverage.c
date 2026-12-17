/* tests/mcu/test_mcu_coverage.c - MCU API, low-coverage & regression tests. */
#include "test_mcu_common.h"
#include "font_ui.h"
#include "ui_style.h"

#include <stdlib.h>

static const GuiColor *g_cov_flush_ptrs[4];
static int g_cov_flush_cnt;

static void cov_track_flush(const GuiRect *area, const GuiColor *px)
{
    (void)area;
    if (g_cov_flush_cnt < 4) {
        g_cov_flush_ptrs[g_cov_flush_cnt++] = px;
    }
}

static int g_cov_anim_steps[2];
static int g_cov_anim_done[2];

static void cov_anim_step(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)ctx;
    (void)node;
    (void)val;
    int slot = *(int *)user;
    g_cov_anim_steps[slot]++;
}

static void cov_anim_done(GuiCtx *ctx, GuiIdx node, void *user)
{
    (void)ctx;
    (void)node;
    int slot = *(int *)user;
    g_cov_anim_done[slot]++;
}

static void test_init_poison_and_core_helpers_mcu(void)
{
    GuiCtx ctx;
    memset(&ctx, 0xA5, sizeof(ctx));
    GuiHal hal = cap_hal();
    hal.flush_cb = cov_track_flush;
    egui_init(&ctx, hal, &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    CHECK(ctx.tile_buf_idx == 0u);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx b1 = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, b1, "B1");
    GuiIdx b2 = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, b2, "B2");
    egui_set_state(&ctx, b2, ST_DISABLED, true);
    GuiIdx b3 = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, b3, "B3");
    GuiIdx sl = egui_add_node(&ctx, root, TAG_SLIDER, 0u);
    egui_set_range(&ctx, sl, 0, 100, 20, 5);
    egui_set_value(&ctx, sl, 65);
    CHECK(egui_get_value(&ctx, sl) == 65);

    static const char *const sel_opts[] = { "One", "Two", "Three" };
    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, 0u);
    egui_select_set_options(&ctx, sel, sel_opts, 3u, 0u);
    egui_select_set_index(&ctx, sel, 2u);
    CHECK(egui_select_get_index(&ctx, sel) == 2u);

    CHECK(egui_set_tooltip(&ctx, b1, "Help tip"));
    CHECK(mcu_str_eq(egui_get_tooltip(&ctx, b1), "Help tip"));
    CHECK(egui_get_tooltip(&ctx, b3) == NULL);

    egui_toggle_state(&ctx, b1, ST_CHECKED);
    CHECK((ctx.nodes[b1].state & ST_CHECKED) != 0u);
    egui_toggle_state(&ctx, b1, ST_CHECKED);
    CHECK((ctx.nodes[b1].state & ST_CHECKED) == 0u);

    egui_layout(&ctx);
    g_cov_flush_cnt = 0;
    egui_render_rect(&ctx, R(0, 0, 15, 7), g_tile_ptrs);
    egui_render_rect(&ctx, R(0, 0, 15, 7), g_tile_ptrs);
    CHECK(g_cov_flush_cnt == 2);
    CHECK(g_cov_flush_ptrs[0] == g_tile_ptrs[0] && g_cov_flush_ptrs[1] == g_tile_ptrs[1]);

    ctx.has_dirty = false;
    egui_invalidate_node(&ctx, b1);
    CHECK(ctx.has_dirty);
    ctx.relayout = false;
    CHECK(egui_request_relayout(&ctx));
    CHECK(ctx.relayout);

    /* Reverse focus traversal skips disabled b2 */
    CHECK(egui_focus_prev_from(&ctx, b3) == b1);
    ctx.focused_node = b3;
    egui_set_state(&ctx, b3, ST_FOCUSED, true);
    egui_input_focus_prev(&ctx);
    CHECK(ctx.focused_node == b1);

    /* Animation stop per node */
    g_cov_anim_steps[0] = g_cov_anim_steps[1] = 0;
    g_cov_anim_done[0] = g_cov_anim_done[1] = 0;
    static int s_slot0 = 0;
    static int s_slot1 = 1;
    egui_set_user_data(&ctx, &s_slot0);
    CHECK(egui_anim_start(&ctx, b1, 1u, 0, 100, 100u, EGUI_EASE_LINEAR, cov_anim_step, cov_anim_done));
    CHECK(egui_anim_start(&ctx, b1, 2u, 10, 50, 100u, EGUI_EASE_IN_OUT_QUAD, cov_anim_step, cov_anim_done));
    egui_anim_stop_node(&ctx, b1);
    CHECK(!egui_anim_is_running(&ctx, b1, 1u) && !egui_anim_is_running(&ctx, b1, 2u));
    egui_set_user_data(&ctx, &s_slot1);
    CHECK(egui_anim_start(&ctx, b3, 3u, 0, 100, 80u, EGUI_EASE_LINEAR, cov_anim_step, cov_anim_done));
    egui_tick(&ctx, 100u);
    CHECK(g_cov_anim_steps[0] == 0 && g_cov_anim_done[0] == 0);
    CHECK(g_cov_anim_steps[1] > 0 && g_cov_anim_done[1] == 1);
}

static void test_vector_and_font_public_api_mcu(void)
{
    const int16_t tw = 48;
    const int16_t th = 24;
    GuiColor *tbuf = (GuiColor *)calloc((size_t)tw * (size_t)th, sizeof(GuiColor));
    CHECK(tbuf != NULL);
    if (!tbuf) return;

    GuiRect tile = R(0, 0, (int16_t)(tw - 1), (int16_t)(th - 1));
    GuiRect wide_clip = R(-50, -50, 400, 400);

    egui_hal_draw_hline(tbuf, tw, 4, 20, 5, EGUI_COL(255u, 0u, 0u));
    egui_hal_draw_hline(tbuf, tw, 20, 4, 6, EGUI_COL(0u, 255u, 0u));
    egui_draw_shadow_rrect(tbuf, tw, &tile, &wide_clip, R(4, 4, 30, 18), 4u, 2u);
    egui_draw_shadow_rrect(tbuf, tw, &tile, &wide_clip, R(4, 4, 30, 18), 4u, 0u);

    for (uint8_t ic = (uint8_t)EGUI_ICON_NONE; ic <= (uint8_t)EGUI_ICON_SEARCH; ic++) {
        egui_paint_icon(tbuf, tw, &tile, &wide_clip, R(2, 2, 17, 17),
                        (GuiIconId)ic, EGUI_COL(255u, 255u, 255u));
    }
    egui_draw_line(tbuf, tw, &tile, &wide_clip, 0, 0, 47, 23, 2u, EGUI_COL(0u, 200u, 255u));
    egui_draw_line(tbuf, tw, &tile, &wide_clip, 20, 0, 20, 23, 3u, EGUI_COL(255u, 200u, 0u));
    egui_draw_circle(tbuf, tw, &tile, &wide_clip, 24, 12, 8, EGUI_COL(0u, 255u, 0u), true);
    egui_draw_circle(tbuf, tw, &tile, &wide_clip, 24, 12, 9, EGUI_COL(255u, 0u, 255u), false);
    egui_draw_arc(tbuf, tw, &tile, &wide_clip, 24, 12, 10, 2u, -30, 240, EGUI_COL(255u, 255u, 0u));
    egui_draw_arc(tbuf, tw, &tile, &wide_clip, 24, 12, 6, 1u, 90, -180, EGUI_COL(0u, 128u, 255u));

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    char in_buf[32] = "hello";
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    egui_set_size(&ctx, inp, 40, 20);
    egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "ph");
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0u);
    egui_set_size(&ctx, lbl, 44, 20);
    egui_set_text(&ctx, lbl, "Clip");
    egui_layout(&ctx);

    int16_t mw = 0, mh = 0;
    egui_measure_text(&ctx, "Hello", 14u, &mw, &mh);
    CHECK(mw > 0 && mh > 0);

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[lbl], &st);
    egui_paint_text(tbuf, tw, &tile, &wide_clip, &ctx.nodes[lbl], &st, &g_font_ui);
    egui_paint_text_ex(&ctx, tbuf, tw, &tile, &wide_clip, &ctx.nodes[lbl], &st);
    egui_paint_str_in_rect(&ctx, tbuf, tw, &tile, &wide_clip, R(2, 2, 45, 21),
                           "Hi", 14u, EGUI_COL(255u, 255u, 255u), TEXT_ALIGN_CENTER);
    egui_paint_str_wrapped(&ctx, tbuf, tw, &tile, &wide_clip, R(2, 2, 45, 21),
                           "Wrap text", 14u, EGUI_COL(255u, 255u, 255u), TEXT_ALIGN_RIGHT);
    egui_resolve_style(&ctx, &ctx.nodes[inp], &st);
    egui_paint_input(&ctx, tbuf, tw, &tile, &wide_clip, &ctx.nodes[inp], &st);

    /* NULL pointer safety */
    egui_paint_text(NULL, tw, &tile, &wide_clip, &ctx.nodes[lbl], &st, &g_font_ui);
    egui_paint_text(tbuf, tw, NULL, &wide_clip, &ctx.nodes[lbl], &st, &g_font_ui);
    egui_paint_text_ex(NULL, tbuf, tw, &tile, &wide_clip, &ctx.nodes[lbl], &st);
    egui_paint_str_in_rect(NULL, tbuf, tw, &tile, &wide_clip, tile, "x", 14u, 0u, 0u);
    egui_paint_str_wrapped(NULL, tbuf, tw, &tile, &wide_clip, tile, "x", 14u, 0u, 0u);
    egui_paint_input(NULL, tbuf, tw, &tile, &wide_clip, &ctx.nodes[inp], &st);
    egui_paint_input(&ctx, NULL, tw, &tile, &wide_clip, &ctx.nodes[inp], &st);

    free(tbuf);
}

typedef struct {
    GuiCtx *ctx;
    int     starts;
    int     moves;
    int     cancels;
    bool    cancel_on_start;
    int     on_clicks;
    int     removed_on_change;
} CovReentState;

static CovReentState g_cov_reent;

static bool on_cov_dnd(GuiIdx source, GuiIdx target, GuiDndEvent ev,
                       int16_t x, int16_t y, uint32_t payload_id,
                       void *payload_ptr, void *user)
{
    (void)source; (void)target; (void)x; (void)y;
    (void)payload_id; (void)payload_ptr; (void)user;
    if (ev == EGUI_DND_START) {
        g_cov_reent.starts++;
        if (g_cov_reent.cancel_on_start) egui_dnd_cancel(g_cov_reent.ctx);
        return true;
    }
    if (ev == EGUI_DND_MOVE) g_cov_reent.moves++;
    if (ev == EGUI_DND_CANCEL) g_cov_reent.cancels++;
    return true;
}

static void on_cov_roller_kill(GuiIdx node, uint16_t idx, void *user)
{
    (void)idx;
    (void)user;
    g_cov_reent.removed_on_change++;
    egui_remove_node(g_cov_reent.ctx, node);
}

static void on_cov_dead_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_cov_reent.on_clicks++;
}

static void test_pointer_and_dnd_reentrancy_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn, 80, 28);
    egui_set_tooltip(&ctx, btn, "Btn Tip");

    static const char *const opts[] = { "A", "B", "C", "D" };
    GuiIdx rl = egui_add_node(&ctx, root, TAG_ROLLER, 0u);
    egui_set_size(&ctx, rl, 90, 90);
    egui_roller_set_options(&ctx, rl, opts, 4u, 0u);

    GuiIdx sp = egui_add_node(&ctx, root, TAG_SPLITTER, 0u);
    egui_set_size(&ctx, sp, 160, 60);
    (void)egui_add_node(&ctx, sp, TAG_BOX, 0u);
    (void)egui_add_node(&ctx, sp, TAG_BOX, 0u);
    egui_splitter_configure(&ctx, sp, EGUI_SPLIT_HORIZONTAL, 400);
    egui_splitter_set_ratio(&ctx, sp, 600);
    CHECK(egui_splitter_get_ratio(&ctx, sp) == 600);

    egui_layout(&ctx);

    /* Hover + tooltip + pointer leave */
    int16_t bx = (int16_t)(ctx.nodes[btn].x + 10);
    int16_t by = (int16_t)(ctx.nodes[btn].y + 10);
    egui_input_pointer_move(&ctx, bx, by);
    egui_tick(&ctx, 700u);
    GuiRect tip_r = { 0, 0, 0, 0 };
    CHECK(egui_tooltip_rect(&ctx, &tip_r));
    egui_input_pointer_leave(&ctx);
    CHECK(ctx.hovered_node == EGUI_NULL_IDX);

    /* DnD cancel + re-entrancy when cancelled inside START */
    memset(&g_cov_reent, 0, sizeof(g_cov_reent));
    g_cov_reent.ctx = &ctx;
    egui_dnd_set_handler(&ctx, on_cov_dnd);
    CHECK(egui_dnd_begin(&ctx, btn, 1u, NULL, "drag", true));
    CHECK(egui_dnd_is_active(&ctx));
    egui_dnd_cancel(&ctx);
    CHECK(!egui_dnd_is_active(&ctx) && g_cov_reent.cancels == 1);

    memset(&g_cov_reent, 0, sizeof(g_cov_reent));
    g_cov_reent.ctx = &ctx;
    g_cov_reent.cancel_on_start = true;
    (void)egui_dnd_begin(&ctx, btn, 2u, NULL, "reent", true);
    CHECK(g_cov_reent.starts == 1 && g_cov_reent.cancels == 1 && g_cov_reent.moves == 0);
    CHECK(!egui_dnd_is_active(&ctx));

    /* Roller change callback destroys node on touch-up; on_click must NOT fire */
    memset(&g_cov_reent, 0, sizeof(g_cov_reent));
    g_cov_reent.ctx = &ctx;
    egui_roller_set_on_change(&ctx, rl, on_cov_roller_kill);
    egui_set_on_click(&ctx, rl, on_cov_dead_click);
    GuiRect next_row = { 0, 0, 0, 0 };
    CHECK(egui_roller_row_rect(&ctx, rl, 1, &next_row));
    int16_t rx = (int16_t)((next_row.x1 + next_row.x2) / 2);
    int16_t ry = (int16_t)((next_row.y1 + next_row.y2) / 2);
    egui_input_touch(&ctx, rx, ry, true);
    egui_input_touch(&ctx, rx, ry, false);
    CHECK(g_cov_reent.removed_on_change == 1 && g_cov_reent.on_clicks == 0);
}

static void cov_grid_label(uint32_t idx, char *buf, uint16_t cap, void *user)
{
    (void)user;
    snprintf(buf, cap, "G%u", (unsigned)idx);
}

static void cov_list_cell(GuiIdx node, uint32_t row, uint8_t col, char *buf, uint16_t cap, void *user)
{
    (void)node; (void)col; (void)user;
    snprintf(buf, cap, "R%u", (unsigned)row);
}

static void test_widget_api_gaps_and_regressions_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* Accordion */
    static const char *const acc_titles[] = { "Sec0", "Sec1" };
    GuiIdx p0 = egui_add_node(&ctx, root, TAG_BOX, 0u);
    GuiIdx p1 = egui_add_node(&ctx, root, TAG_BOX, 0u);
    GuiIdx acc_panels[2] = { p0, p1 };
    GuiIdx acc = egui_add_node(&ctx, root, TAG_ACCORDION, 0u);
    egui_set_size(&ctx, acc, 160, 80);
    egui_accordion_set_sections(&ctx, acc, acc_titles, acc_panels, 2u);
    egui_accordion_set_flags(&ctx, acc, EGUI_ACCORDION_MULTI);
    CHECK(egui_accordion_get_flags(&ctx, acc) == EGUI_ACCORDION_MULTI);
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    egui_accordion_toggle(&ctx, acc, 0u);
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 0u));
    egui_accordion_toggle(&ctx, acc, 0u);
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));

    /* Arc & LED */
    GuiIdx arc = egui_add_node(&ctx, root, TAG_ARC, 0u);
    egui_set_size(&ctx, arc, 56, 56);
    egui_arc_configure(&ctx, arc, 0, 100, 20, 5);
    egui_arc_set_angles(&ctx, arc, 120, 300);
    egui_arc_set_thickness(&ctx, arc, 6u);
    egui_arc_set_value(&ctx, arc, 55);
    CHECK(egui_arc_get_value(&ctx, arc) == 55);
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_SHOW_VALUE);
    CHECK(egui_arc_get_flags(&ctx, arc) == EGUI_ARC_SHOW_VALUE);

    GuiIdx led = egui_add_node(&ctx, root, TAG_LED, 0u);
    egui_set_size(&ctx, led, 20, 20);
    egui_led_configure(&ctx, led, EGUI_COL(255u, 0u, 0u), false, 120u);
    CHECK(!egui_led_is_on(&ctx, led));
    egui_led_set_on(&ctx, led, true);
    CHECK(egui_led_is_on(&ctx, led));
    egui_led_set_color(&ctx, led, EGUI_COL(0u, 255u, 0u));
    CHECK(egui_led_get_color(&ctx, led) == EGUI_COL(0u, 255u, 0u));
    egui_led_set_brightness(&ctx, led, 200u);
    CHECK(egui_led_get_brightness(&ctx, led) == 200u);

    /* Chart */
    static const int16_t ch_vals[] = { 10, 25, 40, 15 };
    GuiIdx ch = egui_add_node(&ctx, root, TAG_CHART, 0u);
    egui_set_size(&ctx, ch, 140, 60);
    egui_chart_configure(&ctx, ch, EGUI_CHART_BAR, 0, 50, EGUI_CHART_SHOW_GRID);
    egui_chart_set_series(&ctx, ch, 0u, ch_vals, 4u, EGUI_COL(0u, 120u, 255u));
    CHECK(egui_chart_get_flags(&ctx, ch) == EGUI_CHART_SHOW_GRID);
    egui_chart_set_selected(&ctx, ch, 2);
    CHECK(egui_chart_get_selected(&ctx, ch) == 2);

    /* Combobox */
    static const char *const cb_items[] = { "Alpha", "Beta", "Gamma" };
    char cb_buf[32] = "";
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0u);
    egui_set_size(&ctx, cb, 120, 28);
    egui_combobox_bind(&ctx, cb, cb_buf, (uint16_t)sizeof(cb_buf), "Pick");
    egui_combobox_set_items(&ctx, cb, cb_items, 3u);
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_OPEN_ON_TYPE);
    CHECK(egui_combobox_get_flags(&ctx, cb) == EGUI_COMBO_OPEN_ON_TYPE);
    egui_combobox_set_selected(&ctx, cb, 1);
    CHECK(egui_combobox_get_selected(&ctx, cb) == 1);
    egui_combobox_open(&ctx, cb);
    CHECK(egui_combobox_is_open(&ctx, cb));
    egui_combobox_close(&ctx);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* ColorPicker & DatePicker */
    GuiIdx cp = egui_add_node(&ctx, root, TAG_COLORPICKER, 0u);
    egui_set_size(&ctx, cp, 120, 90);
    egui_colorpicker_configure(&ctx, cp, EGUI_COL(255u, 0u, 0u), 0u);
    egui_colorpicker_set_flags(&ctx, cp, EGUI_COLORPICKER_SHOW_SWATCHES);
    CHECK(egui_colorpicker_get_flags(&ctx, cp) == EGUI_COLORPICKER_SHOW_SWATCHES);
    egui_colorpicker_set_color(&ctx, cp, EGUI_COL(0u, 0u, 255u));

    GuiIdx dp = egui_add_node(&ctx, root, TAG_DATEPICKER, 0u);
    egui_set_size(&ctx, dp, 180, 140);
    egui_datepicker_configure(&ctx, dp, 2024, 1, 31);
    egui_datepicker_set_date(&ctx, dp, 2024, 2, 31);
    int16_t yy = 0; uint8_t mm = 0, dd = 0;
    CHECK(egui_datepicker_get_date(&ctx, dp, &yy, &mm, &dd));
    CHECK(yy == 2024 && mm == 2 && dd == 29); /* 2024 leap year clamp */
    egui_datepicker_set_bounds(&ctx, dp, 1890, 1, 1, 2099, 12, 31);
    egui_datepicker_set_date(&ctx, dp, 1900, 2, 29);
    CHECK(egui_datepicker_get_date(&ctx, dp, &yy, &mm, &dd) && yy == 1900 && dd == 28);
    egui_datepicker_set_date(&ctx, dp, 2000, 2, 29);
    CHECK(egui_datepicker_get_date(&ctx, dp, &yy, &mm, &dd) && yy == 2000 && dd == 29);

    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Second context: Nav, GridView, Keyboard, List overflow, PageView, Roller, Tree, Overlays */
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    static const char *const seg_opts[] = { "Day", "Week", "Month" };
    GuiIdx seg = egui_add_node(&ctx, root, TAG_SEGMENTED, 0u);
    egui_set_size(&ctx, seg, 150, 26);
    egui_segmented_set_options(&ctx, seg, seg_opts, 3u, 0u);
    egui_segmented_set_selected(&ctx, seg, 2u);
    CHECK(egui_segmented_get_selected(&ctx, seg) == 2u);

    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0u);
    egui_set_size(&ctx, pg, 220, 28);
    egui_pagination_set_total(&ctx, pg, 12u, 1u);
    egui_pagination_set_page(&ctx, pg, 9u);
    CHECK(egui_pagination_get_page(&ctx, pg) == 9u);

    GuiIdx gv = egui_add_node(&ctx, root, TAG_GRIDVIEW, 0u);
    egui_set_size(&ctx, gv, 150, 90);
    egui_gridview_set_model(&ctx, gv, 20u, cov_grid_label);
    egui_gridview_set_selected(&ctx, gv, 12);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 12);
    egui_gridview_set_scroll(&ctx, gv, 40);
    egui_gridview_scroll_to(&ctx, gv, 18u);

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0u);
    egui_set_size(&ctx, kb, 200, 80);
    egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, EGUI_NULL_IDX);
    CHECK(egui_keyboard_get_flags(&ctx, kb) == EGUI_KB_AUTO_LOWER);
    CHECK(egui_keyboard_row_count(EGUI_KB_LOWER) > 0u);
    CHECK(egui_keyboard_col_count(EGUI_KB_LOWER, 0u) > 0u);
    CHECK(egui_keyboard_key_label(EGUI_KB_LOWER, 0u, 0u) != NULL);

    GuiIdx lst = egui_add_node(&ctx, root, TAG_LIST, 0u);
    egui_set_size(&ctx, lst, 140, 80);
    egui_list_configure(&ctx, lst, 100000000u, 24, cov_list_cell);
    egui_list_set_selected(&ctx, lst, 5);
    CHECK(egui_list_get_selected(&ctx, lst) == 5);
    egui_list_set_scroll(&ctx, lst, 200);
    CHECK(egui_list_get_scroll(&ctx, lst) >= 0);
    egui_list_scroll_to_row(&ctx, lst, 99999990u);
    CHECK(egui_list_get_scroll(&ctx, lst) >= 0);

    GuiIdx pv = egui_add_node(&ctx, root, TAG_PAGEVIEW, 0u);
    egui_set_size(&ctx, pv, 120, 60);
    (void)egui_add_node(&ctx, pv, TAG_BOX, 0u);
    (void)egui_add_node(&ctx, pv, TAG_BOX, 0u);
    egui_pageview_configure(&ctx, pv, EGUI_PAGEVIEW_INDICATORS);
    CHECK(egui_pageview_get_flags(&ctx, pv) == EGUI_PAGEVIEW_INDICATORS);

    static const char *const rl_opts[] = { "X", "Y", "Z" };
    GuiIdx rl = egui_add_node(&ctx, root, TAG_ROLLER, 0u);
    egui_set_size(&ctx, rl, 80, 60);
    egui_roller_set_options(&ctx, rl, rl_opts, 3u, 0u);
    egui_roller_set_selected(&ctx, rl, 2u);
    CHECK(egui_roller_get_selected(&ctx, rl) == 2u);
    CHECK(egui_roller_get_flags(&ctx, rl) == 0u);

    GuiTreeItem t_items[2] = {
        { "Root", 0u, 0u, NULL, 0u },
        { "Leaf", 1u, 0u, NULL, 0u }
    };
    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0u);
    egui_set_size(&ctx, tr, 140, 60);
    egui_tree_set_items(&ctx, tr, t_items, 2u);
    egui_tree_set_indent(&ctx, tr, 14);
    egui_tree_toggle(&ctx, tr, 0u);
    CHECK(egui_tree_is_expanded(&ctx, tr, 0u));

    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 180, 90);
    static uint16_t tall_px[20000];
    GuiImage tall_img = { 1u, 20000u, EGUI_IMG_RGB565, 0u, tall_px };
    GuiDocBlock dvb[2];
    memset(dvb, 0, sizeof(dvb));
    dvb[0].kind = EGUI_DOC_TOOL_CALL;
    dvb[0].id = 1u;
    dvb[0].title = "Tool";
    dvb[0].title_len = 4u;
    dvb[0].text = "Out";
    dvb[0].text_len = 3u;
    dvb[1].kind = EGUI_DOC_IMAGE;
    dvb[1].id = 2u;
    dvb[1].image = &tall_img;
    egui_docview_set_blocks(&ctx, dv, dvb, 2u);
    CHECK(egui_docview_get_flags(&ctx, dv) == (EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_FOLLOW_BOTTOM));
    egui_docview_set_block_collapsed(&ctx, dv, 0u, true);
    CHECK(egui_docview_is_block_collapsed(&ctx, dv, 0u));
    egui_docview_scroll_to(&ctx, dv, 40);

    /* RichText >65535 single-word guard */
    char *huge_word = (char *)malloc(70002u);
    CHECK(huge_word != NULL);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, 0u);
    egui_set_size(&ctx, rt, 180, 40);
    if (huge_word) {
        memset(huge_word, 'A', 70000u);
        huge_word[70000] = '\0';
        GuiRichSpan rs = { huge_word, 0u, 0u, 0u };
        egui_richtext_set_spans(&ctx, rt, &rs, 1u);
    }

    egui_layout(&ctx);
    GuiRect body = { 0, 0, 0, 0 };
    int32_t max_sc = 0;
    CHECK(egui_gridview_viewport(&ctx, gv, &body, &max_sc));
    CHECK(egui_tree_viewport(&ctx, tr, &body, &max_sc));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    free(huge_word);

    /* Overlays close & query APIs */
    static const GuiCmdItem cmds[1] = { { "/help", "Help", "h", 1u } };
    egui_cmdpalette_open(&ctx, cmds, 1u, "Cmd", NULL, NULL);
    egui_cmdpalette_set_query(&ctx, "help");
    CHECK(egui_cmdpalette_match_count(&ctx) == 1u);
    egui_cmdpalette_close(&ctx);

    GuiIdx pop = egui_add_node(&ctx, root, TAG_POPOVER, 0u);
    egui_set_size(&ctx, pop, 80, 40);
    egui_popover_open(&ctx, pop, seg, EGUI_POPOVER_BOTTOM, NULL);
    CHECK(egui_popover_is_open(&ctx));
    egui_popover_close(&ctx);
    CHECK(!egui_popover_is_open(&ctx));

    GuiIdx drw = egui_add_node(&ctx, root, TAG_DRAWER, 0u);
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_LEFT, 80, true, NULL);
    CHECK(egui_drawer_is_open(&ctx));
    egui_drawer_close(&ctx);
    CHECK(!egui_drawer_is_open(&ctx));

    egui_msgbox_open(&ctx, "Info", "Message", EGUI_MSGBOX_OK | EGUI_MSGBOX_CANCEL, NULL);
    GuiRect mb_r = { 0, 0, 0, 0 };
    CHECK(egui_msgbox_rect(&ctx, &mb_r));
    egui_msgbox_close(&ctx);
    CHECK(!egui_msgbox_is_open(&ctx));
}

static uint32_t g_cov_wake_calls;
static void cov_wake_cb(void *user)
{
    (void)user;
    g_cov_wake_calls++;
}

static void test_async_queue_regressions_mcu(void)
{
    GuiWorkerEvent slots[4];
    GuiWorkerQueue q;
    CHECK(!egui_worker_queue_init(NULL, slots, 4u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, NULL, 4u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 1u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 3u, NULL, NULL));

    g_cov_wake_calls = 0u;
    CHECK(egui_worker_queue_init(&q, slots, 4u, cov_wake_cb, NULL));

    /* Uninitialized tail-byte zeroing regression */
    GuiWorkerEvent dirty_ev;
    memset(&dirty_ev, 0xDD, sizeof(dirty_ev));
    dirty_ev.job_id = 7u;
    dirty_ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
    dirty_ev.flags = 0u;
    dirty_ev.code = 0;
    dirty_ev.len = 3u;
    memcpy(dirty_ev.text, "abc", 3u);
    CHECK(egui_worker_queue_push(&q, &dirty_ev));
    CHECK(g_cov_wake_calls == 1u);

    GuiWorkerEvent out_ev;
    memset(&out_ev, 0xEE, sizeof(out_ev));
    CHECK(egui_worker_queue_pop(&q, &out_ev));
    CHECK(out_ev.len == 3u && out_ev.text[3] == '\0');
    bool tail_zero = true;
    for (size_t i = 4u; i < sizeof(out_ev.text); i++) {
        if (out_ev.text[i] != '\0') tail_zero = false;
    }
    CHECK(tail_zero);

    /* Full queue drop counter */
    for (uint32_t i = 0u; i < 4u; i++) CHECK(egui_worker_queue_push(&q, &dirty_ev));
    CHECK(egui_worker_queue_is_full(&q));
    CHECK(!egui_worker_queue_push(&q, &dirty_ev));
    CHECK(egui_worker_queue_dropped(&q) == 1u);
    CHECK(egui_worker_queue_wake_count(&q) == 5u);
    egui_worker_queue_reset(&q);
    CHECK(egui_worker_queue_is_empty(&q));

    /* Chunked UTF-8 split around EGUI_WORKER_CHUNK_CAP - 1 boundary */
    char msg[360];
    uint32_t pos = 0u;
    while (pos + 4u < 340u) {
        if (pos > 105u && pos < 125u) {
            /* 4-byte emoji UTF-8 across chunk boundary */
            msg[pos++] = (char)0xF0u;
            msg[pos++] = (char)0x9Fu;
            msg[pos++] = (char)0x9Au;
            msg[pos++] = (char)0x80u;
        } else if (pos > 225u && pos < 245u) {
            /* 3-byte CJK UTF-8 across second chunk boundary */
            msg[pos++] = (char)0xE4u;
            msg[pos++] = (char)0xB8u;
            msg[pos++] = (char)0xADu;
        } else {
            msg[pos++] = 'a';
        }
    }
    msg[pos] = '\0';

    uint32_t pushed = egui_worker_queue_push_chunked(&q, 9u, EGUI_WORKER_EV_TEXT_DELTA, 0u, 0, msg, pos);
    CHECK(pushed == pos);
    char reassembled[360];
    uint32_t rpos = 0u;
    while (egui_worker_queue_pop(&q, &out_ev)) {
        CHECK(out_ev.len > 0u);
        uint8_t last_b = (uint8_t)out_ev.text[out_ev.len - 1u];
        /* Last byte of chunk must not be a truncated UTF-8 lead byte */
        CHECK(last_b < 0xC0u || (out_ev.len >= 2u && ((uint8_t)out_ev.text[out_ev.len - 1u] & 0xC0u) == 0x80u));
        memcpy(reassembled + rpos, out_ev.text, out_ev.len);
        rpos += out_ev.len;
    }
    CHECK(rpos == pos && memcmp(reassembled, msg, pos) == 0);
}

static void test_pointer_move_overlays_and_cursors_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    static const GuiMenuItem sub_items[2] = {
        { "SubA", 0u, NULL, NULL, 0u },
        { "SubB", 0u, NULL, NULL, 0u }
    };
    static const GuiMenuItem file_items[2] = {
        { "Recent", 0u, NULL, sub_items, 2u },
        { "Save", 0u, "Ctrl+S", NULL, 0u }
    };
    static const GuiMenuItem edit_items[1] = {
        { "Copy", 0u, NULL, NULL, 0u }
    };
    static const GuiMenubarMenu mb_menus[2] = {
        { "File", file_items, 2u },
        { "Edit", edit_items, 1u }
    };
    GuiIdx mb = egui_add_node(&ctx, root, TAG_MENUBAR, 0u);
    egui_set_size(&ctx, mb, 280, 24);
    egui_menubar_set_menus(&ctx, mb, mb_menus, 2u, NULL);

    static const char *const col_hdrs[2] = { "Name", "Size" };
    static const uint16_t col_ws[2] = { 80u, 80u };
    GuiIdx lst = egui_add_node(&ctx, root, TAG_LIST, 0u);
    egui_set_size(&ctx, lst, 200, 72);
    egui_list_configure(&ctx, lst, 25u, 18, cov_list_cell);
    egui_list_set_columns(&ctx, lst, 2u, col_hdrs, col_ws, 20);
    egui_list_set_resizable(&ctx, lst, true);

    GuiIdx sp_h = egui_add_node(&ctx, root, TAG_SPLITTER, 0u);
    egui_set_size(&ctx, sp_h, 160, 40);
    (void)egui_add_node(&ctx, sp_h, TAG_BOX, 0u);
    (void)egui_add_node(&ctx, sp_h, TAG_BOX, 0u);
    egui_splitter_configure(&ctx, sp_h, EGUI_SPLIT_HORIZONTAL, 500);

    GuiIdx sp_v = egui_add_node(&ctx, root, TAG_SPLITTER, 0u);
    egui_set_size(&ctx, sp_v, 160, 40);
    (void)egui_add_node(&ctx, sp_v, TAG_BOX, 0u);
    (void)egui_add_node(&ctx, sp_v, TAG_BOX, 0u);
    egui_splitter_configure(&ctx, sp_v, EGUI_SPLIT_VERTICAL, 500);

    char in_buf[16] = "abc";
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    egui_set_size(&ctx, inp, 90, 22);
    egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "ph");

    GuiIdx dis_btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, dis_btn, 70, 22);
    egui_set_state(&ctx, dis_btn, ST_DISABLED, true);

    egui_layout(&ctx);

    /* Cursor queries across node states */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[inp].x + 8),
                            (int16_t)(ctx.nodes[inp].y + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[dis_btn].x + 8),
                            (int16_t)(ctx.nodes[dis_btn].y + 8));
    GuiCursor dc = egui_get_cursor(&ctx);
    CHECK(dc == EGUI_CURSOR_NOT_ALLOWED || dc == EGUI_CURSOR_DEFAULT);

    /* Splitter hover + drag cursors (horizontal & vertical) */
    GuiRect sash_r = { 0, 0, 0, 0 };
    CHECK(egui_splitter_sash_rect(&ctx, sp_h, &sash_r));
    int16_t sx = (int16_t)((sash_r.x1 + sash_r.x2) / 2);
    int16_t sy = (int16_t)((sash_r.y1 + sash_r.y2) / 2);
    egui_input_pointer_move(&ctx, sx, sy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_pointer_move(&ctx, (int16_t)(sx + 16), sy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
    egui_input_touch(&ctx, (int16_t)(sx + 16), sy, false);

    CHECK(egui_splitter_sash_rect(&ctx, sp_v, &sash_r));
    sx = (int16_t)((sash_r.x1 + sash_r.x2) / 2);
    sy = (int16_t)((sash_r.y1 + sash_r.y2) / 2);
    egui_input_pointer_move(&ctx, sx, sy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_V);

    /* List header column divider hover + resize drag + scrollbar thumb drag */
    int16_t cx[EGUI_LIST_MAX_COLS] = { 0 };
    int16_t cw[EGUI_LIST_MAX_COLS] = { 0 };
    if (egui_list_col_rects(&ctx, lst, cx, cw) >= 1u) {
        int16_t div_x = (int16_t)(cx[0] + cw[0]);
        int16_t hdr_y = (int16_t)(ctx.nodes[lst].y + 8);
        egui_input_pointer_move(&ctx, div_x, hdr_y);
        CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
        egui_input_touch(&ctx, div_x, hdr_y, true);
        egui_input_pointer_move(&ctx, (int16_t)(div_x + 15), hdr_y);
        CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
        egui_input_touch(&ctx, (int16_t)(div_x + 15), hdr_y, false);
    }

    GuiRect sb_tr = { 0, 0, 0, 0 }, sb_th = { 0, 0, 0, 0 };
    int32_t sb_max = 0;
    if (egui_scrollbar_rects(&ctx, lst, &sb_tr, &sb_th, &sb_max) && sb_max > 0) {
        int16_t tx = (int16_t)((sb_th.x1 + sb_th.x2) / 2);
        int16_t ty = (int16_t)((sb_th.y1 + sb_th.y2) / 2);
        egui_input_pointer_move(&ctx, tx, ty);
        egui_input_touch(&ctx, tx, ty, true);
        egui_input_pointer_move(&ctx, tx, (int16_t)(ty + 18));
        egui_input_touch(&ctx, tx, (int16_t)(ty + 18), false);
    }

    /* Menubar + cascade submenu pointer moves */
    GuiRect mb0 = { 0, 0, 0, 0 }, mb1 = { 0, 0, 0, 0 };
    CHECK(egui_menubar_item_rect(&ctx, mb, 0u, &mb0));
    CHECK(egui_menubar_item_rect(&ctx, mb, 1u, &mb1));
    egui_input_touch(&ctx, (int16_t)((mb0.x1 + mb0.x2) / 2), (int16_t)((mb0.y1 + mb0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((mb0.x1 + mb0.x2) / 2), (int16_t)((mb0.y1 + mb0.y2) / 2), false);
    CHECK(egui_menu_is_open(&ctx));

    GuiRect mr0 = { 0, 0, 0, 0 };
    if (egui_menu_level_rect(&ctx, 0u, &mr0)) {
        egui_input_pointer_move(&ctx, (int16_t)(mr0.x1 + 10), (int16_t)(mr0.y1 + 10));
        egui_input_pointer_move(&ctx, (int16_t)(mr0.x1 + 10), (int16_t)(mr0.y2 - 6));
        egui_input_pointer_move(&ctx, (int16_t)(mr0.x1 + 10), (int16_t)(mr0.y1 + 10));
        egui_input_pointer_move(&ctx, (int16_t)((mb1.x1 + mb1.x2) / 2),
                                (int16_t)((mb1.y1 + mb1.y2) / 2));
        egui_input_pointer_move(&ctx, 315, 235);
    }
    egui_menu_close(&ctx);

    /* Autocomplete pointer move & cursor */
    static const GuiAutoItem ac_items[3] = {
        { "/open", "Open", "/open", 1u },
        { "/save", "Save", "/save", 2u },
        { "/quit", "Quit", "/quit", 3u }
    };
    egui_autocomplete_open(&ctx, inp, (GuiRect){ 10, 40, 140, 62 }, "Actions",
                           ac_items, 3u, "", NULL, NULL);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER || egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    GuiRect ac_r = { 0, 0, 0, 0 };
    if (egui_autocomplete_item_rect(&ctx, 1u, &ac_r)) {
        egui_input_pointer_move(&ctx, (int16_t)((ac_r.x1 + ac_r.x2) / 2),
                                (int16_t)((ac_r.y1 + ac_r.y2) / 2));
    }
    egui_autocomplete_close(&ctx);
}

static void test_style_all_props_and_datepicker_deep_mcu(void)
{
    static const CssProp all_props[] = {
        { PROP_BG_COLOR,     UNIT_RAW, {.u16 = 0x1234u} },
        { PROP_TEXT_COLOR,   UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u16 = 0x5678u} },
        { PROP_WIDTH,        UNIT_PX,  {.i16 = 180} },
        { PROP_HEIGHT,       UNIT_PX,  {.i16 = 150} },
        { PROP_PAD,          UNIT_PX,  {.i16 = 4} },
        { PROP_MARGIN,       UNIT_PX,  {.i16 = 2} },
        { PROP_GAP,          UNIT_PX,  {.i16 = 3} },
        { PROP_RADIUS,       UNIT_PX,  {.i16 = 5} },
        { PROP_BORDER_W,     UNIT_PX,  {.i16 = 1} },
        { PROP_FLEX_DIR,     UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_JUSTIFY,      UNIT_RAW, {.u16 = ALIGN_CENTER} },
        { PROP_ALIGN,        UNIT_RAW, {.u16 = ALIGN_STRETCH} },
        { PROP_DISPLAY,      UNIT_RAW, {.u16 = 0u} },
        { PROP_POSITION,     UNIT_RAW, {.u16 = POS_ABSOLUTE} },
        { PROP_LEFT,         UNIT_PX,  {.i16 = 12} },
        { PROP_TOP,          UNIT_PX,  {.i16 = 8} },
        { PROP_TEXT_ALIGN,   UNIT_RAW, {.u16 = TEXT_ALIGN_RIGHT} },
        { PROP_FLEX_GROW,    UNIT_RAW, {.i16 = 2} },
        { PROP_OVERFLOW,     UNIT_RAW, {.u16 = OVERFLOW_HIDDEN} },
        { PROP_FONT_SIZE,    UNIT_PX,  {.i16 = 14} },
        { PROP_FONT_WEIGHT,  UNIT_RAW, {.u16 = 1u} },
        { PROP_CURSOR,       UNIT_RAW, {.u16 = EGUI_CURSOR_GRAB} },
        { PROP_WHITE_SPACE,  UNIT_RAW, {.u16 = WHITE_SPACE_NORMAL} },
        { PROP_FLEX_WRAP,    UNIT_RAW, {.u16 = FLEX_WRAP} },
        { PROP_MAX_WIDTH,    UNIT_PX,  {.i16 = 240} },
        { PROP_MIN_WIDTH,    UNIT_PX,  {.i16 = 60} },
        { PROP_ELEVATION,    UNIT_RAW, {.i16 = 9} }, /* clamped to 3 */
        { PROP_OPACITY,      UNIT_RAW, {.i16 = 128} },
    };
    static const CssProp neg_elev[] = {
        { PROP_ELEVATION,    UNIT_RAW, {.i16 = -2} }, /* clamped to 0 */
        { PROP_OPACITY,      UNIT_RAW, {.i16 = 300} },
    };
    static const CssRule all_rules[] = {
        { 0x0010u, TAG_BOX, 0u, 0x0001u, 0, (uint8_t)(sizeof(all_props) / sizeof(all_props[0])) },
        { 0x0011u, TAG_BOX, 0u, 0x0002u, (uint16_t)(sizeof(all_props) / sizeof(all_props[0])), 2u },
    };
    static const CssProp combined_props[] = {
        { PROP_BG_COLOR,     UNIT_RAW, {.u16 = 0x1234u} },
        { PROP_TEXT_COLOR,   UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u16 = 0x5678u} },
        { PROP_WIDTH,        UNIT_PX,  {.i16 = 180} },
        { PROP_HEIGHT,       UNIT_PX,  {.i16 = 150} },
        { PROP_PAD,          UNIT_PX,  {.i16 = 4} },
        { PROP_MARGIN,       UNIT_PX,  {.i16 = 2} },
        { PROP_GAP,          UNIT_PX,  {.i16 = 3} },
        { PROP_RADIUS,       UNIT_PX,  {.i16 = 5} },
        { PROP_BORDER_W,     UNIT_PX,  {.i16 = 1} },
        { PROP_FLEX_DIR,     UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_JUSTIFY,      UNIT_RAW, {.u16 = ALIGN_CENTER} },
        { PROP_ALIGN,        UNIT_RAW, {.u16 = ALIGN_STRETCH} },
        { PROP_DISPLAY,      UNIT_RAW, {.u16 = 0u} },
        { PROP_POSITION,     UNIT_RAW, {.u16 = POS_ABSOLUTE} },
        { PROP_LEFT,         UNIT_PX,  {.i16 = 12} },
        { PROP_TOP,          UNIT_PX,  {.i16 = 8} },
        { PROP_TEXT_ALIGN,   UNIT_RAW, {.u16 = TEXT_ALIGN_RIGHT} },
        { PROP_FLEX_GROW,    UNIT_RAW, {.i16 = 2} },
        { PROP_OVERFLOW,     UNIT_RAW, {.u16 = OVERFLOW_HIDDEN} },
        { PROP_FONT_SIZE,    UNIT_PX,  {.i16 = 14} },
        { PROP_FONT_WEIGHT,  UNIT_RAW, {.u16 = 1u} },
        { PROP_CURSOR,       UNIT_RAW, {.u16 = EGUI_CURSOR_GRAB} },
        { PROP_WHITE_SPACE,  UNIT_RAW, {.u16 = WHITE_SPACE_NORMAL} },
        { PROP_FLEX_WRAP,    UNIT_RAW, {.u16 = FLEX_WRAP} },
        { PROP_MAX_WIDTH,    UNIT_PX,  {.i16 = 240} },
        { PROP_MIN_WIDTH,    UNIT_PX,  {.i16 = 60} },
        { PROP_ELEVATION,    UNIT_RAW, {.i16 = 9} },
        { PROP_OPACITY,      UNIT_RAW, {.i16 = 128} },
        { PROP_ELEVATION,    UNIT_RAW, {.i16 = -2} },
        { PROP_OPACITY,      UNIT_RAW, {.i16 = 300} },
    };
    (void)all_props;
    (void)neg_elev;
    static const GuiStylesheet full_sheet = { all_rules, 2u, combined_props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &full_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx b1 = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx b2 = egui_add_node(&ctx, b1, TAG_BOX, 0x0002u);
    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[b1], &st);
    CHECK(st.elevation == 3u && st.opacity_inv == 127u && st.cursor == EGUI_CURSOR_GRAB);
    CHECK((st.font_size & EGUI_FONT_BOLD) != 0u && st.max_w == 240 && st.min_w == 60);
    egui_resolve_style(&ctx, &ctx.nodes[b2], &st);
    CHECK(st.elevation == 0u && st.opacity_inv == 0u);

    /* DatePicker deep interaction: bounds, view nav, day clicks, Dec<->Jan rollover */
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dp = egui_add_node(&ctx, root, TAG_DATEPICKER, 0u);
    egui_set_size(&ctx, dp, 210, 170);
    egui_datepicker_configure(&ctx, dp, 2024, 12, 31);
    egui_datepicker_set_bounds(&ctx, dp, 2024, 11, 5, 2025, 2, 15);
    egui_datepicker_set_view(&ctx, dp, 2024, 12);
    int16_t vy = 0; uint8_t vm = 0;
    CHECK(egui_datepicker_get_view(&ctx, dp, &vy, &vm) && vy == 2024 && vm == 12);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect nav_prev = { 0, 0, 0, 0 }, nav_next = { 0, 0, 0, 0 }, day_r = { 0, 0, 0, 0 };
    CHECK(egui_datepicker_nav_rect(&ctx, dp, false, &nav_prev));
    CHECK(egui_datepicker_nav_rect(&ctx, dp, true, &nav_next));
    /* Click next month: 2024-12 -> 2025-01 */
    egui_input_pointer_move(&ctx, (int16_t)((nav_next.x1 + nav_next.x2) / 2),
                            (int16_t)((nav_next.y1 + nav_next.y2) / 2));
    egui_input_touch(&ctx, (int16_t)((nav_next.x1 + nav_next.x2) / 2),
                     (int16_t)((nav_next.y1 + nav_next.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((nav_next.x1 + nav_next.x2) / 2),
                     (int16_t)((nav_next.y1 + nav_next.y2) / 2), false);
    CHECK(egui_datepicker_get_view(&ctx, dp, &vy, &vm) && vy == 2025 && vm == 1);

    /* Click day 10 in 2025-01 */
    CHECK(egui_datepicker_day_rect(&ctx, dp, 10u, &day_r));
    egui_input_pointer_move(&ctx, (int16_t)((day_r.x1 + day_r.x2) / 2),
                            (int16_t)((day_r.y1 + day_r.y2) / 2));
    egui_input_touch(&ctx, (int16_t)((day_r.x1 + day_r.x2) / 2),
                     (int16_t)((day_r.y1 + day_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((day_r.x1 + day_r.x2) / 2),
                     (int16_t)((day_r.y1 + day_r.y2) / 2), false);
    int16_t sy = 0; uint8_t sm = 0, sd = 0;
    CHECK(egui_datepicker_get_date(&ctx, dp, &sy, &sm, &sd) && sy == 2025 && sm == 1 && sd == 10);

    /* Navigate back twice to Nov 2024 and try out-of-bounds day 1 (< Nov 5) */
    egui_input_touch(&ctx, (int16_t)((nav_prev.x1 + nav_prev.x2) / 2),
                     (int16_t)((nav_prev.y1 + nav_prev.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((nav_prev.x1 + nav_prev.x2) / 2),
                     (int16_t)((nav_prev.y1 + nav_prev.y2) / 2), false);
    egui_input_touch(&ctx, (int16_t)((nav_prev.x1 + nav_prev.x2) / 2),
                     (int16_t)((nav_prev.y1 + nav_prev.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((nav_prev.x1 + nav_prev.x2) / 2),
                     (int16_t)((nav_prev.y1 + nav_prev.y2) / 2), false);
    CHECK(egui_datepicker_day_rect(&ctx, dp, 1u, &day_r));
    egui_input_touch(&ctx, (int16_t)((day_r.x1 + day_r.x2) / 2),
                     (int16_t)((day_r.y1 + day_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((day_r.x1 + day_r.x2) / 2),
                     (int16_t)((day_r.y1 + day_r.y2) / 2), false);
    CHECK(egui_datepicker_get_date(&ctx, dp, &sy, &sm, &sd) && sy == 2025 && sm == 1 && sd == 10);

    /* Keyboard bounds & month wrap */
    ctx.focused_node = dp;
    egui_set_state(&ctx, dp, ST_FOCUSED, true);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_PAGE_UP, true);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
}

static void test_palette_combobox_nav_deep_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    static const char *const cb_items[10] = {
        "Apple", "Apricot", "Banana", "Blueberry", "Cherry",
        "Date", "Fig", "Grape", "Kiwi", "Mango"
    };
    char cb_buf[32] = "";
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0u);
    egui_set_size(&ctx, cb, 160, 26);
    egui_combobox_bind(&ctx, cb, cb_buf, (uint16_t)sizeof(cb_buf), "Fruit");
    egui_combobox_set_items(&ctx, cb, cb_items, 10u);
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_OPEN_ON_TYPE);

    GuiIdx chip = egui_add_node(&ctx, root, TAG_CHIP, 0u);
    egui_set_size(&ctx, chip, 90, 24);
    egui_set_text(&ctx, chip, "Tag");
    egui_chip_set_flags(&ctx, chip, EGUI_CHIP_CHECKABLE | EGUI_CHIP_CLOSABLE);

    static const char *const bc_items[3] = { "Home", "Src", "Core" };
    GuiIdx bc = egui_add_node(&ctx, root, TAG_BREADCRUMB, 0u);
    egui_set_size(&ctx, bc, 200, 24);
    egui_breadcrumb_set_items(&ctx, bc, bc_items, 3u);
    egui_breadcrumb_set_separator(&ctx, bc, " / ");

    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0u);
    egui_set_size(&ctx, pg, 280, 28);
    egui_pagination_set_total(&ctx, pg, 20u, 10u);

    egui_layout(&ctx);

    /* Combobox typing filter + popup scroll + pointer hover/click + strict revert */
    ctx.focused_node = cb;
    egui_set_state(&ctx, cb, ST_FOCUSED, true);
    egui_input_text(&ctx, "Ap");
    CHECK(egui_combobox_is_open(&ctx, cb));
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 3u); /* Apple, Apricot, Grape */
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 10u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_PAGE_UP, true);
    GuiRect pop_r = { 0, 0, 0, 0 };
    int16_t item_h = 0;
    uint16_t vis_cnt = 0u;
    if (egui_combobox_popup_rect(&ctx, cb, &pop_r, &item_h, &vis_cnt) && item_h > 0) {
        int16_t px = (int16_t)(pop_r.x1 + 12);
        int16_t py = (int16_t)(pop_r.y1 + item_h / 2 + 2);
        egui_input_pointer_move(&ctx, px, py);
        cap_clear(0u);
        egui_render_frame(&ctx, g_tile_ptrs);
        egui_input_touch(&ctx, px, py, true);
        egui_input_touch(&ctx, px, py, false);
    }
    CHECK(!egui_combobox_is_open(&ctx, cb));
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_STRICT);
    egui_combobox_set_text(&ctx, cb, "NotAnItem");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);

    /* Chip body toggle & close button click */
    GuiRect c_close = { 0, 0, 0, 0 };
    CHECK(egui_chip_close_rect(&ctx, chip, &c_close));
    int16_t body_x = (int16_t)(ctx.nodes[chip].x + 10);
    int16_t body_y = (int16_t)(ctx.nodes[chip].y + 10);
    egui_input_touch(&ctx, body_x, body_y, true);
    egui_input_touch(&ctx, body_x, body_y, false);
    CHECK(egui_chip_is_checked(&ctx, chip));
    egui_input_pointer_move(&ctx, (int16_t)((c_close.x1 + c_close.x2) / 2),
                            (int16_t)((c_close.y1 + c_close.y2) / 2));

    /* Breadcrumb item hover/click */
    GuiRect bc_r = { 0, 0, 0, 0 };
    if (egui_breadcrumb_item_rect(&ctx, bc, 1u, &bc_r)) {
        egui_input_pointer_move(&ctx, (int16_t)((bc_r.x1 + bc_r.x2) / 2),
                                (int16_t)((bc_r.y1 + bc_r.y2) / 2));
        egui_input_touch(&ctx, (int16_t)((bc_r.x1 + bc_r.x2) / 2),
                         (int16_t)((bc_r.y1 + bc_r.y2) / 2), true);
        egui_input_touch(&ctx, (int16_t)((bc_r.x1 + bc_r.x2) / 2),
                         (int16_t)((bc_r.y1 + bc_r.y2) / 2), false);
    }

    /* Pagination prev/next click & render with ellipses */
    GuiRect pg_next = { 0, 0, 0, 0 };
    if (egui_pagination_btn_rect(&ctx, pg, -2, &pg_next)) {
        egui_input_touch(&ctx, (int16_t)((pg_next.x1 + pg_next.x2) / 2),
                         (int16_t)((pg_next.y1 + pg_next.y2) / 2), true);
        egui_input_touch(&ctx, (int16_t)((pg_next.x1 + pg_next.x2) / 2),
                         (int16_t)((pg_next.y1 + pg_next.y2) / 2), false);
        CHECK(egui_pagination_get_page(&ctx, pg) == 11u);
    }
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Command palette 12 items: filter, page scroll, pointer hover, no-match render */
    static const GuiCmdItem cmds[12] = {
        { "Open File", "Ctrl+O", "open", 1u },
        { "Save File", "Ctrl+S", "save", 2u },
        { "Save All", "Ctrl+Shift+S", "save", 3u },
        { "Close Tab", "Ctrl+W", "close", 4u },
        { "Find Symbol", "Ctrl+T", "find", 5u },
        { "Format Doc", "Shift+Alt+F", "fmt", 6u },
        { "Git Diff", "Alt+D", "git", 7u },
        { "Git Status", "Alt+S", "git", 8u },
        { "Run Build", "F7", "build", 9u },
        { "Run Tests", "F8", "test", 10u },
        { "Toggle Theme", "Alt+T", "theme", 11u },
        { "Quit App", "Ctrl+Q", "quit", 12u },
    };
    egui_cmdpalette_open(&ctx, cmds, 12u, "Type command...", NULL, NULL);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    egui_input_text(&ctx, "zzzz_nomatch");
    CHECK(egui_cmdpalette_match_count(&ctx) == 0u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_cmdpalette_set_query(&ctx, "git");
    CHECK(egui_cmdpalette_match_count(&ctx) == 2u);
    GuiRect cmd_it = { 0, 0, 0, 0 };
    if (egui_cmdpalette_item_rect(&ctx, 1u, &cmd_it)) {
        egui_input_pointer_move(&ctx, (int16_t)((cmd_it.x1 + cmd_it.x2) / 2),
                                (int16_t)((cmd_it.y1 + cmd_it.y2) / 2));
        egui_input_touch(&ctx, (int16_t)((cmd_it.x1 + cmd_it.x2) / 2),
                         (int16_t)((cmd_it.y1 + cmd_it.y2) / 2), true);
        egui_input_touch(&ctx, (int16_t)((cmd_it.x1 + cmd_it.x2) / 2),
                         (int16_t)((cmd_it.y1 + cmd_it.y2) / 2), false);
    }
    egui_cmdpalette_close(&ctx);
}

static void test_richtext_and_docview_blocks_deep_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* RichText covering all EGUI_RICH_* flags + selection APIs + hit-link */
    static const GuiRichSpan spans[] = {
        { "Bold ", EGUI_COL(255u, 0u, 0u), (uint8_t)(EGUI_RICH_BOLD | EGUI_RICH_HAS_COLOR), 0u },
        { "Under ", 0u, EGUI_RICH_UNDERLINE, 0u },
        { "Strike ", 0u, EGUI_RICH_STRIKE, 0u },
        { "Mono ", 0u, EGUI_RICH_MONO, 0u },
        { "code()", 0u, EGUI_RICH_CODE, 0u },
        { "Click", 0u, (uint8_t)(EGUI_RICH_LINK | EGUI_RICH_NEWLINE), 42u },
    };
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, 0u);
    egui_set_size(&ctx, rt, 220, 64);
    egui_richtext_set_flags(&ctx, rt, EGUI_RICHTEXT_SELECTABLE);
    CHECK(egui_richtext_get_flags(&ctx, rt) == EGUI_RICHTEXT_SELECTABLE);
    CHECK(egui_richtext_set_spans(&ctx, rt, spans, (uint16_t)(sizeof(spans) / sizeof(spans[0]))));

    /* DocView covering every GuiDocBlockKind + actions + roles + status badges */
    static const GuiDocAction acts[2] = {
        { "Approve", 1u, EGUI_DOC_ACT_PRIMARY, 0u },
        { "Skip",    2u, EGUI_DOC_ACT_DANGER,  1u },
    };
    static const char k_md[] =
        "# Title\n## Sub\n\n---\n\n> Nested quote\n\n- item 1\n1. step 1\n\n"
        "Paragraph **bold** `code` [ref](https://x.io)\n\n"
        "```c\nint f(void) { return 1; }\n```\n\n"
        "```diff\n@@ -1 +1 @@\n-a\n+b\n```\n\n"
        "| A | B |\n| :--- | ---: |\n| 1 | 2 |\n";
    static GuiDocBlock blocks[16];
    uint32_t bc = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), blocks, 13u);
    blocks[bc].kind = EGUI_DOC_TOOL_CALL;
    blocks[bc].id = 100u;
    blocks[bc].flags = EGUI_DOC_STATUS_OK;
    blocks[bc].title = "shell";
    blocks[bc].title_len = 5u;
    blocks[bc].text = "done";
    blocks[bc].text_len = 4u;
    blocks[bc].actions = acts;
    blocks[bc].action_count = 2u;
    bc++;

    blocks[bc].kind = EGUI_DOC_TOOL_CALL;
    blocks[bc].id = 101u;
    blocks[bc].flags = EGUI_DOC_STATUS_ERR;
    blocks[bc].title = "lint";
    blocks[bc].title_len = 4u;
    blocks[bc].text = "err";
    blocks[bc].text_len = 3u;
    bc++;

    blocks[bc].kind = EGUI_DOC_PARAGRAPH;
    blocks[bc].id = 102u;
    blocks[bc].flags = EGUI_DOC_ROLE_USER;
    blocks[bc].text = "User prompt bubble";
    blocks[bc].text_len = 18u;
    bc++;

    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 280, 150);
    CHECK(egui_docview_set_blocks(&ctx, dv, blocks, bc));

    egui_layout(&ctx);

    egui_richtext_set_selection(&ctx, rt, 0u, 10u);
    uint32_t rs = 0u, re = 0u;
    CHECK(egui_richtext_get_selection(&ctx, rt, &rs, &re) && re == 10u);
    char rt_copy[64] = "";
    CHECK(egui_richtext_copy_selection(&ctx, rt, rt_copy, (uint16_t)sizeof(rt_copy)) > 0u);
    egui_richtext_clear_selection(&ctx, rt);

    /* Render full RichText & scroll through DocView blocks */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_docview_scroll_to_bottom(&ctx, dv);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static int g_ms_done_hits;
static GuiIdx g_ms_target_node = EGUI_NULL_IDX;

static void ms_anim_step_remove(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)val;
    (void)user;
    if (node != EGUI_NULL_IDX) egui_remove_node(ctx, node);
}

static void ms_anim_done_count(GuiCtx *ctx, GuiIdx node, void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    g_ms_done_hits++;
}

static int g_ms_click_hits;
static void ms_click_remove_node(GuiIdx node, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    g_ms_click_hits++;
    if (ctx && node != EGUI_NULL_IDX) egui_remove_node(ctx, node);
}

static bool ms_dnd_cancel_on_move(GuiIdx src, GuiIdx tgt, GuiDndEvent ev,
                                  int16_t x, int16_t y, uint32_t pid,
                                  void *pptr, void *user)
{
    (void)src;
    (void)tgt;
    (void)x;
    (void)y;
    (void)pid;
    (void)pptr;
    GuiCtx *ctx = (GuiCtx *)user;
    if (ev == EGUI_DND_MOVE && ctx) {
        egui_dnd_cancel(ctx);
        return true;
    }
    return true;
}

static void test_memory_safety_hardening_mcu(void)
{
    /* 1. Rasterizer negative coordinate, stride <= 0, narrow-stride canary checks */
    GuiColor guard_buf[32];
    const GuiColor k_canary = (GuiColor)0xA55Au;
    for (int i = 0; i < 32; i++) guard_buf[i] = k_canary;
    GuiColor *work = &guard_buf[12]; /* 4x2 pixels at work[0..7], 12 before & 12 after */
    GuiRect small_tile = R(10, 20, 13, 21);
    GuiRect huge_clip = R(-100, -100, 500, 500);

    egui_hal_fill_rect(work, 0, R(0, 0, 3, 1), (GuiColor)0x1111u);
    egui_hal_fill_rect(work, -4, R(0, 0, 3, 1), (GuiColor)0x1111u);
    egui_hal_fill_rect(work, 4, R(-5, -2, 20, 5), (GuiColor)0x1111u);
    egui_hal_draw_hline(work, 0, 0, 3, 0, (GuiColor)0x2222u);
    egui_hal_draw_hline(work, 4, -4, 20, -1, (GuiColor)0x2222u);
    egui_hal_draw_hline(work, 4, -2, 10, 0, (GuiColor)0x2222u);
    for (int i = 0; i < 12; i++) CHECK(guard_buf[i] == k_canary);
    for (int i = 20; i < 32; i++) CHECK(guard_buf[i] == k_canary);

    /* 2. Vector & rounded rect extreme int16 coordinates (zero UBSan / OOB) */
    for (int i = 0; i < 32; i++) guard_buf[i] = k_canary;
    egui_draw_circle(work, 4, &small_tile, &huge_clip, 32760, 32760, 30000, (GuiColor)0x3333u, true);
    egui_draw_circle(work, 4, &small_tile, &huge_clip, -32760, -32760, 30000, (GuiColor)0x3333u, false);
    egui_draw_circle(work, 0, &small_tile, &huge_clip, 11, 20, 2, (GuiColor)0x3333u, true);
    egui_draw_line(work, 0, &small_tile, &huge_clip, 10, 20, 13, 21, 3u, (GuiColor)0x4444u);
    egui_draw_line(work, 4, &small_tile, &huge_clip, -32760, -32760, 32760, 32767, 4u, (GuiColor)0x4444u);
    egui_paint_icon(work, 0, &small_tile, &huge_clip, R(0, 0, 20, 20), EGUI_ICON_CHECK, (GuiColor)0x5555u);
    egui_paint_icon(work, 4, &small_tile, &huge_clip, R(32750, 32750, 32767, 32767),
                    EGUI_ICON_CLOSE, (GuiColor)0x5555u);
    egui_draw_rrect(work, 0, &small_tile, &huge_clip, R(0, 0, 20, 20), 6u, (GuiColor)0x6666u);
    egui_draw_rrect(work, 4, &small_tile, &huge_clip, R(-10000, -10000, 25000, 25000), 255u, (GuiColor)0x6666u);
    egui_draw_rrect_border(work, 4, &small_tile, &huge_clip, R(-10000, -10000, 25000, 25000),
                           255u, 4u, (GuiColor)0x7777u);
    static const uint16_t img_px[4] = { 0x1111u, 0x2222u, 0x3333u, 0x4444u };
    GuiImage tiny_img = { 2u, 2u, EGUI_IMG_RGB565, 0u, img_px };
    egui_draw_image(work, 0, &small_tile, &huge_clip, 10, 20, &tiny_img, (GuiColor)0u);
    egui_draw_image(work, 4, &small_tile, &huge_clip, 32767, 32767, &tiny_img, (GuiColor)0u);
    for (int i = 0; i < 12; i++) CHECK(guard_buf[i] == k_canary);
    for (int i = 20; i < 32; i++) CHECK(guard_buf[i] == k_canary);

    /* 3. NULL tile buffers / flush_cb & anim/key/DnD callback re-entrancy */
    GuiCtx ctx;
    GuiHal hal = cap_hal();
    hal.flush_cb = NULL;
    egui_init(&ctx, hal, &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_render_frame(NULL, NULL);
    egui_render_rect(&ctx, R(0, 0, 15, 7), g_tile_ptrs);
    ctx.hal.flush_cb = cap_flush;
    egui_render_rect(&ctx, R(0, 0, 15, 7), NULL);
    GuiColor *half_null[2] = { g_tile_ptrs[0], NULL };
    egui_render_rect(&ctx, R(0, 0, 15, 7), half_null);

    /* on_step frees node -> on_done must NOT run for dead node */
    g_ms_done_hits = 0;
    GuiIdx a1 = egui_add_node(&ctx, root, TAG_BOX, 0u);
    CHECK(egui_anim_start(&ctx, a1, 1u, 0, 10, 0u, EGUI_EASE_LINEAR,
                          ms_anim_step_remove, ms_anim_done_count));
    CHECK((ctx.nodes[a1].reserved & EGUI_NODE_FREE) != 0u);
    CHECK(g_ms_done_hits == 0);

    GuiIdx a2 = egui_add_node(&ctx, root, TAG_BOX, 0u);
    CHECK(egui_anim_start(&ctx, a2, 2u, 0, 10, 50u, EGUI_EASE_LINEAR,
                          ms_anim_step_remove, ms_anim_done_count));
    egui_tick(&ctx, 100u);
    CHECK((ctx.nodes[a2].reserved & EGUI_NODE_FREE) != 0u);
    CHECK(g_ms_done_hits == 0);

    /* Unbound EGUI_NULL_IDX animation still invokes on_done */
    CHECK(egui_anim_start(&ctx, EGUI_NULL_IDX, 3u, 0, 10, 20u, EGUI_EASE_LINEAR,
                          ms_anim_step_remove, ms_anim_done_count));
    egui_tick(&ctx, 30u);
    CHECK(g_ms_done_hits == 1);

    /* Key activation self-removal safety */
    g_ms_click_hits = 0;
    g_ms_target_node = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_user_data(&ctx, &ctx);
    egui_set_on_click(&ctx, g_ms_target_node, ms_click_remove_node);
    egui_layout(&ctx);
    ctx.focused_node = g_ms_target_node;
    egui_set_state(&ctx, g_ms_target_node, ST_FOCUSED, true);
    egui_input_key(&ctx, EGUI_KEY_SPACE, true);
    egui_input_key(&ctx, EGUI_KEY_SPACE, false);
    CHECK(g_ms_click_hits == 1 && (ctx.nodes[g_ms_target_node].reserved & EGUI_NODE_FREE) != 0u);

    /* DnD on_dnd cancelling active DnD during move does not leave accepted=true */
    GuiIdx dsrc = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_layout(&ctx);
    egui_dnd_set_handler(&ctx, ms_dnd_cancel_on_move);
    CHECK(egui_dnd_begin(&ctx, dsrc, 99u, NULL, "drag", true));
    CHECK(!egui_dnd_is_active(&ctx));
    CHECK(egui_dnd_begin(&ctx, dsrc, 100u, NULL, "drag2", false));
    ctx.dnd.pending = false;
    ctx.dnd.active = true;
    egui_input_pointer_move(&ctx, 10, 10);
    CHECK(!egui_dnd_is_active(&ctx) && !ctx.dnd.accepted);
}

void run_mcu_coverage_tests(void)
{
    test_init_poison_and_core_helpers_mcu();
    test_vector_and_font_public_api_mcu();
    test_pointer_and_dnd_reentrancy_mcu();
    test_widget_api_gaps_and_regressions_mcu();
    test_async_queue_regressions_mcu();
    test_pointer_move_overlays_and_cursors_mcu();
    test_style_all_props_and_datepicker_deep_mcu();
    test_palette_combobox_nav_deep_mcu();
    test_richtext_and_docview_blocks_deep_mcu();
    test_memory_safety_hardening_mcu();
}
