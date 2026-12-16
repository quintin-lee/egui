#include "test_desktop_common.h"
#include "font_ui.h"
#include "pc_style_light.h"

static void dt_kb_tap(GuiCtx *ctx, GuiIdx kb, uint8_t row, uint8_t col)
{
    GuiRect kr;
    CHECK(egui_keyboard_key_rect(ctx, kb, row, col, &kr));
    int16_t cx = (int16_t)((kr.x1 + kr.x2) / 2);
    int16_t cy = (int16_t)((kr.y1 + kr.y2) / 2);
    egui_input_touch(ctx, cx, cy, true);
    egui_input_touch(ctx, cx, cy, false);
}

static void test_keyboard_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 280, 32);
    char in_buf[64] = "";
    CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "Search"));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 280, 64);
    char ta_buf[64] = "";
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "Body"));

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0);
    egui_set_size(&ctx, kb, 420, 180);
    CHECK(egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, inp));
    egui_layout(&ctx);

    GuiRect k0;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 0u, 0u, &k0));
    egui_input_pointer_move(&ctx, (int16_t)(k0.x1 + 4), (int16_t)(k0.y1 + 4));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Tab traversal skips virtual keyboard */
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == inp);
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == ta);
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == inp);

    /* Disable auto-lower so Shift stays uppercase */
    egui_keyboard_set_flags(&ctx, kb, 0u);
    dt_kb_tap(&ctx, kb, 2u, 0u); /* SH -> UPPER */
    dt_kb_tap(&ctx, kb, 0u, 0u); /* Q */
    dt_kb_tap(&ctx, kb, 0u, 1u); /* W */
    CHECK(strcmp(in_buf, "QW") == 0);
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_UPPER);

    /* Switch target to textarea and type digits from numpad */
    egui_keyboard_set_target(&ctx, kb, ta);
    egui_keyboard_set_mode(&ctx, kb, EGUI_KB_NUMPAD);
    dt_kb_tap(&ctx, kb, 2u, 0u); /* 1 */
    dt_kb_tap(&ctx, kb, 3u, 1u); /* 0 */
    CHECK(strcmp(ta_buf, "10") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(k0.x1 + 3, k0.y1 + 3) != 0u);
}

static void test_roller_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    static const char *const k_hours[] = { "00", "01", "02", "03", "04", "05" };
    GuiIdx rl = egui_add_node(&ctx, root, TAG_ROLLER, 0);
    CHECK(egui_roller_set_options(&ctx, rl, k_hours, 6u, 2u));
    egui_layout(&ctx);

    GuiRect rc;
    CHECK(egui_roller_row_rect(&ctx, rl, 0, &rc));
    int16_t mx = (int16_t)((rc.x1 + rc.x2) / 2);
    int16_t my = (int16_t)((rc.y1 + rc.y2) / 2);
    egui_input_pointer_move(&ctx, mx, my);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Mouse wheel forward & backward */
    egui_input_wheel(&ctx, mx, my, 0, 12);
    CHECK(egui_roller_get_selected(&ctx, rl) == 3u);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    CHECK(egui_roller_get_selected(&ctx, rl) == 1u);

    /* Infinite wrap + drag outside release finishes cleanly */
    egui_roller_set_flags(&ctx, rl, EGUI_ROLLER_INFINITE);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    CHECK(egui_roller_get_selected(&ctx, rl) == 5u);

    int16_t rh = (int16_t)(rc.y2 - rc.y1 + 1);
    egui_input_touch(&ctx, mx, my, true);
    egui_input_touch(&ctx, mx, (int16_t)(my - rh - 2), true);
    egui_input_touch(&ctx, 1, 1, false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 0u);
    (void)egui_tick(&ctx, 200u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(rc.x1 + 6, rc.y1 + 4) == 0xFFEFF6FFu);
}

static int g_dt_pv_btn;

static void on_dt_pv_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_dt_pv_btn++;
}

