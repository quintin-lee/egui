#include "test_mcu_common.h"
#include "font_ui.h"
#include "ui_style.h"

static int g_mcu_kb_keys;
static int g_mcu_kb_submits;
static GuiIdx g_mcu_kb_last_target;

static void on_mcu_kb_key(GuiIdx node, const char *label, void *user)
{
    (void)node;
    (void)label;
    (void)user;
    g_mcu_kb_keys++;
}

static void on_mcu_kb_submit(GuiIdx node, GuiIdx target, void *user)
{
    (void)node;
    (void)user;
    g_mcu_kb_submits++;
    g_mcu_kb_last_target = target;
}

static void kb_tap_key(GuiCtx *ctx, GuiIdx kb, uint8_t row, uint8_t col)
{
    GuiRect kr;
    CHECK(egui_keyboard_key_rect(ctx, kb, row, col, &kr));
    int16_t cx = (int16_t)((kr.x1 + kr.x2) / 2);
    int16_t cy = (int16_t)((kr.y1 + kr.y2) / 2);
    egui_input_touch(ctx, cx, cy, true);
    egui_input_touch(ctx, cx, cy, false);
}

static void test_keyboard_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 200, 28);
    char in_buf[64] = "";
    CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "Type"));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 200, 44);
    char ta_buf[64] = "";
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "Notes"));

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0);
    egui_set_size(&ctx, kb, 260, 120);
    CHECK(egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, inp));
    g_mcu_kb_keys = 0;
    g_mcu_kb_submits = 0;
    g_mcu_kb_last_target = EGUI_NULL_IDX;
    egui_keyboard_set_callbacks(&ctx, kb, on_mcu_kb_key, on_mcu_kb_submit);
    egui_layout(&ctx);

    /* Tap Shift -> auto-lower after 'H', then 'i', Space, sym '123', '1', num 'NUM', '7', OK */
    kb_tap_key(&ctx, kb, 2u, 0u); /* SH -> UPPER */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_UPPER);
    kb_tap_key(&ctx, kb, 1u, 5u); /* 'H' -> auto back to LOWER */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_LOWER);
    kb_tap_key(&ctx, kb, 0u, 7u); /* 'i' */
    kb_tap_key(&ctx, kb, 3u, 1u); /* Space */
    kb_tap_key(&ctx, kb, 3u, 0u); /* 123 -> SYMBOLS */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_SYMBOLS);
    kb_tap_key(&ctx, kb, 0u, 0u); /* '1' */
    kb_tap_key(&ctx, kb, 2u, 0u); /* NUM -> NUMPAD */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_NUMPAD);
    kb_tap_key(&ctx, kb, 0u, 0u); /* '7' */
    kb_tap_key(&ctx, kb, 0u, 3u); /* '<-' deletes '7' */
    kb_tap_key(&ctx, kb, 3u, 3u); /* 'OK' submit */
    CHECK(strcmp(in_buf, "Hi 1") == 0);
    CHECK(g_mcu_kb_submits == 1 && g_mcu_kb_last_target == inp);
    CHECK(g_mcu_kb_keys == 10);

    /* Release outside keyboard cancels key press */
    kb_tap_key(&ctx, kb, 3u, 0u); /* ABC -> LOWER */
    GuiRect q_rect;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 0u, 0u, &q_rect));
    egui_input_touch(&ctx, (int16_t)((q_rect.x1 + q_rect.x2) / 2),
                     (int16_t)((q_rect.y1 + q_rect.y2) / 2), true);
    egui_input_touch(&ctx, 1, 1, false);
    CHECK(strcmp(in_buf, "Hi 1") == 0);

    /* Removing bound target clears target cleanly & fallback uses focused TAG_TEXTAREA */
    egui_remove_node(&ctx, inp);
    CHECK(egui_keyboard_get_target(&ctx, kb) == EGUI_NULL_IDX);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 10), (int16_t)(ctx.nodes[ta].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 10), (int16_t)(ctx.nodes[ta].y + 10), false);
    CHECK(ctx.focused_node == ta);
    kb_tap_key(&ctx, kb, 0u, 0u); /* 'q' */
    kb_tap_key(&ctx, kb, 3u, 3u); /* 'OK' -> ENTER inserts newline in textarea */
    kb_tap_key(&ctx, kb, 0u, 1u); /* 'w' */
    CHECK(strcmp(ta_buf, "q\nw") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect ok_rect;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 3u, 3u, &ok_rect));
    CHECK(px((int16_t)((ok_rect.x1 + ok_rect.x2) / 2), (int16_t)((ok_rect.y1 + ok_rect.y2) / 2)) !=
          0u);
}

static int g_mcu_rl_changes;
static uint16_t g_mcu_rl_last;

static void on_mcu_rl_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_mcu_rl_changes++;
    g_mcu_rl_last = index;
}

static void test_roller_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    static const char *const k_months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun"};
    GuiIdx rl = egui_add_node(&ctx, root, TAG_ROLLER, 0);
    egui_set_size(&ctx, rl, 120, 96);
    CHECK(egui_roller_set_options(&ctx, rl, k_months, 6u, 1u));
    egui_roller_set_visible_rows(&ctx, rl, 4u); /* even clamps to odd 5 */
    g_mcu_rl_changes = 0;
    g_mcu_rl_last = 0u;
    egui_roller_set_on_change(&ctx, rl, on_mcu_rl_change);
    egui_layout(&ctx);

    GuiRect r_below, r_above;
    CHECK(egui_roller_row_rect(&ctx, rl, 1, &r_below));
    CHECK(egui_roller_row_rect(&ctx, rl, -1, &r_above));

    /* Tap row below center -> advances selection to index 2 */
    egui_input_touch(&ctx, (int16_t)((r_below.x1 + r_below.x2) / 2),
                     (int16_t)((r_below.y1 + r_below.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_below.x1 + r_below.x2) / 2),
                     (int16_t)((r_below.y1 + r_below.y2) / 2), false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 2u);
    CHECK(g_mcu_rl_changes == 1 && g_mcu_rl_last == 2u);

    /* Tap row above center -> steps back to index 1 */
    egui_input_touch(&ctx, (int16_t)((r_above.x1 + r_above.x2) / 2),
                     (int16_t)((r_above.y1 + r_above.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_above.x1 + r_above.x2) / 2),
                     (int16_t)((r_above.y1 + r_above.y2) / 2), false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 1u);

    /* Vertical drag upward (~2 rows) + snap animation settle via egui_tick */
    int16_t rh = (int16_t)(r_below.y2 - r_below.y1 + 1);
    int16_t sx = (int16_t)((r_below.x1 + r_below.x2) / 2);
    int16_t sy = (int16_t)((r_below.y1 + r_below.y2) / 2);
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_touch(&ctx, sx, (int16_t)(sy - rh * 2 - 3), true);
    egui_input_touch(&ctx, sx, (int16_t)(sy - rh * 2 - 3), false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 3u);
    CHECK(egui_tick(&ctx, 60u));
    CHECK(!egui_tick(&ctx, 80u));

    /* Finite bounds clamp at 0 and 5; infinite mode wraps around */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_roller_get_selected(&ctx, rl) == 0u);
    egui_roller_set_flags(&ctx, rl, EGUI_ROLLER_INFINITE);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_roller_get_selected(&ctx, rl) == 5u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_roller_get_selected(&ctx, rl) == 0u);

    GuiRect r_center;
    CHECK(egui_roller_row_rect(&ctx, rl, 0, &r_center));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((int16_t)(r_center.x1 + 4), (int16_t)(r_center.y1 + 2)) == EGUI_COL(0xEF, 0xF6, 0xFF));
}