static void test_pageview_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx pv = egui_add_node(&ctx, root, TAG_PAGEVIEW, 0);
    egui_set_size(&ctx, pv, 300, 180);
    CHECK(egui_pageview_configure(&ctx, pv, EGUI_PAGEVIEW_INDICATORS));

    GuiIdx p0 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx b0 = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, b0, 120, 32);
    egui_set_text(&ctx, b0, "Next");
    g_dt_pv_btn = 0;
    egui_set_on_click(&ctx, b0, on_dt_pv_btn);

    GuiIdx p1 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx l1 = egui_add_node(&ctx, p1, TAG_LABEL, 0);
    egui_set_text(&ctx, l1, "Slide B");

    GuiIdx p2 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx l2 = egui_add_node(&ctx, p2, TAG_LABEL, 0);
    egui_set_text(&ctx, l2, "Slide C");

    egui_layout(&ctx);
    CHECK(egui_pageview_get_count(&ctx, pv) == 3u);

    /* Hovering indicator area yields pointer cursor */
    GuiRect d2;
    CHECK(egui_pageview_dot_rect(&ctx, pv, 2u, &d2));
    egui_input_pointer_move(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                            (int16_t)((d2.y1 + d2.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Tap button then swipe to page 1 */
    int16_t bx = (int16_t)(ctx.nodes[b0].x + 24);
    int16_t by = (int16_t)(ctx.nodes[b0].y + 12);
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, bx, by, false);
    CHECK(g_dt_pv_btn == 1);

    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 100), by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 100), by, false);
    CHECK(g_dt_pv_btn == 1);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);
    (void)egui_tick(&ctx, 200u);

    /* NO_SWIPE prevents swipe drag while dot click & keys still work */
    egui_pageview_set_flags(&ctx, pv, EGUI_PAGEVIEW_INDICATORS | EGUI_PAGEVIEW_NO_SWIPE);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[pv].x + 150), (int16_t)(ctx.nodes[pv].y + 60), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[pv].x + 20), (int16_t)(ctx.nodes[pv].y + 60), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[pv].x + 20), (int16_t)(ctx.nodes[pv].y + 60), false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);

    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                     (int16_t)((d2.y1 + d2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                     (int16_t)((d2.y1 + d2.y2) / 2), false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 2u);
    (void)egui_tick(&ctx, 200u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at((int16_t)((d2.x1 + d2.x2) / 2), (int16_t)((d2.y1 + d2.y2) / 2)) == 0xFF2563EBu);
}

static void test_arc_led_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx arc = egui_add_node(&ctx, root, TAG_ARC, 0);
    egui_set_size(&ctx, arc, 96, 96);
    CHECK(egui_arc_configure(&ctx, arc, 0, 100, 30, 5));

    GuiIdx led = egui_add_node(&ctx, root, TAG_LED, 0);
    egui_set_size(&ctx, led, 32, 14); /* pill aspect ratio */
    CHECK(egui_led_configure(&ctx, led, 0xFFEF4444u, true, 255u));

    egui_layout(&ctx);

    int16_t cx = 0, cy = 0, rad = 0;
    CHECK(egui_arc_geometry(&ctx, arc, &cx, &cy, &rad, (int16_t *)0, (int16_t *)0));
    egui_input_pointer_move(&ctx, cx, cy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Mouse wheel adjusts arc value by step */
    egui_input_wheel(&ctx, cx, cy, 0, -12);
    CHECK(egui_arc_get_value(&ctx, arc) == 35);
    egui_input_wheel(&ctx, cx, cy, 0, 12);
    CHECK(egui_arc_get_value(&ctx, arc) == 30);

    /* Readonly switches cursor back to default & ignores wheel */
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_READONLY | EGUI_ARC_SHOW_VALUE);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_input_wheel(&ctx, cx, cy, 0, -12);
    CHECK(egui_arc_get_value(&ctx, arc) == 30);

    /* Blinking pill LED renders and cycles across egui_tick */
    egui_led_set_blink(&ctx, led, 160u);
    CHECK(egui_tick(&ctx, 10u));
    int16_t lx = (int16_t)(ctx.nodes[led].x + ctx.nodes[led].w / 2);
    int16_t ly = (int16_t)(ctx.nodes[led].y + ctx.nodes[led].h / 2);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_lit = px_at(lx, ly);

    CHECK(egui_tick(&ctx, 80u));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_dark = px_at(lx, ly);
    CHECK(c_lit != c_dark);
}

static int g_desk_chart_sel;
static void on_desk_chart_sel(GuiIdx node, uint16_t pt, void *user)
{
    (void)node;
    (void)user;
    g_desk_chart_sel = (int)pt;
}

static void test_chart_desktop(void)
{
    static const int16_t s0[4] = { -20, 30, 10, 60 };
    static const int16_t s1[4] = { 15, 45, 25, 50 };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx ch = egui_add_node(&ctx, root, TAG_CHART, CLS_CARD);
    egui_set_size(&ctx, ch, 320, 180);
    CHECK(egui_chart_configure(&ctx, ch, EGUI_CHART_AREA, 0, 0,
                               EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_POINTS |
                               EGUI_CHART_SHOW_AXES | EGUI_CHART_AUTO_RANGE));
    CHECK(egui_chart_set_series(&ctx, ch, 0u, s0, 4u, 0xFF2563EBu));
    CHECK(egui_chart_set_series(&ctx, ch, 1u, s1, 4u, 0xFF16A34Au));
    g_desk_chart_sel = -1;
    egui_chart_set_on_select(&ctx, ch, on_desk_chart_sel);
    egui_layout(&ctx);

    GuiRect plot;
    int16_t emin = 0, emax = 0;
    CHECK(egui_chart_plot_rect(&ctx, ch, &plot, &emin, &emax));
    CHECK(emin == -20 && emax == 60);

    int16_t px2 = 0, py2 = 0;
    CHECK(egui_chart_point_pos(&ctx, ch, 0u, 2u, &px2, &py2));
    egui_input_pointer_move(&ctx, px2, py2);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_touch(&ctx, px2, py2, true);
    egui_input_touch(&ctx, px2, py2, false);
    CHECK(g_desk_chart_sel == 2 && egui_chart_get_selected(&ctx, ch) == 2);

    egui_chart_clear_series(&ctx, ch, 1u);
    egui_chart_set_type(&ctx, ch, EGUI_CHART_BAR);
    egui_chart_set_range(&ctx, ch, -30, 80);
    egui_chart_set_flags(&ctx, ch, EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES);
    CHECK(egui_chart_plot_rect(&ctx, ch, &plot, &emin, &emax));
    CHECK(emin == -30 && emax == 80);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static void test_gauge_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx g = egui_add_node(&ctx, root, TAG_GAUGE, CLS_CARD);
    egui_set_size(&ctx, g, 160, 160);
    CHECK(egui_gauge_configure(&ctx, g, 0, 120, 30));
    egui_gauge_set_angles(&ctx, g, 150, 240);
    egui_gauge_set_unit(&ctx, g, "km/h");
    egui_gauge_set_needle_color(&ctx, g, 0xFFDC2626u);
    CHECK(egui_gauge_set_zone(&ctx, g, 0u, 80, 120, 0xFFEF4444u));
    egui_layout(&ctx);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    int16_t cx = 0, cy = 0, rad = 0, tx = 0, ty = 0;
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx, &ty));
    CHECK(px_at(tx, ty) == 0xFFDC2626u);

    egui_gauge_clear_zones(&ctx, g);
    egui_gauge_set_flags(&ctx, g, EGUI_GAUGE_SHOW_TICKS);
    CHECK(egui_gauge_get_flags(&ctx, g) == EGUI_GAUGE_SHOW_TICKS);
    CHECK(egui_gauge_animate_to(&ctx, g, 90, 100u, EGUI_EASE_LINEAR));
    egui_tick(&ctx, 100u);
    CHECK(egui_gauge_get_value(&ctx, g) == 90);
    CHECK(!egui_tick(&ctx, 20u));
}