static int g_mcu_pv_changes;
static uint16_t g_mcu_pv_last;
static int g_mcu_pv_btn_clicks;

static void on_mcu_pv_change(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pv_changes++;
    g_mcu_pv_last = page;
}

static void on_mcu_pv_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pv_btn_clicks++;
}

static void test_pageview_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx pv = egui_add_node(&ctx, root, TAG_PAGEVIEW, 0);
    egui_set_size(&ctx, pv, 200, 120);
    CHECK(egui_pageview_configure(&ctx, pv, EGUI_PAGEVIEW_INDICATORS));
    g_mcu_pv_changes = 0;
    g_mcu_pv_last = 0u;
    g_mcu_pv_btn_clicks = 0;
    egui_pageview_set_on_change(&ctx, pv, on_mcu_pv_change);

    GuiIdx p0 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx btn = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn, 100, 28);
    egui_set_text(&ctx, btn, "Tap");
    egui_set_on_click(&ctx, btn, on_mcu_pv_btn);

    GuiIdx p1 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx l1 = egui_add_node(&ctx, p1, TAG_LABEL, 0);
    egui_set_text(&ctx, l1, "Page2");

    GuiIdx p2 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx b2 = egui_add_node(&ctx, p2, TAG_BOX, CLS_PRIMARY);
    egui_set_size(&ctx, b2, 160, 60);
    egui_set_text(&ctx, b2, "Page3");

    egui_layout(&ctx);
    CHECK(egui_pageview_get_count(&ctx, pv) == 3u);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);

    /* Tap button inside page 0 without swiping triggers button click */
    int16_t bx = (int16_t)(ctx.nodes[btn].x + 20);
    int16_t by = (int16_t)(ctx.nodes[btn].y + 10);
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, bx, by, false);
    CHECK(g_mcu_pv_btn_clicks == 1);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);

    /* Swipe left starting directly on button cancels button click & advances to page 1 */
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 70), by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 70), by, false);
    CHECK(g_mcu_pv_btn_clicks == 1);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);
    CHECK(g_mcu_pv_changes == 1 && g_mcu_pv_last == 1u);
    CHECK(egui_tick(&ctx, 70u));
    CHECK(!egui_tick(&ctx, 100u));
    CHECK(ctx.nodes[p1].x == ctx.nodes[pv].x);

    /* Short swipe below threshold snaps back to page 1 */
    int16_t mx = (int16_t)(ctx.nodes[pv].x + 100);
    int16_t my = (int16_t)(ctx.nodes[pv].y + 50);
    egui_input_touch(&ctx, mx, my, true);
    egui_input_touch(&ctx, (int16_t)(mx - 16), my, true);
    egui_input_touch(&ctx, (int16_t)(mx - 16), my, false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);
    (void)egui_tick(&ctx, 200u);

    /* Indicator dot tap jumps to page 2 */
    GuiRect d2;
    CHECK(egui_pageview_dot_rect(&ctx, pv, 2u, &d2));
    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2), (int16_t)((d2.y1 + d2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2), (int16_t)((d2.y1 + d2.y2) / 2), false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 2u);
    (void)egui_tick(&ctx, 200u);

    /* Loop + keyboard wrap-around */
    egui_pageview_set_flags(&ctx, pv, EGUI_PAGEVIEW_INDICATORS | EGUI_PAGEVIEW_LOOP);
    egui_input_touch(&ctx, mx, my, true);
    egui_input_touch(&ctx, mx, my, false);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_pageview_get_page(&ctx, pv) == 2u);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);

    /* Programmatic scroll_to & clipped render */
    egui_pageview_scroll_to(&ctx, pv, 1u, 100u);
    (void)egui_tick(&ctx, 120u);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect d1;
    CHECK(egui_pageview_dot_rect(&ctx, pv, 1u, &d1));
    CHECK(px((int16_t)((d1.x1 + d1.x2) / 2), (int16_t)((d1.y1 + d1.y2) / 2)) ==
          EGUI_COL(0x25, 0x63, 0xEB));
    /* Off-screen pages clipped at pageview right edge (matches CLS_SCREEN background) */
    GuiColor scr_bg = px(300, 20);
    CHECK(px((int16_t)(ctx.nodes[pv].x + ctx.nodes[pv].w + 8), (int16_t)(ctx.nodes[pv].y + 20)) ==
          scr_bg);

    /* Switching to page 2 reveals b2 inside pageview with distinct primary color */
    egui_pageview_set_page(&ctx, pv, 2u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((int16_t)(ctx.nodes[b2].x + 12), (int16_t)(ctx.nodes[b2].y + 6)) != scr_bg);
}

static int g_mcu_arc_changes;
static int16_t g_mcu_arc_last;

static void on_mcu_arc_change(GuiIdx node, int16_t value, void *user)
{
    (void)node;
    (void)user;
    g_mcu_arc_changes++;
    g_mcu_arc_last = value;
}