static void test_combobox_desktop(void)
{
    static const char *const langs[9] = {
        "C11", "C++20", "Rust", "Python", "Zig", "Go", "TypeScript", "Java", "Kotlin"
    };
    char buf[32] = "";

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, CLS_CARD);
    egui_set_size(&ctx, cb, 220, 32);
    CHECK(egui_combobox_bind(&ctx, cb, buf, (uint16_t)sizeof(buf), "Language..."));
    CHECK(egui_combobox_set_items(&ctx, cb, langs, 9u));
    egui_layout(&ctx);

    /* Cursor differs over text area vs arrow area */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[cb].x + 15),
                            (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[cb].x + ctx.nodes[cb].w - 8),
                            (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Focus, IME rect, open popup & scroll via wheel */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == cb);
    GuiRect ime_r;
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    egui_combobox_open(&ctx, cb);
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    CHECK(egui_combobox_popup_rect(&ctx, cb, &pr, &ih, &vis));
    CHECK(vis == 6u);
    egui_input_wheel(&ctx, (int16_t)((pr.x1 + pr.x2) / 2), (int16_t)((pr.y1 + pr.y2) / 2), 0, 2);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Keyboard filter + DOWN + ENTER selects matching item */
    egui_input_text(&ctx, "py");
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 1u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(egui_combobox_get_selected(&ctx, cb) == 3);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "Python") == 0);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* Strict mode snaps unknown text back on Enter */
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_STRICT | EGUI_COMBO_OPEN_ON_TYPE);
    egui_combobox_set_text(&ctx, cb, "zzzzz");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "Python") == 0);
}

static void test_pickers_desktop(void)
{
    static const GuiColor k_sw[4] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFFFFu };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx sl = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    egui_set_size(&ctx, sl, 240, 28);
    CHECK(egui_set_range(&ctx, sl, 0, 100, 10, 5));
    CHECK(egui_slider_set_dual(&ctx, sl, 30, 70));

    GuiIdx dp = egui_add_node(&ctx, root, TAG_DATEPICKER, CLS_CARD);
    egui_set_size(&ctx, dp, 240, 210);
    CHECK(egui_datepicker_configure(&ctx, dp, 2025, 12, 15));

    GuiIdx cp = egui_add_node(&ctx, root, TAG_COLORPICKER, CLS_CARD);
    egui_set_size(&ctx, cp, 220, 200);
    CHECK(egui_colorpicker_configure(&ctx, cp, 0xFF2563EBu,
                                     EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW));
    egui_colorpicker_set_swatches(&ctx, cp, k_sw, 4u);
    egui_layout(&ctx);

    /* Dual slider wheel adjusts active thumb */
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[sl].x + 20),
                     (int16_t)(ctx.nodes[sl].y + ctx.nodes[sl].h / 2), 0, -2);
    int16_t lo = 0, hi = 0;
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi) && lo == 35 && hi == 70);

    /* DatePicker hover + next month rollover Dec 2025 -> Jan 2026 */
    GuiRect nxt_r;
    CHECK(egui_datepicker_nav_rect(&ctx, dp, true, &nxt_r));
    int16_t nx = (int16_t)((nxt_r.x1 + nxt_r.x2) / 2);
    int16_t ny = (int16_t)((nxt_r.y1 + nxt_r.y2) / 2);
    egui_input_pointer_move(&ctx, nx, ny);
    egui_input_touch(&ctx, nx, ny, true);
    egui_input_touch(&ctx, nx, ny, false);
    int16_t vy = 0;
    uint8_t vm = 0u;
    CHECK(egui_datepicker_get_view(&ctx, dp, &vy, &vm) && vy == 2026 && vm == 1);

    /* ColorPicker focus + keyboard hue stepping + custom swatch render */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cp].x + 20), (int16_t)(ctx.nodes[cp].y + 20), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cp].x + 20), (int16_t)(ctx.nodes[cp].y + 20), false);
    uint16_t h0 = 0u;
    CHECK(egui_colorpicker_get_hsv(&ctx, cp, &h0, (uint8_t *)0, (uint8_t *)0));
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    uint16_t h1 = 0u;
    CHECK(egui_colorpicker_get_hsv(&ctx, cp, &h1, (uint8_t *)0, (uint8_t *)0));
    CHECK(h1 == (uint16_t)((h0 + 15u) % 360u));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect sw2;
    CHECK(egui_colorpicker_swatch_rect(&ctx, cp, 1u, &sw2));
    CHECK(px_at((sw2.x1 + sw2.x2) / 2, (sw2.y1 + sw2.y2) / 2) == 0xFF00FF00u);
}