static void test_arc_led_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx arc = egui_add_node(&ctx, root, TAG_ARC, 0);
    egui_set_size(&ctx, arc, 80, 80);
    CHECK(egui_arc_configure(&ctx, arc, 0, 100, 20, 5));
    g_mcu_arc_changes = 0;
    g_mcu_arc_last = 0;
    egui_arc_set_on_change(&ctx, arc, on_mcu_arc_change);

    GuiIdx led = egui_add_node(&ctx, root, TAG_LED, 0);
    egui_set_size(&ctx, led, 16, 16);
    CHECK(egui_led_configure(&ctx, led, 0x07E0u, true, 255u));

    egui_layout(&ctx);

    int16_t cx = 0, cy = 0, rad = 0, tx = 0, ty = 0;
    CHECK(egui_arc_geometry(&ctx, arc, &cx, &cy, &rad, &tx, &ty));
    CHECK(rad > 10 && tx != cx && ty != cy);

    /* Touch top (12 o'clock = 270 deg = midpoint of 135..405) -> 50 */
    egui_input_touch(&ctx, cx, (int16_t)(cy - rad), true);
    CHECK(egui_arc_get_value(&ctx, arc) == 50);
    CHECK(g_mcu_arc_changes == 1 && g_mcu_arc_last == 50);

    /* Drag right (3 o'clock = 0/360 deg -> ~83, step 5 -> 85), left (9 o'clock -> 15), deadzone
     * clamp */
    egui_input_touch(&ctx, (int16_t)(cx + rad), cy, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 85);
    egui_input_touch(&ctx, (int16_t)(cx - rad), cy, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 15);
    egui_input_touch(&ctx, (int16_t)(cx + 5), (int16_t)(cy + rad), true);
    CHECK(egui_arc_get_value(&ctx, arc) == 100);
    egui_input_touch(&ctx, (int16_t)(cx - 5), (int16_t)(cy + rad), true);
    egui_input_touch(&ctx, (int16_t)(cx - 5), (int16_t)(cy + rad), false);
    CHECK(egui_arc_get_value(&ctx, arc) == 0);

    /* Keyboard stepping */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 5);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 100);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 0);

    /* Readonly ignores touch and key */
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_READONLY | EGUI_ARC_SHOW_VALUE);
    egui_input_touch(&ctx, cx, (int16_t)(cy - rad), true);
    egui_input_touch(&ctx, cx, (int16_t)(cy - rad), false);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 0);
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_SHOW_VALUE);

    /* Steady LED does NOT trigger active egui_tick; on vs off vs dim brightness change pixels */
    CHECK(!egui_tick(&ctx, 50u));
    int16_t lx = (int16_t)(ctx.nodes[led].x + ctx.nodes[led].w / 2);
    int16_t ly = (int16_t)(ctx.nodes[led].y + ctx.nodes[led].h / 2);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_on = px(lx, ly);

    egui_led_set_brightness(&ctx, led, 100u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_dim = px(lx, ly);

    egui_led_set_on(&ctx, led, false);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_off = px(lx, ly);
    CHECK(c_on != c_dim && c_dim != c_off);

    /* Blinking LED drives egui_tick and alternates lit/unlit states */
    egui_led_set_brightness(&ctx, led, 255u);
    egui_led_set_on(&ctx, led, true);
    egui_led_set_blink(&ctx, led, 200u);
    CHECK(egui_tick(&ctx, 20u));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor blink_hi = px(lx, ly);

    CHECK(egui_tick(&ctx, 100u));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor blink_lo = px(lx, ly);
    CHECK(blink_hi != blink_lo);

    egui_led_set_blink(&ctx, led, 0u);
    CHECK(!egui_tick(&ctx, 20u));
}

static int g_chart_sel_count;
static uint16_t g_chart_sel_idx;
static void on_mcu_chart_sel(GuiIdx node, uint16_t pt, void *user)
{
    (void)node;
    (void)user;
    g_chart_sel_count++;
    g_chart_sel_idx = pt;
}

static void test_chart_mcu(void)
{
    static const int16_t s0[5] = {10, 40, 20, 80, 60};
    static const int16_t s1[5] = {25, 15, 50, 35, 90};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx chart = egui_add_node(&ctx, root, TAG_CHART, 0);
    egui_set_size(&ctx, chart, 220, 130);
    CHECK(
        egui_chart_configure(&ctx, chart, EGUI_CHART_LINE, 0, 100,
                             EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_POINTS | EGUI_CHART_SHOW_AXES));
    CHECK(egui_chart_set_series(&ctx, chart, 0u, s0, 5u, 0xF800u));
    CHECK(egui_chart_set_series(&ctx, chart, 1u, s1, 5u, 0x07E0u));
    egui_chart_set_grid(&ctx, chart, 4u, 4u);
    egui_chart_set_on_select(&ctx, chart, on_mcu_chart_sel);
    egui_layout(&ctx);

    GuiRect plot;
    int16_t emin = -1, emax = -1;
    CHECK(egui_chart_plot_rect(&ctx, chart, &plot, &emin, &emax));
    CHECK(emin == 0 && emax == 100);

    int16_t p0x = 0, p0y = 0, p3x = 0, p3y = 0;
    CHECK(egui_chart_point_pos(&ctx, chart, 0u, 0u, &p0x, &p0y));
    CHECK(egui_chart_point_pos(&ctx, chart, 0u, 3u, &p3x, &p3y));
    CHECK(p3x > p0x && p3y < p0y);

    /* Render line + scatter + bar + area modes without faults and verify plotted pixels */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(p0x, p0y) == 0xF800u);

    egui_chart_set_type(&ctx, chart, EGUI_CHART_SCATTER);
    CHECK(egui_chart_get_type(&ctx, chart) == EGUI_CHART_SCATTER);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(p3x, p3y) == 0xF800u);

    egui_chart_set_type(&ctx, chart, EGUI_CHART_BAR);
    int16_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    CHECK(egui_chart_point_pos(&ctx, chart, 0u, 3u, &bx0, &by0));
    CHECK(egui_chart_point_pos(&ctx, chart, 1u, 3u, &bx1, &by1));
    CHECK(bx1 > bx0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(bx0, (int16_t)((by0 + plot.y2) / 2)) == 0xF800u);

    egui_chart_set_type(&ctx, chart, EGUI_CHART_AREA);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(p3x, (int16_t)(plot.y2 - 2)) != 0xFFFFu);

    /* Auto-range recalculates from series extrema */
    egui_chart_set_flags(&ctx, chart,
                         EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_AUTO_RANGE);
    CHECK(egui_chart_plot_rect(&ctx, chart, &plot, &emin, &emax));
    CHECK(emin == 0 && emax == 90);

    /* Click selects nearest bucket and fires on_select */
    g_chart_sel_count = 0;
    g_chart_sel_idx = 0u;
    egui_chart_set_type(&ctx, chart, EGUI_CHART_LINE);
    egui_chart_point_pos(&ctx, chart, 0u, 2u, &p0x, &p0y);
    egui_input_touch(&ctx, p0x, p0y, true);
    egui_input_touch(&ctx, p0x, p0y, false);
    CHECK(g_chart_sel_count == 1 && g_chart_sel_idx == 2u);
    CHECK(egui_chart_get_selected(&ctx, chart) == 2);

    /* Keyboard navigation updates selected point and invokes callback */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_chart_get_selected(&ctx, chart) == 3);
    CHECK(g_chart_sel_count == 2 && g_chart_sel_idx == 3u);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_chart_get_selected(&ctx, chart) == 4);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_chart_get_selected(&ctx, chart) == 0);

    /* Removing node frees its chart slot */
    egui_remove_node(&ctx, chart);
    CHECK(egui_chart_get_selected(&ctx, chart) == -1);
}