static int g_desk_pop_closes;
static int g_desk_drw_closes;

static void on_desk_pop_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_desk_pop_closes++;
}

static void on_desk_drw_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_desk_drw_closes++;
}

static void test_popover_drawer_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx anchor = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, anchor, "Trigger");
    egui_set_size(&ctx, anchor, 100, 32);

    GuiIdx pop = egui_add_node(&ctx, root, TAG_POPOVER, CLS_CARD);
    egui_set_size(&ctx, pop, 160, 72);
    GuiIdx lbl = egui_add_node(&ctx, pop, TAG_LABEL, 0);
    egui_set_text(&ctx, lbl, "Popover");

    GuiIdx drw = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    GuiIdx dbtn = egui_add_node(&ctx, drw, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, dbtn, "Close");
    egui_set_size(&ctx, dbtn, 90, 30);

    g_desk_pop_closes = 0;
    g_desk_drw_closes = 0;
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_RIGHT, 220, true, on_desk_drw_close);
    CHECK(egui_drawer_is_open(&ctx));
    GuiRect dr;
    CHECK(egui_drawer_rect(&ctx, &dr));
    CHECK(dr.x1 == 260 && dr.x2 == 479 && dr.y2 == 319);

    /* Open Popover on top of Drawer -> Escape closes Popover first, then Drawer */
    egui_popover_open(&ctx, pop, anchor, EGUI_POPOVER_RIGHT, on_desk_pop_close);
    egui_popover_set_arrow(&ctx, true);
    CHECK(egui_popover_is_open(&ctx));
    GuiRect pr;
    CHECK(egui_popover_rect(&ctx, &pr));
    CHECK(pr.x1 > ctx.nodes[anchor].x + ctx.nodes[anchor].w);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(dr.x1 + 10, 40) != 0u);
    CHECK(px_at(pr.x1 + 10, pr.y1 + 10) != 0u);

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(g_desk_pop_closes == 1);
    CHECK(egui_drawer_is_open(&ctx));

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(g_desk_drw_closes == 1);
}

static int g_desk_pg_cnt;
static uint16_t g_desk_pg_val;

static void on_desk_seg(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)idx;
    (void)user;
}

static void on_desk_pg(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    g_desk_pg_cnt++;
    g_desk_pg_val = page;
}