static void test_gauge_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx g = egui_add_node(&ctx, root, TAG_GAUGE, 0);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, g, 120, 120);
    CHECK(egui_gauge_configure(&ctx, g, 0, 100, 0));
    egui_gauge_set_ticks(&ctx, g, 6u, 3u);
    CHECK(egui_gauge_set_zone(&ctx, g, 0u, 0, 60, 0x07E0u));
    CHECK(egui_gauge_set_zone(&ctx, g, 1u, 60, 85, 0xFFE0u));
    CHECK(egui_gauge_set_zone(&ctx, g, 2u, 85, 100, 0xF800u));
    egui_gauge_set_unit(&ctx, g, "%");
    egui_layout(&ctx);

    /* Non-interactive display widget: skipped by Tab focus traversal */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn);

    int16_t cx = 0, cy = 0, rad = 0, tx0 = 0, ty0 = 0, tx50 = 0, ty50 = 0, tx100 = 0, ty100 = 0;
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx0, &ty0));
    egui_gauge_set_value(&ctx, g, 50);
    CHECK(egui_gauge_get_value(&ctx, g) == 50);
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx50, &ty50));
    CHECK(ty50 < cy && tx50 == cx);

    egui_gauge_set_value(&ctx, g, 100);
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx100, &ty100));
    CHECK(tx100 > cx && tx0 < cx);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* Top arc pixel at 270 deg (halfway) lies in zone 0 (green) */
    CHECK(px(cx, (int16_t)(cy - rad)) == 0x07E0u);
    /* Needle tip pixel is drawn in default red needle color */
    CHECK(px(tx100, ty100) == EGUI_COL(0xEF, 0x44, 0x44));

    /* Smooth needle animation progresses via egui_tick and stops cleanly */
    egui_gauge_set_value(&ctx, g, 10);
    CHECK(egui_gauge_animate_to(&ctx, g, 90, 200u, EGUI_EASE_OUT_QUAD));
    CHECK(egui_tick(&ctx, 100u));
    int16_t mid = egui_gauge_get_value(&ctx, g);
    CHECK(mid > 10 && mid < 90);
    CHECK(!egui_tick(&ctx, 100u));
    CHECK(egui_gauge_get_value(&ctx, g) == 90);
    CHECK(!egui_tick(&ctx, 20u));
}

static int g_combo_sel_cnt;
static uint16_t g_combo_sel_idx;
static int g_combo_chg_cnt;
static void on_mcu_combo_sel(GuiIdx node, uint16_t item_idx, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_combo_sel_cnt++;
    g_combo_sel_idx = item_idx;
}

static void on_mcu_combo_chg(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_combo_chg_cnt++;
}

static void test_combobox_mcu(void)
{
    static const char *const opts[5] = {"Apple", "Apricot", "Banana", "Cherry", "Grape"};
    char buf[32] = "";

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0);
    egui_set_size(&ctx, cb, 160, 26);
    CHECK(egui_combobox_bind(&ctx, cb, buf, (uint16_t)sizeof(buf), "Pick..."));
    CHECK(egui_combobox_set_items(&ctx, cb, opts, 5u));
    g_combo_sel_cnt = 0;
    g_combo_chg_cnt = 0;
    egui_combobox_set_callbacks(&ctx, cb, on_mcu_combo_sel, on_mcu_combo_chg);

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0);
    egui_set_size(&ctx, kb, 240, 110);
    CHECK(egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, cb));
    egui_layout(&ctx);

    CHECK(egui_combobox_filtered_count(&ctx, cb) == 5u);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* Touching text area focuses combobox and typing filters case-insensitively */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 12),
                     (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 12),
                     (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2), false);
    egui_input_text(&ctx, "ap");
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "ap") == 0);
    CHECK(g_combo_chg_cnt == 1);
    CHECK(egui_combobox_is_open(&ctx, cb));
    CHECK(egui_has_open_popup(&ctx));
    /* Matches Apple, Apricot, Grape */
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 3u);
    CHECK(egui_combobox_filtered_item(&ctx, cb, 1u) == 1);
    CHECK(egui_combobox_filtered_item(&ctx, cb, 2u) == 4);

    /* Click second filtered item ("Apricot") commits selection */
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    CHECK(egui_combobox_popup_rect(&ctx, cb, &pr, &ih, &vis));
    int16_t ry = (int16_t)(pr.y1 + 4 + ih + ih / 2);
    int16_t rx = (int16_t)((pr.x1 + pr.x2) / 2);
    egui_input_touch(&ctx, rx, ry, true);
    egui_input_touch(&ctx, rx, ry, false);
    CHECK(!egui_combobox_is_open(&ctx, cb));
    CHECK(egui_combobox_get_selected(&ctx, cb) == 1);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "Apricot") == 0);
    CHECK(g_combo_sel_cnt == 1 && g_combo_sel_idx == 1u);

    /* Arrow toggle opens & click-outside dismisses */
    int16_t arr_x = (int16_t)(ctx.nodes[cb].x + ctx.nodes[cb].w - 8);
    int16_t arr_y = (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2);
    egui_combobox_set_text(&ctx, cb, "");
    egui_input_touch(&ctx, arr_x, arr_y, true);
    egui_input_touch(&ctx, arr_x, arr_y, false);
    CHECK(egui_combobox_is_open(&ctx, cb));
    egui_input_touch(&ctx, 2, 2, true);
    egui_input_touch(&ctx, 2, 2, false);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* ESC closes open popup; virtual keyboard can type into combobox */
    egui_combobox_open(&ctx, cb);
    CHECK(egui_combobox_is_open(&ctx, cb));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    GuiRect kr;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 1u, 0u, &kr)); /* 'a' */
    egui_input_touch(&ctx, (int16_t)((kr.x1 + kr.x2) / 2), (int16_t)((kr.y1 + kr.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((kr.x1 + kr.x2) / 2), (int16_t)((kr.y1 + kr.y2) / 2), false);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "a") == 0);

    /* Readonly blocks further text edits */
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_READONLY);
    egui_input_text(&ctx, "bc");
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "a") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static int g_mcu_rng_cnt;
static int16_t g_mcu_rng_lo;
static int16_t g_mcu_rng_hi;
static void on_mcu_range_chg(GuiIdx node, int16_t lo, int16_t hi, void *user)
{
    (void)node;
    (void)user;
    g_mcu_rng_cnt++;
    g_mcu_rng_lo = lo;
    g_mcu_rng_hi = hi;
}

static int g_mcu_dp_cnt;
static int16_t g_mcu_dp_y;
static uint8_t g_mcu_dp_m;
static uint8_t g_mcu_dp_d;
static void on_mcu_dp_chg(GuiIdx node, int16_t y, uint8_t m, uint8_t d, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dp_cnt++;
    g_mcu_dp_y = y;
    g_mcu_dp_m = m;
    g_mcu_dp_d = d;
}

static int g_mcu_cp_cnt;
static GuiColor g_mcu_cp_col;
static void on_mcu_cp_chg(GuiIdx node, GuiColor col, void *user)
{
    (void)node;
    (void)user;
    g_mcu_cp_cnt++;
    g_mcu_cp_col = col;
}