static void test_nav_widgets_desktop(void)
{
    static const char *const opts[3] = { "List", "Grid", "Kanban" };
    static const char *const crumbs[4] = { "Root", "Projects", "egui", "Widgets" };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    GuiIdx seg = egui_add_node(&ctx, root, TAG_SEGMENTED, 0);
    egui_set_size(&ctx, seg, 280, 34);
    CHECK(egui_segmented_set_options(&ctx, seg, opts, 3u, 1u));
    egui_segmented_set_on_change(&ctx, seg, on_desk_seg);

    GuiIdx chip = egui_add_node(&ctx, root, TAG_CHIP, 0);
    egui_set_text(&ctx, chip, "C11");
    egui_set_size(&ctx, chip, 110, 30);
    egui_chip_set_flags(&ctx, chip, EGUI_CHIP_CHECKABLE | EGUI_CHIP_CLOSABLE);
    egui_chip_set_checked(&ctx, chip, true);

    GuiIdx bc = egui_add_node(&ctx, root, TAG_BREADCRUMB, 0);
    egui_set_size(&ctx, bc, 320, 28);
    CHECK(egui_breadcrumb_set_items(&ctx, bc, crumbs, 4u));

    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0);
    egui_set_size(&ctx, pg, 340, 34);
    CHECK(egui_pagination_set_total(&ctx, pg, 20u, 10u));
    g_desk_pg_cnt = 0;
    egui_pagination_set_on_change(&ctx, pg, on_desk_pg);

    egui_layout(&ctx);

    GuiRect sr0, pg_n;
    CHECK(egui_segmented_item_rect(&ctx, seg, 0u, &sr0));
    egui_input_pointer_move(&ctx, (int16_t)((sr0.x1 + sr0.x2) / 2),
                            (int16_t)((sr0.y1 + sr0.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    CHECK(egui_pagination_btn_rect(&ctx, pg, 10, &pg_n));
    CHECK(egui_pagination_btn_rect(&ctx, pg, 11, &pg_n));
    CHECK(!egui_pagination_btn_rect(&ctx, pg, 6, &pg_n));

    CHECK(egui_pagination_btn_rect(&ctx, pg, -2, &pg_n));
    egui_input_touch(&ctx, (int16_t)((pg_n.x1 + pg_n.x2) / 2), (int16_t)((pg_n.y1 + pg_n.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((pg_n.x1 + pg_n.x2) / 2), (int16_t)((pg_n.y1 + pg_n.y2) / 2),
                     false);
    CHECK(egui_pagination_get_page(&ctx, pg) == 11u && g_desk_pg_cnt == 1 && g_desk_pg_val == 11u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect sr1;
    CHECK(egui_segmented_item_rect(&ctx, seg, 1u, &sr1));
    CHECK(px_at(sr1.x1 + 4, sr1.y1 + 4) == 0xFF2563EBu);
}

static int g_desk_gv_sel_cnt;
static uint32_t g_desk_gv_sel_idx;

static void on_desk_gv_sel(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)user;
    g_desk_gv_sel_cnt++;
    g_desk_gv_sel_idx = idx;
}

static void on_desk_gv_act(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)idx;
    (void)user;
}

static bool on_desk_gv_draw(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                            const GuiRect *tile, const GuiRect *clip, GuiColor *buf,
                            int16_t stride, bool selected, bool hovered, void *user)
{
    (void)ctx;
    (void)node;
    (void)hovered;
    (void)user;
    if (item_idx != 1u) return false;
    GuiColor c = selected ? 0xFF10B981u : 0xFF38BDF8u;
    egui_draw_rrect(buf, stride, tile, clip, cell_rect, 6u, c);
    return true;
}

static void test_gridview_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx gv = egui_add_node(&ctx, root, TAG_GRIDVIEW, 0);
    egui_set_size(&ctx, gv, 320, 220);
    CHECK(egui_gridview_set_model(&ctx, gv, 120u, NULL));
    egui_gridview_set_cell_size(&ctx, gv, 80, 64, 8);
    egui_gridview_set_cols(&ctx, gv, 3u);
    egui_gridview_set_draw_cell(&ctx, gv, on_desk_gv_draw);
    g_desk_gv_sel_cnt = 0;
    egui_gridview_set_on_select(&ctx, gv, on_desk_gv_sel);
    egui_gridview_set_on_activate(&ctx, gv, on_desk_gv_act);
    egui_layout(&ctx);

    CHECK(egui_gridview_effective_cols(&ctx, gv) == 3u);
    GuiRect r1, sb_tr, sb_th;
    CHECK(egui_gridview_item_rect(&ctx, gv, 1u, &r1));
    CHECK(egui_scrollbar_rects(&ctx, gv, &sb_tr, &sb_th, NULL));

    egui_input_pointer_move(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_wheel(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), 0, 80);
    CHECK(egui_gridview_get_scroll(&ctx, gv) == 80);
    egui_input_wheel(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), 0, -80);
    CHECK(egui_gridview_get_scroll(&ctx, gv) == 0);

    egui_input_touch(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), false);
    CHECK(g_desk_gv_sel_cnt == 1 && g_desk_gv_sel_idx == 1u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_gridview_item_rect(&ctx, gv, 1u, &r1));
    CHECK(px_at(r1.x1 + 6, r1.y1 + 6) == 0xFF10B981u);

    /* Scrollbar drag scrolls grid cleanly */
    int16_t sbx = (int16_t)((sb_th.x1 + sb_th.x2) / 2);
    int16_t sby = (int16_t)((sb_th.y1 + sb_th.y2) / 2);
    egui_input_touch(&ctx, sbx, sby, true);
    egui_input_touch(&ctx, sbx, (int16_t)(sby + 50), true);
    egui_input_touch(&ctx, sbx, (int16_t)(sby + 50), false);
    CHECK(egui_gridview_get_scroll(&ctx, gv) > 0);
}