static void test_pickers_mcu(void)
{
    /* 1. Dual-thumb range slider */
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx sl = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    egui_set_size(&ctx, sl, 220, 28);
    CHECK(egui_set_range(&ctx, sl, 0, 100, 20, 5));
    CHECK(egui_slider_set_dual(&ctx, sl, 20, 80));
    CHECK(egui_slider_is_dual(&ctx, sl));
    g_mcu_rng_cnt = 0;
    egui_slider_set_on_range_change(&ctx, sl, on_mcu_range_chg);
    egui_layout(&ctx);

    /* Touch near low thumb drags low, clamped <= high (80) */
    int16_t sy = (int16_t)(ctx.nodes[sl].y + ctx.nodes[sl].h / 2);
    int16_t sx_lo = (int16_t)(ctx.nodes[sl].x + 24);
    egui_input_touch(&ctx, sx_lo, sy, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sl].x + ctx.nodes[sl].w - 10), sy, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sl].x + ctx.nodes[sl].w - 10), sy, false);
    int16_t lo = -1, hi = -1;
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi));
    CHECK(lo == 80 && hi == 80 && g_mcu_rng_cnt > 0);
    CHECK(g_mcu_rng_lo == 80 && g_mcu_rng_hi == 80);

    /* Reset and step active thumb via keyboard */
    egui_slider_set_values(&ctx, sl, 25, 75);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi) && lo == 20 && hi == 75);
    egui_input_key(&ctx, EGUI_KEY_SPACE, true); /* switch to high thumb */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi) && lo == 20 && hi == 80);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_remove_node(&ctx, sl);

    /* 2. Calendar DatePicker */
    GuiIdx dp = egui_add_node(&ctx, root, TAG_DATEPICKER, 0);
    egui_set_size(&ctx, dp, 186, 156);
    CHECK(egui_datepicker_configure(&ctx, dp, 2024, 2, 28)); /* 2024 is leap year */
    egui_datepicker_set_bounds(&ctx, dp, 2024, 2, 10, 2024, 3, 20);
    g_mcu_dp_cnt = 0;
    egui_datepicker_set_on_change(&ctx, dp, on_mcu_dp_chg);
    egui_layout(&ctx);

    GuiRect d29, d05, nxt_r;
    CHECK(egui_datepicker_day_rect(&ctx, dp, 29u, &d29)); /* Feb 29 exists in 2024 */
    CHECK(egui_datepicker_day_rect(&ctx, dp, 5u, &d05));  /* Feb 5 is before min_day 10 */
    CHECK(egui_datepicker_nav_rect(&ctx, dp, true, &nxt_r));

    /* Clicking out-of-bounds Feb 5 is ignored */
    egui_input_touch(&ctx, (int16_t)((d05.x1 + d05.x2) / 2), (int16_t)((d05.y1 + d05.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((d05.x1 + d05.x2) / 2), (int16_t)((d05.y1 + d05.y2) / 2),
                     false);
    CHECK(g_mcu_dp_cnt == 0);

    /* Clicking valid Feb 29 selects leap day */
    egui_input_touch(&ctx, (int16_t)((d29.x1 + d29.x2) / 2), (int16_t)((d29.y1 + d29.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((d29.x1 + d29.x2) / 2), (int16_t)((d29.y1 + d29.y2) / 2),
                     false);
    CHECK(g_mcu_dp_cnt == 1 && g_mcu_dp_y == 2024 && g_mcu_dp_m == 2 && g_mcu_dp_d == 29);

    /* Keyboard RIGHT rolls 2024-02-29 -> 2024-03-01 and syncs view month */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    int16_t dy = 0, vy = 0;
    uint8_t dm = 0u, dd = 0u, vm = 0u;
    CHECK(egui_datepicker_get_date(&ctx, dp, &dy, &dm, &dd));
    CHECK(egui_datepicker_get_view(&ctx, dp, &vy, &vm));
    CHECK(dy == 2024 && dm == 3 && dd == 1 && vm == 3);

    /* Non-leap year 2025 has only 28 days in Feb */
    egui_datepicker_set_view(&ctx, dp, 2025, 2);
    CHECK(!egui_datepicker_day_rect(&ctx, dp, 29u, &d29));

    egui_remove_node(&ctx, dp);

    /* 3. Integer ColorPicker */
    GuiIdx cp = egui_add_node(&ctx, root, TAG_COLORPICKER, 0);
    egui_set_size(&ctx, cp, 150, 146);
    CHECK(egui_colorpicker_configure(
        &ctx, cp, 0xF800u, EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW));
    g_mcu_cp_cnt = 0;
    egui_colorpicker_set_on_change(&ctx, cp, on_mcu_cp_chg);
    egui_layout(&ctx);

    /* ColorPicker SV/Hue drag & release outside clears drag cleanly, swatch click updates color */
    GuiRect sv, hue_r, sw1;
    CHECK(egui_colorpicker_rects(&ctx, cp, &sv, &hue_r, (GuiRect *)0));
    CHECK(egui_colorpicker_swatch_rect(&ctx, cp, 3u, &sw1)); /* green swatch */
    egui_input_touch(&ctx, (int16_t)((sw1.x1 + sw1.x2) / 2), (int16_t)((sw1.y1 + sw1.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((sw1.x1 + sw1.x2) / 2), (int16_t)((sw1.y1 + sw1.y2) / 2),
                     false);
    CHECK(g_mcu_cp_cnt == 1 && g_mcu_cp_col != 0xF800u);

    egui_input_touch(&ctx, (int16_t)(hue_r.x1 + 2), (int16_t)((hue_r.y1 + hue_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((hue_r.x1 + hue_r.x2) / 2),
                     (int16_t)((hue_r.y1 + hue_r.y2) / 2), true);
    egui_input_touch(&ctx, 1, 1, false);
    uint16_t ch = 0u;
    uint8_t cs = 0u, cv = 0u;
    CHECK(egui_colorpicker_get_hsv(&ctx, cp, &ch, &cs, &cv));
    CHECK(ch > 150u && ch < 210u);

    egui_colorpicker_set_hsv(&ctx, cp, 60u, 255u, 255u);
    CHECK(egui_colorpicker_get_color(&ctx, cp) != 0u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static int g_mcu_pop_closes;
static int g_mcu_pop_btn_clicks;
static int g_mcu_drw_closes;
static int g_mcu_drw_btn_clicks;

static void on_mcu_pop_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pop_closes++;
}

static void on_mcu_pop_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pop_btn_clicks++;
}

static void on_mcu_drw_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_drw_closes++;
}

static void on_mcu_drw_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_drw_btn_clicks++;
}

static void test_popover_drawer_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx anchor = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, anchor, "Open");
    egui_set_size(&ctx, anchor, 80, 28);
    GuiIdx spacer = egui_add_node(&ctx, root, TAG_BOX, 0);
    egui_set_size(&ctx, spacer, 40, 140);
    GuiIdx bottom_anchor = egui_add_node(&ctx, root, TAG_BTN, 0);
    egui_set_text(&ctx, bottom_anchor, "Low");
    egui_set_size(&ctx, bottom_anchor, 80, 28);

    GuiIdx pop = egui_add_node(&ctx, root, TAG_POPOVER, CLS_CARD);
    egui_set_size(&ctx, pop, 120, 60);
    GuiIdx pbtn = egui_add_node(&ctx, pop, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, pbtn, "PopAct");
    egui_set_size(&ctx, pbtn, 80, 24);
    egui_set_on_click(&ctx, pbtn, on_mcu_pop_btn);

    GuiIdx drw = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    GuiIdx dbtn = egui_add_node(&ctx, drw, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, dbtn, "DrwAct");
    egui_set_size(&ctx, dbtn, 80, 24);
    egui_set_on_click(&ctx, dbtn, on_mcu_drw_btn);

    egui_layout(&ctx);
    CHECK(ctx.nodes[drw].w == 0 && !egui_popover_is_open(&ctx) && !egui_drawer_is_open(&ctx));
    CHECK(egui_hit_test(&ctx, 10, 10) == anchor);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == anchor);

    /* Popover below anchor + click inside + click outside dismiss + focus restore */
    g_mcu_pop_closes = 0;
    g_mcu_pop_btn_clicks = 0;
    egui_popover_open(&ctx, pop, anchor, EGUI_POPOVER_AUTO, on_mcu_pop_close);
    CHECK(egui_popover_is_open(&ctx));
    CHECK(ctx.focused_node == pbtn);
    GuiRect pr;
    CHECK(egui_popover_rect(&ctx, &pr));
    CHECK(pr.y1 >= ctx.nodes[anchor].y + ctx.nodes[anchor].h);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(pr.x1 + 4, pr.y1 + 4) != 0u);

    int16_t pbx = (int16_t)(ctx.nodes[pbtn].x + ctx.nodes[pbtn].w / 2);
    int16_t pby = (int16_t)(ctx.nodes[pbtn].y + ctx.nodes[pbtn].h / 2);
    egui_input_touch(&ctx, pbx, pby, true);
    egui_input_touch(&ctx, pbx, pby, false);
    CHECK(g_mcu_pop_btn_clicks == 1);
    CHECK(egui_popover_is_open(&ctx));

    egui_input_touch(&ctx, 300, 220, true);
    egui_input_touch(&ctx, 300, 220, false);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(g_mcu_pop_closes == 1);
    CHECK(ctx.focused_node == anchor);

    /* AUTO placement flips above when anchor is near bottom edge */
    egui_popover_open(&ctx, pop, bottom_anchor, EGUI_POPOVER_AUTO, on_mcu_pop_close);
    CHECK(egui_popover_rect(&ctx, &pr));
    CHECK(pr.y2 < ctx.nodes[bottom_anchor].y);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(g_mcu_pop_closes == 2);

    /* Drawer animated open from LEFT, backdrop dismiss & Escape close */
    g_mcu_drw_closes = 0;
    g_mcu_drw_btn_clicks = 0;
    egui_drawer_open_animated(&ctx, drw, EGUI_DRAWER_LEFT, 160, true, 160u, on_mcu_drw_close);
    CHECK(egui_drawer_is_open(&ctx));
    CHECK(egui_drawer_get_offset(&ctx) == 160);
    CHECK(ctx.focused_node == dbtn);
    CHECK(egui_tick(&ctx, 80u));
    CHECK(egui_drawer_get_offset(&ctx) > 0 && egui_drawer_get_offset(&ctx) < 160);
    CHECK(!egui_tick(&ctx, 80u));
    CHECK(egui_drawer_get_offset(&ctx) == 0);

    GuiRect dr;
    CHECK(egui_drawer_rect(&ctx, &dr));
    CHECK(dr.x1 == 0 && dr.x2 == 159 && dr.y2 == 239);
    int16_t dbx = (int16_t)(ctx.nodes[dbtn].x + ctx.nodes[dbtn].w / 2);
    int16_t dby = (int16_t)(ctx.nodes[dbtn].y + ctx.nodes[dbtn].h / 2);
    egui_input_touch(&ctx, dbx, dby, true);
    egui_input_touch(&ctx, dbx, dby, false);
    CHECK(g_mcu_drw_btn_clicks == 1);

    /* Tap backdrop (x=280) dismisses drawer and restores focus */
    egui_input_touch(&ctx, 280, 120, true);
    egui_input_touch(&ctx, 280, 120, false);
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(g_mcu_drw_closes == 1);
    CHECK(ctx.focused_node == anchor);

    /* Animated close runs smoothly via egui_tick and finishes cleanly */
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_RIGHT, 140, true, on_mcu_drw_close);
    CHECK(egui_drawer_rect(&ctx, &dr));
    CHECK(dr.x1 == 180 && dr.x2 == 319);
    egui_drawer_close_animated(&ctx, 100u);
    CHECK(egui_tick(&ctx, 50u));
    CHECK(egui_drawer_is_open(&ctx));
    CHECK(!egui_tick(&ctx, 50u));
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(g_mcu_drw_closes == 2);

    /* Node removal cleans up active overlay safely */
    egui_popover_open(&ctx, pop, anchor, EGUI_POPOVER_RIGHT, on_mcu_pop_close);
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_BOTTOM, 90, false, on_mcu_drw_close);
    egui_remove_node(&ctx, pop);
    egui_remove_node(&ctx, drw);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(!egui_drawer_is_open(&ctx));
}

static int g_mcu_seg_cnt;
static uint16_t g_mcu_seg_idx;
static int g_mcu_chip_closes;
static int g_mcu_chip_clicks;
static int g_mcu_bc_cnt;
static uint16_t g_mcu_bc_idx;
static int g_mcu_pg_cnt;
static uint16_t g_mcu_pg_page;

static void on_mcu_seg_chg(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_seg_cnt++;
    g_mcu_seg_idx = idx;
}

static void on_mcu_chip_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_chip_closes++;
}

static void on_mcu_chip_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_chip_clicks++;
}

static void on_mcu_bc_sel(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_bc_cnt++;
    g_mcu_bc_idx = idx;
}

static void on_mcu_pg_chg(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pg_cnt++;
    g_mcu_pg_page = page;
}

static void test_nav_widgets_mcu(void)
{
    static const char *const seg_opts[3] = {"Day", "Week", "Month"};
    static const char *const bc_items[3] = {"Home", "Sys", "Logs"};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    GuiIdx seg = egui_add_node(&ctx, root, TAG_SEGMENTED, 0);
    egui_set_size(&ctx, seg, 210, 26);
    CHECK(egui_segmented_set_options(&ctx, seg, seg_opts, 3u, 0u));
    g_mcu_seg_cnt = 0;
    egui_segmented_set_on_change(&ctx, seg, on_mcu_seg_chg);

    GuiIdx chip = egui_add_node(&ctx, root, TAG_CHIP, 0);
    egui_set_text(&ctx, chip, "WiFi");
    egui_set_size(&ctx, chip, 96, 24);
    egui_chip_set_flags(&ctx, chip, EGUI_CHIP_CHECKABLE | EGUI_CHIP_CLOSABLE);
    g_mcu_chip_closes = 0;
    g_mcu_chip_clicks = 0;
    egui_chip_set_on_close(&ctx, chip, on_mcu_chip_close);
    egui_set_on_click(&ctx, chip, on_mcu_chip_click);

    GuiIdx bc = egui_add_node(&ctx, root, TAG_BREADCRUMB, 0);
    egui_set_size(&ctx, bc, 240, 24);
    CHECK(egui_breadcrumb_set_items(&ctx, bc, bc_items, 3u));
    egui_breadcrumb_set_separator(&ctx, bc, ">");
    g_mcu_bc_cnt = 0;
    egui_breadcrumb_set_on_select(&ctx, bc, on_mcu_bc_sel);

    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0);
    egui_set_size(&ctx, pg, 260, 26);
    CHECK(egui_pagination_set_total(&ctx, pg, 12u, 1u));
    g_mcu_pg_cnt = 0;
    egui_pagination_set_on_change(&ctx, pg, on_mcu_pg_chg);

    egui_layout(&ctx);

    /* Segmented: touch item 2 + key LEFT -> item 1 */
    GuiRect sr2;
    CHECK(egui_segmented_item_rect(&ctx, seg, 2u, &sr2));
    egui_input_touch(&ctx, (int16_t)((sr2.x1 + sr2.x2) / 2), (int16_t)((sr2.y1 + sr2.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((sr2.x1 + sr2.x2) / 2), (int16_t)((sr2.y1 + sr2.y2) / 2),
                     false);
    CHECK(egui_segmented_get_selected(&ctx, seg) == 2u && g_mcu_seg_cnt == 1 &&
          g_mcu_seg_idx == 2u);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_segmented_get_selected(&ctx, seg) == 1u && g_mcu_seg_cnt == 2 &&
          g_mcu_seg_idx == 1u);

    /* Chip: body toggle checks chip, close x fires on_close only */
    GuiRect ccr;
    CHECK(egui_chip_close_rect(&ctx, chip, &ccr));
    int16_t cbx = (int16_t)(ctx.nodes[chip].x + 16);
    int16_t cby = (int16_t)(ctx.nodes[chip].y + ctx.nodes[chip].h / 2);
    egui_input_touch(&ctx, cbx, cby, true);
    egui_input_touch(&ctx, cbx, cby, false);
    CHECK(egui_chip_is_checked(&ctx, chip) && g_mcu_chip_clicks == 1 && g_mcu_chip_closes == 0);
    egui_input_touch(&ctx, (int16_t)((ccr.x1 + ccr.x2) / 2), (int16_t)((ccr.y1 + ccr.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((ccr.x1 + ccr.x2) / 2), (int16_t)((ccr.y1 + ccr.y2) / 2),
                     false);
    CHECK(g_mcu_chip_closes == 1 && g_mcu_chip_clicks == 1 && egui_chip_is_checked(&ctx, chip));

    /* Breadcrumb: click ancestor item 1 fires callback; clicking last item does not */
    GuiRect b1, b2;
    CHECK(egui_breadcrumb_item_rect(&ctx, bc, 1u, &b1));
    CHECK(egui_breadcrumb_item_rect(&ctx, bc, 2u, &b2));
    egui_input_touch(&ctx, (int16_t)((b1.x1 + b1.x2) / 2), (int16_t)((b1.y1 + b1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((b1.x1 + b1.x2) / 2), (int16_t)((b1.y1 + b1.y2) / 2), false);
    CHECK(g_mcu_bc_cnt == 1 && g_mcu_bc_idx == 1u);
    egui_input_touch(&ctx, (int16_t)((b2.x1 + b2.x2) / 2), (int16_t)((b2.y1 + b2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((b2.x1 + b2.x2) / 2), (int16_t)((b2.y1 + b2.y2) / 2), false);
    CHECK(g_mcu_bc_cnt == 1);

    /* Pagination: click next -> page 2, click page 5, click prev at 1 ignored, End -> 12 */
    GuiRect pg_next, pg_p5;
    CHECK(egui_pagination_btn_rect(&ctx, pg, -2, &pg_next));
    egui_input_touch(&ctx, (int16_t)((pg_next.x1 + pg_next.x2) / 2),
                     (int16_t)((pg_next.y1 + pg_next.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((pg_next.x1 + pg_next.x2) / 2),
                     (int16_t)((pg_next.y1 + pg_next.y2) / 2), false);
    CHECK(egui_pagination_get_page(&ctx, pg) == 2u && g_mcu_pg_cnt == 1 && g_mcu_pg_page == 2u);
    CHECK(egui_pagination_btn_rect(&ctx, pg, 5, &pg_p5));
    egui_input_touch(&ctx, (int16_t)((pg_p5.x1 + pg_p5.x2) / 2),
                     (int16_t)((pg_p5.y1 + pg_p5.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((pg_p5.x1 + pg_p5.x2) / 2),
                     (int16_t)((pg_p5.y1 + pg_p5.y2) / 2), false);
    CHECK(egui_pagination_get_page(&ctx, pg) == 5u && g_mcu_pg_cnt == 2);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_pagination_get_page(&ctx, pg) == 12u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((sr2.x1 + sr2.x2) / 2, (sr2.y1 + sr2.y2) / 2) != 0u);
    egui_remove_node(&ctx, root);
}

static int g_mcu_gv_draws;
static int g_mcu_gv_sel_cnt;
static uint32_t g_mcu_gv_sel_idx;
static int g_mcu_gv_act_cnt;
static uint32_t g_mcu_gv_act_idx;

static bool on_mcu_gv_draw(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                           const GuiRect *tile, const GuiRect *clip, GuiColor *buf, int16_t stride,
                           bool selected, bool hovered, void *user)
{
    (void)ctx;
    (void)node;
    (void)item_idx;
    (void)cell_rect;
    (void)tile;
    (void)clip;
    (void)buf;
    (void)stride;
    (void)selected;
    (void)hovered;
    (void)user;
    g_mcu_gv_draws++;
    return false;
}

static void on_mcu_gv_sel(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_gv_sel_cnt++;
    g_mcu_gv_sel_idx = idx;
}

static void on_mcu_gv_act(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_gv_act_cnt++;
    g_mcu_gv_act_idx = idx;
}

static void test_gridview_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx gv = egui_add_node(&ctx, root, TAG_GRIDVIEW, 0);
    egui_set_size(&ctx, gv, 220, 140);
    CHECK(egui_gridview_set_model(&ctx, gv, 10000u, (GuiGridLabelFn)0));
    egui_gridview_set_cell_size(&ctx, gv, 64, 48, 4);
    egui_gridview_set_cols(&ctx, gv, 0u);
    egui_gridview_set_draw_cell(&ctx, gv, on_mcu_gv_draw);
    g_mcu_gv_sel_cnt = 0;
    g_mcu_gv_act_cnt = 0;
    egui_gridview_set_on_select(&ctx, gv, on_mcu_gv_sel);
    egui_gridview_set_on_activate(&ctx, gv, on_mcu_gv_act);
    egui_layout(&ctx);

    uint16_t cols = egui_gridview_effective_cols(&ctx, gv);
    CHECK(cols == 3u);

    /* Virtualization: rendering 10,000 items visits only visible rows */
    g_mcu_gv_draws = 0;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_mcu_gv_draws > 0 && g_mcu_gv_draws < 120);

    /* Touch item 4 selects it; touching again activates it */
    GuiRect r4;
    CHECK(egui_gridview_item_rect(&ctx, gv, 4u, &r4));
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), false);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 4 && g_mcu_gv_sel_cnt == 1 &&
          g_mcu_gv_sel_idx == 4u);
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), false);
    CHECK(g_mcu_gv_act_cnt == 1 && g_mcu_gv_act_idx == 4u);

    /* 2D keyboard navigation: RIGHT->5, DOWN->8, DOWN->11 triggers auto scroll */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 5);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 8);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 11);
    CHECK(egui_gridview_get_scroll(&ctx, gv) > 0);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_gv_act_cnt == 2 && g_mcu_gv_act_idx == 11u);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 0 && egui_gridview_get_scroll(&ctx, gv) == 0);
}