int g_desk_rt_links;
uint16_t g_desk_rt_link_id;
static int g_desk_mb_cnt;
static uint8_t g_desk_mb_btn;

void on_desk_rt_link(GuiIdx node, uint16_t link_id, void *user)
{
    (void)node;
    (void)user;
    g_desk_rt_links++;
    g_desk_rt_link_id = link_id;
}

static void on_desk_mb_res(uint8_t button, void *user)
{
    (void)user;
    g_desk_mb_cnt++;
    g_desk_mb_btn = button;
}

static bool mock_desk_fd(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap,
                         void *user)
{
    (void)user;
    if (!opts || opts->mode != EGUI_FILE_SAVE || out_cap < 16u) return false;
    static const char k_path[] = "/tmp/out.txt";
    for (uint16_t i = 0u; i < (uint16_t)sizeof(k_path); i++) out_path[i] = k_path[i];
    return true;
}

static void test_richtext_dialogs_desktop(void)
{
    static const GuiRichSpan k_spans[4] = {
        { "Open ", 0u, 0u, 0u },
        { "Guide", 0u, EGUI_RICH_LINK | EGUI_RICH_BOLD, 11u },
        { " or ", 0u, 0u, 0u },
        { "Changelog", 0xFFDC2626u, EGUI_RICH_LINK | EGUI_RICH_HAS_COLOR | EGUI_RICH_NEWLINE, 22u }
    };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 260, 80);
    CHECK(egui_richtext_set_spans(&ctx, rt, k_spans, 4u));
    g_desk_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_desk_rt_link);
    egui_layout(&ctx);

    /* Find plain coordinate and link 22 coordinate -> verify cursor switching & click */
    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 22) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[rt].x + 6), (int16_t)(ctx.nodes[rt].y + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_input_pointer_move(&ctx, lx, ly);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_desk_rt_links == 1 && g_desk_rt_link_id == 22u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(lx, ly) != 0u);

    /* MessageBox hover + click + Escape + FileDialog hook */
    g_desk_mb_cnt = 0;
    egui_msgbox_open(&ctx, "Save", "Save changes?", EGUI_MSGBOX_YES | EGUI_MSGBOX_NO, on_desk_mb_res);
    CHECK(egui_msgbox_is_open(&ctx));
    GuiRect no_r;
    CHECK(egui_msgbox_button_rect(&ctx, EGUI_MSGBOX_NO, &no_r));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at((no_r.x1 + no_r.x2) / 2, (no_r.y1 + no_r.y2) / 2) != 0u);
    egui_input_pointer_move(&ctx, (int16_t)((no_r.x1 + no_r.x2) / 2), (int16_t)((no_r.y1 + no_r.y2) / 2));
    egui_input_touch(&ctx, (int16_t)((no_r.x1 + no_r.x2) / 2), (int16_t)((no_r.y1 + no_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((no_r.x1 + no_r.x2) / 2), (int16_t)((no_r.y1 + no_r.y2) / 2), false);
    CHECK(!egui_msgbox_is_open(&ctx) && g_desk_mb_cnt == 1 && g_desk_mb_btn == EGUI_MSGBOX_NO);

    GuiFileDialogOpts fdo = { EGUI_FILE_SAVE, "Save File", NULL, "*.txt" };
    char fbuf[64];
    CHECK(!egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    egui_set_file_dialog_handler(&ctx, mock_desk_fd, NULL);
    CHECK(egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    CHECK(strcmp(fbuf, "/tmp/out.txt") == 0);
}

static void test_chart_legend_labels_tooltip_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx ch = egui_add_node(&ctx, root, TAG_CHART, CLS_CARD);
    egui_set_size(&ctx, ch, 320, 200);

    static const int16_t s0[4] = { 10, 40, 25, 60 };
    static const int16_t s1[4] = { 20, 15, 50, 35 };
    static const char *const x_lbls[4] = { "Jan", "Feb", "Mar", "Apr" };

    CHECK(egui_chart_configure(&ctx, ch, EGUI_CHART_LINE, 0, 100,
                               EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES |
                               EGUI_CHART_AUTO_RANGE));
    CHECK(egui_chart_set_series(&ctx, ch, 0u, s0, 4u, EGUI_COL(0xEF, 0x44, 0x44)));
    CHECK(egui_chart_set_series(&ctx, ch, 1u, s1, 4u, EGUI_COL(0x16, 0xA3, 0x4A)));
    egui_layout(&ctx);

    GuiRect p_plain, p_full;
    int16_t emin = 0, emax = 0;
    CHECK(egui_chart_plot_rect(&ctx, ch, &p_plain, &emin, &emax));

    egui_chart_set_series_name(&ctx, ch, 0u, "CPU");
    egui_chart_set_series_name(&ctx, ch, 1u, "MEM");
    egui_chart_set_x_labels(&ctx, ch, x_lbls, 4u);
    egui_chart_set_flags(&ctx, ch,
                         EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES |
                         EGUI_CHART_AUTO_RANGE | EGUI_CHART_SHOW_LEGEND |
                         EGUI_CHART_SHOW_TOOLTIP);
    CHECK(egui_chart_plot_rect(&ctx, ch, &p_full, &emin, &emax));
    CHECK(p_full.y1 > p_plain.y1);
    CHECK(p_full.y2 < p_plain.y2);

    /* Hover bucket 1 to activate tooltip */
    int16_t bx = 0, by = 0;
    CHECK(egui_chart_point_pos(&ctx, ch, 0u, 1u, &bx, &by));
    egui_input_pointer_move(&ctx, bx, (int16_t)((p_full.y1 + p_full.y2) / 2));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Verify legend swatch pixel above plot */
    bool found_leg = false;
    for (int16_t y = ctx.nodes[ch].y; y < p_full.y1 && !found_leg; y++) {
        for (int16_t x = p_full.x1; x <= p_full.x2; x++) {
            if (px_at(x, y) == EGUI_COL(0xEF, 0x44, 0x44)) {
                found_leg = true;
                break;
            }
        }
    }
    CHECK(found_leg);

    /* Verify tooltip dark box rendered inside plot */
    bool found_tip = false;
    for (int16_t y = p_full.y1; y <= p_full.y2 && !found_tip; y++) {
        for (int16_t x = p_full.x1; x <= p_full.x2; x++) {
            if (px_at(x, y) == EGUI_COL(0x0F, 0x17, 0x2A)) {
                found_tip = true;
                break;
            }
        }
    }
    CHECK(found_tip);

    /* Verify non-bg X-axis label pixels painted below plot.y2 */
    GuiColor bg = px_at(p_full.x1 + 2, p_full.y2 + 4);
    (void)bg;
    bool found_xlbl = false;
    for (int16_t y = (int16_t)(p_full.y2 + 2); y < ctx.nodes[ch].y + ctx.nodes[ch].h && !found_xlbl; y++) {
        for (int16_t x = p_full.x1; x <= p_full.x2; x++) {
            GuiColor p = px_at(x, y);
            if (p != EGUI_COLOR_WHITE && p != EGUI_COL(0xF8, 0xFA, 0xFC) && p != 0u) {
                found_xlbl = true;
                break;
            }
        }
    }
    CHECK(found_xlbl);
}

void run_desktop_hmi_tests(void)
{
    test_keyboard_desktop();
    test_roller_desktop();
    test_pageview_desktop();
    test_arc_led_desktop();
    test_chart_desktop();
    test_chart_legend_labels_tooltip_desktop();
    test_gauge_desktop();
    test_combobox_desktop();
    test_pickers_desktop();
    test_popover_drawer_desktop();
    test_nav_widgets_desktop();
    test_gridview_desktop();
    test_richtext_dialogs_desktop();
}