int g_mcu_rt_links;
uint16_t g_mcu_rt_link_id;
static int g_mcu_mb_cnt;
static uint8_t g_mcu_mb_btn;
static GuiCtx *g_mcu_mb_ctx;

void on_mcu_rt_link(GuiIdx node, uint16_t link_id, void *user)
{
    (void)node;
    (void)user;
    g_mcu_rt_links++;
    g_mcu_rt_link_id = link_id;
}

static void on_mcu_mb_reenter(uint8_t button, void *user)
{
    (void)user;
    g_mcu_mb_cnt++;
    g_mcu_mb_btn = button;
    if (g_mcu_mb_cnt == 1 && g_mcu_mb_ctx) {
        egui_msgbox_open(g_mcu_mb_ctx, "Next", "Confirmed", EGUI_MSGBOX_OK,
                         (void (*)(uint8_t, void *))0);
    }
}

static bool mock_mcu_fd(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap, void *user)
{
    (void)user;
    if (!opts || opts->mode != EGUI_FILE_OPEN || out_cap < 12u) return false;
    static const char k_p[] = "cfg.ini";
    for (uint16_t i = 0u; i < (uint16_t)sizeof(k_p); i++)
        out_path[i] = k_p[i];
    return true;
}

static void test_richtext_dialogs_mcu(void)
{
    static const GuiRichSpan k_spans[4] = {
        {"Hello ", 0u, EGUI_RICH_BOLD, 0u},
        {"World wrapping test ", 0xF800u, EGUI_RICH_HAS_COLOR, 0u},
        {"Docs", 0u, EGUI_RICH_LINK | EGUI_RICH_UNDERLINE, 7u},
        {" End", 0u, 0u, 0u}};
    static const CssProp rt_w_props[] = {
        {PROP_WIDTH, 0, {.i16 = 100}},
        {PROP_PAD, 0, {.i16 = 4}},
    };
    static const CssRule rt_w_rules[] = {
        {(0u << 8) | 0u, TAG_RICHTEXT, 0, 0, 0, 2},
    };
    static const GuiStylesheet rt_w_sheet = {rt_w_rules, 1u, rt_w_props};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &rt_w_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx wroot = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0);
    GuiIdx rt_wrap = egui_add_node(&ctx, wroot, TAG_RICHTEXT, 0);
    CHECK(egui_richtext_set_spans(&ctx, rt_wrap, k_spans, 4u));
    egui_layout(&ctx);
    CHECK(ctx.nodes[rt_wrap].w == 100 &&
          ctx.nodes[rt_wrap].h >= egui_font_line_height(&ctx, 12u) * 2);

    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 140, 70);
    CHECK(egui_richtext_set_spans(&ctx, rt, k_spans, 4u));
    g_mcu_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_mcu_rt_link);
    egui_layout(&ctx);

    int16_t mw = 0, mh = 0;
    egui_measure(&ctx, rt, &mw, &mh);
    CHECK(mw > 140 && mh > 0);

    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 7) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 1 && g_mcu_rt_link_id == 7u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(lx, ly) != 0u);

    /* MessageBox: re-entrant safe open from on_result + key RIGHT + ENTER + ESCAPE */
    g_mcu_mb_cnt = 0;
    g_mcu_mb_ctx = &ctx;
    egui_msgbox_open(&ctx, "Alert", "Proceed with update?", EGUI_MSGBOX_OK | EGUI_MSGBOX_CANCEL,
                     on_mcu_mb_reenter);
    CHECK(egui_msgbox_is_open(&ctx));
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_mb_cnt == 1 && g_mcu_mb_btn == EGUI_MSGBOX_CANCEL);
    CHECK(egui_msgbox_is_open(&ctx)); /* opened re-entrantly */
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_msgbox_is_open(&ctx));

    /* File dialog hook */
    GuiFileDialogOpts fdo = {EGUI_FILE_OPEN, "Open", (const char *)0, "*.ini"};
    char fbuf[32];
    CHECK(!egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    CHECK(fbuf[0] == '\0');
    egui_set_file_dialog_handler(&ctx, mock_mcu_fd, (void *)0);
    CHECK(egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    CHECK(strcmp(fbuf, "cfg.ini") == 0);
    egui_remove_node(&ctx, root);
}

static void test_chart_legend_labels_tooltip_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);
    GuiIdx ch = egui_add_node(&ctx, root, TAG_CHART, 0);
    egui_set_size(&ctx, ch, 240, 140);

    static const int16_t v0[3] = {12, 48, 30};
    static const char *const xl[3] = {"T0", "T1", "T2"};
    CHECK(egui_chart_configure(&ctx, ch, EGUI_CHART_BAR, 0, 60,
                               EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES));
    CHECK(egui_chart_set_series(&ctx, ch, 0u, v0, 3u, EGUI_COL(0x25, 0x63, 0xEB)));
    egui_layout(&ctx);

    GuiRect p0, p1;
    int16_t emin = 0, emax = 0;
    CHECK(egui_chart_plot_rect(&ctx, ch, &p0, &emin, &emax));

    egui_chart_set_series_name(&ctx, ch, 0u, "Rate");
    egui_chart_set_x_labels(&ctx, ch, xl, 3u);
    egui_chart_set_flags(&ctx, ch,
                         EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_SHOW_LEGEND |
                             EGUI_CHART_SHOW_TOOLTIP);
    CHECK(egui_chart_plot_rect(&ctx, ch, &p1, &emin, &emax));
    CHECK(p1.y1 > p0.y1 && p1.y2 < p0.y2);

    int16_t bx = 0, by = 0;
    CHECK(egui_chart_point_pos(&ctx, ch, 0u, 1u, &bx, &by));
    egui_input_pointer_move(&ctx, bx, (int16_t)((p1.y1 + p1.y2) / 2));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    bool found_tip = false;
    for (int16_t y = p1.y1; y <= p1.y2 && !found_tip; y++) {
        for (int16_t x = p1.x1; x <= p1.x2; x++) {
            if (px(x, y) == EGUI_COL(0x0F, 0x17, 0x2A)) {
                found_tip = true;
                break;
            }
        }
    }
    CHECK(found_tip);
}

void run_mcu_hmi_tests(void)
{
    test_keyboard_mcu();
    test_roller_mcu();
    test_pageview_mcu();
    test_arc_led_mcu();
    test_chart_mcu();
    test_chart_legend_labels_tooltip_mcu();
    test_gauge_mcu();
    test_combobox_mcu();
    test_pickers_mcu();
    test_popover_drawer_mcu();
    test_nav_widgets_mcu();
    test_gridview_mcu();
    test_richtext_dialogs_mcu();
}
