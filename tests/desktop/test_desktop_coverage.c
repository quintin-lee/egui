/* tests/desktop/test_desktop_coverage.c - Desktop API, key dispatch, FT DPI & SPSC concurrency
 * tests. */
#include "test_desktop_common.h"
#include "font_ui.h"
#include "pc_style_light.h"

#include <stdlib.h>

static int g_desk_cov_shortcut_hits;
static bool g_desk_cov_shortcut_consume;

static bool on_desk_cov_shortcut(GuiKey key, uint8_t mods, void *user)
{
    (void)key;
    (void)mods;
    (void)user;
    g_desk_cov_shortcut_hits++;
    return g_desk_cov_shortcut_consume;
}

static int g_desk_cov_btn_clicks;
static void on_desk_cov_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_desk_cov_btn_clicks++;
}

static void desk_cov_grid_label(uint32_t idx, char *buf, uint16_t cap, void *user)
{
    (void)user;
    snprintf(buf, cap, "G%u", (unsigned)idx);
}

static void desk_cov_list_cell(GuiIdx node, uint32_t row, uint8_t col, char *buf, uint16_t cap,
                               void *user)
{
    (void)node;
    (void)col;
    (void)user;
    snprintf(buf, cap, "R%u", (unsigned)row);
}

static void focus_and_send_keys(GuiCtx *ctx, GuiIdx node, const GuiKey *keys, size_t n)
{
    ctx->focused_node = node;
    egui_set_state(ctx, node, ST_FOCUSED, true);
    for (size_t i = 0u; i < n; i++) {
        egui_input_key(ctx, keys[i], true);
        egui_input_key(ctx, keys[i], false);
    }
    egui_set_state(ctx, node, ST_FOCUSED, false);
}

static int g_desk_cov_mb_res;
static void on_desk_cov_msgbox(uint8_t btn, void *user)
{
    (void)user;
    g_desk_cov_mb_res = (int)btn;
}

static int g_desk_cov_menu_pick;
static void on_desk_cov_menu(uint16_t idx, void *user)
{
    (void)user;
    g_desk_cov_menu_pick = (int)idx;
}

static void test_desktop_keyboard_dispatch_coverage(void)
{
    GuiCtx *ctx = (GuiCtx *)calloc(1u, sizeof(GuiCtx));
    CHECK(ctx != NULL);
    if (!ctx) return;

    egui_init(ctx, make_hal(960, 640), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);

    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_add_class(ctx, root, CLS_MAIN_PANE);
    GuiIdx btn = egui_add_node(ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(ctx, btn, 90, 28);
    egui_set_on_click(ctx, btn, on_desk_cov_btn);

    GuiIdx cb = egui_add_node(ctx, root, TAG_CHECKBOX, 0u);
    egui_set_size(ctx, cb, 90, 24);
    GuiIdx sw = egui_add_node(ctx, root, TAG_SWITCH, 0u);
    egui_set_size(ctx, sw, 60, 24);
    GuiIdx sl = egui_add_node(ctx, root, TAG_SLIDER, 0u);
    egui_set_size(ctx, sl, 140, 24);
    egui_set_range(ctx, sl, 0, 100, 30, 5);
    egui_slider_set_dual(ctx, sl, 20, 80);

    static const char *const sel_opts[] = {"S0", "S1", "S2"};
    GuiIdx sel = egui_add_node(ctx, root, TAG_SELECT, 0u);
    egui_set_size(ctx, sel, 120, 28);
    egui_select_set_options(ctx, sel, sel_opts, 3u, 0u);

    static const char *const tab_lbls[] = {"T0", "T1", "T2"};
    GuiIdx tabs = egui_add_node(ctx, root, TAG_TABS, 0u);
    egui_set_size(ctx, tabs, 200, 30);
    egui_tabs_set_items(ctx, tabs, tab_lbls, 3u, 0u);

    GuiIdx lst = egui_add_node(ctx, root, TAG_LIST, 0u);
    egui_set_size(ctx, lst, 180, 90);
    egui_list_configure(ctx, lst, 30u, 20, desk_cov_list_cell);

    GuiTreeItem t_items[3] = {
        {"Root", 0u, 0u, NULL, 0u}, {"Child", 1u, 0u, NULL, 0u}, {"Sib", 0u, 0u, NULL, 0u}};
    GuiIdx tr = egui_add_node(ctx, root, TAG_TREE, 0u);
    egui_set_size(ctx, tr, 180, 90);
    egui_tree_set_items(ctx, tr, t_items, 3u);

    static const char *const acc_titles[] = {"A0", "A1"};
    GuiIdx ap0 = egui_add_node(ctx, root, TAG_BOX, 0u);
    GuiIdx ap1 = egui_add_node(ctx, root, TAG_BOX, 0u);
    GuiIdx acc_panels[2] = {ap0, ap1};
    GuiIdx acc = egui_add_node(ctx, root, TAG_ACCORDION, 0u);
    egui_set_size(ctx, acc, 180, 80);
    egui_accordion_set_sections(ctx, acc, acc_titles, acc_panels, 2u);

    GuiIdx arc = egui_add_node(ctx, root, TAG_ARC, 0u);
    egui_set_size(ctx, arc, 56, 56);
    egui_arc_configure(ctx, arc, 0, 100, 20, 5);

    static const char *const rl_opts[] = {"R0", "R1", "R2"};
    GuiIdx rl = egui_add_node(ctx, root, TAG_ROLLER, 0u);
    egui_set_size(ctx, rl, 80, 70);
    egui_roller_set_options(ctx, rl, rl_opts, 3u, 0u);

    GuiIdx pv = egui_add_node(ctx, root, TAG_PAGEVIEW, 0u);
    egui_set_size(ctx, pv, 120, 60);
    (void)egui_add_node(ctx, pv, TAG_BOX, 0u);
    (void)egui_add_node(ctx, pv, TAG_BOX, 0u);
    egui_pageview_configure(ctx, pv, EGUI_PAGEVIEW_INDICATORS);

    char kb_buf[32] = "";
    GuiIdx inp = egui_add_node(ctx, root, TAG_INPUT, 0u);
    egui_set_size(ctx, inp, 120, 26);
    egui_input_bind(ctx, inp, kb_buf, (uint16_t)sizeof(kb_buf), "ph");

    GuiIdx kb = egui_add_node(ctx, root, TAG_KEYBOARD, 0u);
    egui_set_size(ctx, kb, 200, 90);
    egui_keyboard_configure(ctx, kb, EGUI_KB_LOWER, inp);

    char cb_buf[32] = "";
    GuiIdx cbx = egui_add_node(ctx, root, TAG_COMBOBOX, 0u);
    egui_set_size(ctx, cbx, 120, 28);
    egui_combobox_bind(ctx, cbx, cb_buf, (uint16_t)sizeof(cb_buf), "pick");
    egui_combobox_set_items(ctx, cbx, sel_opts, 3u);

    GuiIdx dp = egui_add_node(ctx, root, TAG_DATEPICKER, 0u);
    egui_set_size(ctx, dp, 180, 140);
    egui_datepicker_configure(ctx, dp, 2024, 2, 28);

    GuiIdx cp = egui_add_node(ctx, root, TAG_COLORPICKER, 0u);
    egui_set_size(ctx, cp, 120, 80);
    egui_colorpicker_configure(ctx, cp, 0xFFFF0000u, EGUI_COLORPICKER_SHOW_SWATCHES);

    GuiIdx seg = egui_add_node(ctx, root, TAG_SEGMENTED, 0u);
    egui_set_size(ctx, seg, 150, 26);
    egui_segmented_set_options(ctx, seg, sel_opts, 3u, 0u);

    GuiIdx pg = egui_add_node(ctx, root, TAG_PAGINATION, 0u);
    egui_set_size(ctx, pg, 200, 28);
    egui_pagination_set_total(ctx, pg, 10u, 1u);

    GuiIdx gv = egui_add_node(ctx, root, TAG_GRIDVIEW, 0u);
    egui_set_size(ctx, gv, 160, 80);
    egui_gridview_set_model(ctx, gv, 16u, desk_cov_grid_label);

    static const int16_t ch_v[] = {5, 10, 20, 15};
    GuiIdx ch = egui_add_node(ctx, root, TAG_CHART, 0u);
    egui_set_size(ctx, ch, 140, 60);
    egui_chart_configure(ctx, ch, EGUI_CHART_LINE, 0, 30, EGUI_CHART_SHOW_POINTS);
    egui_chart_set_series(ctx, ch, 0u, ch_v, 4u, 0xFF2563EBu);

    GuiIdx chip = egui_add_node(ctx, root, TAG_CHIP, 0u);
    egui_set_size(ctx, chip, 60, 24);
    GuiIdx bc = egui_add_node(ctx, root, TAG_BREADCRUMB, 0u);
    egui_set_size(ctx, bc, 160, 24);
    egui_breadcrumb_set_items(ctx, bc, sel_opts, 3u);

    GuiIdx dv = egui_add_node(ctx, root, TAG_DOCVIEW, CLS_BODY);
    egui_set_size(ctx, dv, 220, 100);
    GuiDocBlock blk;
    memset(&blk, 0, sizeof(blk));
    blk.kind = EGUI_DOC_PARAGRAPH;
    blk.id = 1u;
    blk.text = "Line 1\nLine 2\nLine 3\nLine 4";
    blk.text_len = (uint32_t)strlen(blk.text);
    egui_docview_set_blocks(ctx, dv, &blk, 1u);

    char ta_buf[64] = "hello\nworld";
    GuiIdx ta = egui_add_node(ctx, root, TAG_TEXTAREA, 0u);
    egui_set_size(ctx, ta, 160, 60);
    egui_textarea_bind(ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "ta");

    egui_layout(ctx);

    /* Global shortcut hook */
    g_desk_cov_shortcut_hits = 0;
    g_desk_cov_shortcut_consume = true;
    egui_set_on_shortcut(ctx, on_desk_cov_shortcut);
    g_desk_cov_btn_clicks = 0;
    ctx->focused_node = btn;
    egui_set_state(ctx, btn, ST_FOCUSED, true);
    egui_input_key_mod(ctx, EGUI_KEY_ENTER, EGUI_MOD_CTRL, true);
    egui_input_key_mod(ctx, EGUI_KEY_ENTER, EGUI_MOD_CTRL, false);
    CHECK(g_desk_cov_shortcut_hits == 1 && g_desk_cov_btn_clicks == 0);
    g_desk_cov_shortcut_consume = false;
    egui_input_key(ctx, EGUI_KEY_ENTER, true);
    egui_input_key(ctx, EGUI_KEY_ENTER, false);
    CHECK(g_desk_cov_btn_clicks == 1);

    /* Reverse focus traversal & TAB/SHIFT_TAB */
    CHECK(egui_focus_prev_from(ctx, cb) == btn);
    ctx->focused_node = cb;
    egui_set_state(ctx, cb, ST_FOCUSED, true);
    egui_input_focus_prev(ctx);
    CHECK(ctx->focused_node == btn);
    egui_input_key(ctx, EGUI_KEY_TAB, true);
    egui_input_key(ctx, EGUI_KEY_SHIFT_TAB, true);
    CHECK(ctx->focused_node == btn);

    /* Exercise PageUp/PageDown fallback scroll + widget key handlers */
    static const GuiKey nav_keys[] = {EGUI_KEY_LEFT,    EGUI_KEY_RIGHT,     EGUI_KEY_UP,
                                      EGUI_KEY_DOWN,    EGUI_KEY_HOME,      EGUI_KEY_END,
                                      EGUI_KEY_PAGE_UP, EGUI_KEY_PAGE_DOWN, EGUI_KEY_SPACE,
                                      EGUI_KEY_ENTER,   EGUI_KEY_ESCAPE};
    static const GuiKey text_keys[] = {EGUI_KEY_LEFT,      EGUI_KEY_RIGHT,   EGUI_KEY_HOME,
                                       EGUI_KEY_END,       EGUI_KEY_PAGE_UP, EGUI_KEY_PAGE_DOWN,
                                       EGUI_KEY_BACKSPACE, EGUI_KEY_DELETE,  EGUI_KEY_SELECT_ALL,
                                       EGUI_KEY_UNDO,      EGUI_KEY_REDO,    EGUI_KEY_ENTER};
    focus_and_send_keys(ctx, cb, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, sw, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, sl, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, sel, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, tabs, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, lst, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, tr, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, acc, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, arc, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, rl, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, pv, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, kb, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, cbx, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, dp, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, cp, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, seg, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, pg, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, gv, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, ch, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, chip, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, bc, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, dv, nav_keys, sizeof(nav_keys) / sizeof(nav_keys[0]));
    focus_and_send_keys(ctx, ta, text_keys, sizeof(text_keys) / sizeof(text_keys[0]));

    /* Menu keyboard navigation including submenu open/close & activation */
    static const GuiMenuItem sub_items[1] = {{"SubItem", 0u, NULL, NULL, 0u}};
    static const GuiMenuItem top_items[2] = {{"OpenSub", 0u, NULL, sub_items, 1u},
                                             {"Action", 0u, "Ctrl+A", NULL, 0u}};
    g_desk_cov_menu_pick = -1;
    egui_menu_open(ctx, 20, 20, top_items, 2u, on_desk_cov_menu);
    egui_input_key(ctx, EGUI_KEY_DOWN, true);
    egui_input_key(ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_menu_depth(ctx) == 2u);
    egui_input_key(ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_menu_depth(ctx) == 1u);
    egui_input_key(ctx, EGUI_KEY_END, true);
    egui_input_key(ctx, EGUI_KEY_HOME, true);
    egui_input_key(ctx, EGUI_KEY_DOWN, true);
    egui_input_key(ctx, EGUI_KEY_ENTER, true);
    CHECK(g_desk_cov_menu_pick == 1);

    /* Overlay Escape cascade: popover -> modal -> drawer -> msgbox */
    GuiIdx pop = egui_add_node(ctx, root, TAG_POPOVER, 0u);
    egui_set_size(ctx, pop, 90, 50);
    egui_popover_open(ctx, pop, btn, EGUI_POPOVER_BOTTOM, NULL);
    CHECK(egui_popover_is_open(ctx));
    egui_input_key(ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_popover_is_open(ctx));

    GuiIdx mdl = egui_add_node(ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(ctx, mdl, 160, 90);
    egui_modal_open(ctx, mdl, true, NULL);
    CHECK(egui_modal_is_open(ctx));
    egui_input_key(ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_modal_is_open(ctx));

    GuiIdx drw = egui_add_node(ctx, root, TAG_DRAWER, 0u);
    egui_drawer_open(ctx, drw, EGUI_DRAWER_RIGHT, 120, true, NULL);
    CHECK(egui_drawer_is_open(ctx));
    egui_input_key(ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_drawer_is_open(ctx));

    g_desk_cov_mb_res = -1;
    egui_msgbox_open(ctx, "Confirm", "Proceed?", EGUI_MSGBOX_OK | EGUI_MSGBOX_CANCEL,
                     on_desk_cov_msgbox);
    egui_input_key(ctx, EGUI_KEY_TAB, true);
    egui_input_key(ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_msgbox_is_open(ctx) && g_desk_cov_mb_res == EGUI_MSGBOX_CANCEL);

    free(ctx);
}

static void test_desktop_vector_font_and_ft_dpi(void)
{
    const int16_t tw = 64;
    const int16_t th = 32;
    GuiColor *tbuf = (GuiColor *)calloc((size_t)tw * (size_t)th, sizeof(GuiColor));
    CHECK(tbuf != NULL);
    if (!tbuf) return;

    GuiRect tile = {0, 0, (int16_t)(tw - 1), (int16_t)(th - 1)};
    GuiRect wide_clip = {-40, -40, 300, 300};

    egui_hal_draw_hline(tbuf, tw, 2, 40, 4, 0xFFFF0000u);
    egui_draw_shadow_rrect(tbuf, tw, &tile, &wide_clip, (GuiRect){6, 6, 42, 24}, 4u, 2u);
    for (uint8_t ic = (uint8_t)EGUI_ICON_NONE; ic <= (uint8_t)EGUI_ICON_SEARCH; ic++) {
        egui_paint_icon(tbuf, tw, &tile, &wide_clip, (GuiRect){4, 4, 21, 21}, (GuiIconId)ic,
                        0xFFFFFFFFu);
    }

    GuiCtx *ctx = (GuiCtx *)calloc(1u, sizeof(GuiCtx));
    CHECK(ctx != NULL);
    if (!ctx) {
        free(tbuf);
        return;
    }

    egui_init(ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);

    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx btn = egui_add_node(ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(ctx, btn, "IconBtn");
    egui_set_icon(ctx, btn, EGUI_ICON_SEARCH);
    CHECK(ctx->nodes[btn].icon == (uint8_t)EGUI_ICON_SEARCH);

    char in_buf[32] = "desktop";
    GuiIdx inp = egui_add_node(ctx, root, TAG_INPUT, 0u);
    egui_set_size(ctx, inp, 50, 24);
    egui_input_bind(ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "ph");
    egui_layout(ctx);

    int16_t mw = 0, mh = 0;
    egui_measure_text(ctx, "Desktop", 14u, &mw, &mh);
    CHECK(mw > 0 && mh > 0);

    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[btn], &st);
    egui_paint_text(tbuf, tw, &tile, &wide_clip, &ctx->nodes[btn], &st, &g_font_ui);
    egui_paint_text_ex(ctx, tbuf, tw, &tile, &wide_clip, &ctx->nodes[btn], &st);
    egui_paint_str_in_rect(ctx, tbuf, tw, &tile, &wide_clip, (GuiRect){2, 2, 60, 28}, "Hi", 14u,
                           0xFFFFFFFFu, TEXT_ALIGN_CENTER);
    egui_paint_str_wrapped(ctx, tbuf, tw, &tile, &wide_clip, (GuiRect){2, 2, 60, 28}, "Wrapped",
                           14u, 0xFFFFFFFFu, TEXT_ALIGN_LEFT);
    egui_resolve_style(ctx, &ctx->nodes[inp], &st);
    egui_paint_input(ctx, tbuf, tw, &tile, &wide_clip, &ctx->nodes[inp], &st);

    /* Render button with icon onto capture surface */
    cap_clear(0u);
    egui_render_frame(ctx, g_tile_ptrs);

#ifdef EGUI_USE_FREETYPE
    CHECK(egui_ft_backend(NULL) == NULL);
    egui_ft_set_dpi_scale(NULL, 256u);
    egui_ft_destroy(NULL);

    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    if (ft) {
        (void)egui_ft_has_mono(ft);
        (void)egui_ft_has_bold(ft);
        egui_set_font_backend(ctx, egui_ft_backend(ft));

        const uint16_t dpis[] = {256u, 384u, 512u, 0u, 256u};
        const uint8_t fsz[] = {10u, 14u, (uint8_t)(16u | EGUI_FONT_BOLD),
                               (uint8_t)(14u | EGUI_FONT_MONO), 24u};
        for (size_t di = 0u; di < sizeof(dpis) / sizeof(dpis[0]); di++) {
            egui_ft_set_dpi_scale(ft, dpis[di]);
            for (size_t fi = 0u; fi < sizeof(fsz) / sizeof(fsz[0]); fi++) {
                int16_t fw = 0, fh = 0;
                egui_measure_text(ctx, "Hello \xE4\xB8\xAD\xE6\x96\x87 \xFF\xFE", fsz[fi], &fw,
                                  &fh);
                CHECK(fh > 0);
                egui_paint_str_in_rect(ctx, tbuf, tw, &tile, &wide_clip, (GuiRect){0, 0, 62, 30},
                                       "ABC \xE4\xB8\xAD", fsz[fi], 0xFFFFFFFFu, TEXT_ALIGN_LEFT);
            }
        }
        egui_set_font_backend(ctx, NULL);
        egui_ft_destroy(ft);
    }
#endif

    free(ctx);
    free(tbuf);
}

static void test_desktop_datepicker_nav_overlays_and_reentrancy(void)
{
    GuiCtx *ctx = (GuiCtx *)calloc(1u, sizeof(GuiCtx));
    CHECK(ctx != NULL);
    if (!ctx) return;

    memset(ctx, 0xA5, sizeof(*ctx));
    egui_init(ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);
    CHECK(ctx->tile_buf_idx == 0u);

    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dp = egui_add_node(ctx, root, TAG_DATEPICKER, 0u);
    egui_set_size(ctx, dp, 220, 180);
    egui_datepicker_configure(ctx, dp, 2024, 1, 31);
    egui_datepicker_set_date(ctx, dp, 2024, 2, 31);
    int16_t yy = 0;
    uint8_t mm = 0, dd = 0;
    CHECK(egui_datepicker_get_date(ctx, dp, &yy, &mm, &dd) && yy == 2024 && mm == 2 && dd == 29);

    static const char *const opts[] = {"One", "Two", "Three"};
    GuiIdx seg = egui_add_node(ctx, root, TAG_SEGMENTED, 0u);
    egui_set_size(ctx, seg, 180, 28);
    egui_segmented_set_options(ctx, seg, opts, 3u, 0u);
    egui_segmented_set_selected(ctx, seg, 1u);
    CHECK(egui_segmented_get_selected(ctx, seg) == 1u);

    GuiIdx pg = egui_add_node(ctx, root, TAG_PAGINATION, 0u);
    egui_set_size(ctx, pg, 240, 30);
    egui_pagination_set_total(ctx, pg, 15u, 1u);
    egui_pagination_set_page(ctx, pg, 12u);
    CHECK(egui_pagination_get_page(ctx, pg) == 12u);

    GuiIdx arc = egui_add_node(ctx, root, TAG_ARC, 0u);
    egui_set_size(ctx, arc, 64, 64);
    egui_arc_configure(ctx, arc, 0, 100, 10, 5);
    egui_arc_set_angles(ctx, arc, 135, 270);
    egui_arc_set_thickness(ctx, arc, 6u);
    egui_arc_set_value(ctx, arc, 70);
    CHECK(egui_arc_get_value(ctx, arc) == 70);
    CHECK(egui_arc_get_flags(ctx, arc) == EGUI_ARC_SHOW_VALUE);

    GuiIdx led = egui_add_node(ctx, root, TAG_LED, 0u);
    egui_set_size(ctx, led, 20, 20);
    egui_led_configure(ctx, led, 0xFFFF0000u, true, 180u);
    CHECK(egui_led_is_on(ctx, led));
    egui_led_set_color(ctx, led, 0xFF00FF00u);
    CHECK(egui_led_get_color(ctx, led) == 0xFF00FF00u);
    CHECK(egui_led_get_brightness(ctx, led) == 180u);

    GuiIdx dv = egui_add_node(ctx, root, TAG_DOCVIEW, CLS_BODY);
    egui_set_size(ctx, dv, 260, 120);
    static uint32_t tall_px[20000];
    GuiImage tall_img = {1u, 20000u, EGUI_IMG_ARGB8888, 0u, tall_px};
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
    egui_docview_set_blocks(ctx, dv, dvb, 2u);
    CHECK((egui_docview_get_flags(ctx, dv) & EGUI_DOCVIEW_SELECTABLE) != 0u);
    egui_docview_set_block_collapsed(ctx, dv, 0u, true);
    egui_docview_scroll_to(ctx, dv, 20);

    egui_layout(ctx);
    cap_clear(0u);
    egui_render_frame(ctx, g_tile_ptrs);

    egui_toggle_state(ctx, seg, ST_DISABLED);
    CHECK((ctx->nodes[seg].state & ST_DISABLED) != 0u);
    ctx->has_dirty = false;
    egui_invalidate_node(ctx, seg);
    CHECK(ctx->has_dirty);
    ctx->relayout = false;
    CHECK(egui_request_relayout(ctx));

    free(ctx);
}

typedef struct {
    GuiWorkerQueue *q;
    GuiCancelToken *cancel;
    uint32_t checksum;
    uint32_t total_bytes;
} DeskProducerArg;

static uint32_t fnv1a_step(uint32_t h, uint8_t b)
{
    h ^= (uint32_t)b;
    return h * 16777619u;
}

static void *desk_producer_thread(void *arg)
{
    DeskProducerArg *pa = (DeskProducerArg *)arg;
    static const char k_sample[] = "Streaming token \xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x9A\x80 "
                                   "chunk boundary verification payload ";
    char buf[280];
    uint32_t h = 2166136261u;
    uint32_t total = 0u;

    for (uint32_t i = 0u; i < 400u; i++) {
        int n = snprintf(buf, sizeof(buf), "[%03u] %s %s %s", (unsigned)i, k_sample, k_sample,
                         k_sample);
        uint32_t len = (n > 0) ? (uint32_t)n : 0u;
        if (len >= sizeof(buf)) len = (uint32_t)(sizeof(buf) - 1u);
        for (uint32_t k = 0u; k < len; k++)
            h = fnv1a_step(h, (uint8_t)buf[k]);
        total += len;

        /* Push in chunks, spinning briefly if the small 16-slot ring fills up */
        uint32_t off = 0u;
        while (off < len) {
            uint32_t rem = len - off;
            uint32_t step = (rem > 110u) ? 110u : rem;
            if (step < rem) {
                while (step > 0u && (((uint8_t)buf[off + step] & 0xC0u) == 0x80u)) {
                    step--;
                }
                if (step == 0u) step = (rem > 110u) ? 110u : rem;
            }
            GuiWorkerEvent ev;
            memset(&ev, 0xCC, sizeof(ev));
            ev.job_id = 42u;
            ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
            ev.flags = 0u;
            ev.code = (int32_t)i;
            ev.len = (uint16_t)step;
            memcpy(ev.text, buf + off, step);
            while (!egui_worker_queue_push(pa->q, &ev)) {
                egui_test_yield();
            }
            off += step;
        }
    }

    GuiWorkerEvent done_ev;
    memset(&done_ev, 0, sizeof(done_ev));
    done_ev.job_id = 42u;
    done_ev.kind = EGUI_WORKER_EV_DONE;
    while (!egui_worker_queue_push(pa->q, &done_ev)) {
        egui_test_yield();
    }
    egui_cancel_request(pa->cancel);
    pa->checksum = h;
    pa->total_bytes = total;
    return NULL;
}

typedef struct {
    uint32_t checksum;
    uint32_t total_bytes;
    bool done;
    bool tail_ok;
} DeskConsumerState;

static void desk_consumer_on_ev(const GuiWorkerEvent *ev, void *user)
{
    DeskConsumerState *cs = (DeskConsumerState *)user;
    if (ev->kind == EGUI_WORKER_EV_TEXT_DELTA) {
        for (uint16_t i = 0u; i < ev->len; i++) {
            cs->checksum = fnv1a_step(cs->checksum, (uint8_t)ev->text[i]);
        }
        cs->total_bytes += ev->len;
        for (size_t i = (size_t)ev->len + 1u; i < sizeof(ev->text); i++) {
            if (ev->text[i] != '\0') cs->tail_ok = false;
        }
    } else if (ev->kind == EGUI_WORKER_EV_DONE) {
        cs->done = true;
    }
}

static uint32_t g_desk_wake_cnt;
static void desk_wake_cb(void *user)
{
    (void)user;
    g_desk_wake_cnt++;
}

static void test_desktop_overlays_palette_combobox_nav_deep(void)
{
    GuiCtx *ctx = (GuiCtx *)calloc(1u, sizeof(GuiCtx));
    CHECK(ctx != NULL);
    if (!ctx) return;

    egui_init(ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);
    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    GuiIdx anchor = egui_add_node(ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(ctx, anchor, 80, 28);

    GuiIdx pop = egui_add_node(ctx, root, TAG_POPOVER, 0u);
    egui_set_size(ctx, pop, 140, 80);

    GuiIdx drw = egui_add_node(ctx, root, TAG_DRAWER, 0u);

    static const char *const cb_items[10] = {"Alpha", "Apricot", "Beta",    "Blue",  "Cyan",
                                             "Delta", "Echo",    "Foxtrot", "Gamma", "Omega"};
    char cb_buf[32] = "";
    GuiIdx cb = egui_add_node(ctx, root, TAG_COMBOBOX, 0u);
    egui_set_size(ctx, cb, 180, 28);
    egui_combobox_bind(ctx, cb, cb_buf, (uint16_t)sizeof(cb_buf), "Pick");
    egui_combobox_set_items(ctx, cb, cb_items, 10u);
    egui_combobox_set_flags(ctx, cb, EGUI_COMBO_OPEN_ON_TYPE);

    GuiIdx chip = egui_add_node(ctx, root, TAG_CHIP, 0u);
    egui_set_size(ctx, chip, 100, 26);
    egui_set_text(ctx, chip, "Filter");
    egui_chip_set_flags(ctx, chip, EGUI_CHIP_CHECKABLE | EGUI_CHIP_CLOSABLE);

    static const char *const bc_items[3] = {"Root", "Lib", "Core"};
    GuiIdx bc = egui_add_node(ctx, root, TAG_BREADCRUMB, 0u);
    egui_set_size(ctx, bc, 220, 26);
    egui_breadcrumb_set_items(ctx, bc, bc_items, 3u);
    egui_breadcrumb_set_separator(ctx, bc, " > ");

    GuiIdx pg = egui_add_node(ctx, root, TAG_PAGINATION, 0u);
    egui_set_size(ctx, pg, 300, 30);
    egui_pagination_set_total(ctx, pg, 20u, 10u);

    egui_layout(ctx);

    /* Drawer animated open/close across all 4 edges + backdrop + node removal */
    static const GuiDrawerEdge edges[4] = {EGUI_DRAWER_LEFT, EGUI_DRAWER_RIGHT, EGUI_DRAWER_TOP,
                                           EGUI_DRAWER_BOTTOM};
    for (int ei = 0; ei < 4; ei++) {
        egui_drawer_open_animated(ctx, drw, edges[ei], (ei == 0) ? 0 : 120, (ei % 2) == 0, 100u,
                                  NULL);
        CHECK(egui_drawer_is_open(ctx));
        egui_tick(ctx, 50u);
        CHECK(egui_drawer_get_offset(ctx) >= 0);
        GuiRect dr_r = {0, 0, 0, 0};
        CHECK(egui_drawer_rect(ctx, &dr_r));
        cap_clear(0u);
        egui_render_frame(ctx, g_tile_ptrs);
        egui_tick(ctx, 100u);
        egui_drawer_close_animated(ctx, 80u);
        egui_tick(ctx, 120u);
        CHECK(!egui_drawer_is_open(ctx));
    }

    /* Backdrop click dismisses drawer */
    egui_drawer_open(ctx, drw, EGUI_DRAWER_LEFT, 120, true, NULL);
    egui_input_touch(ctx, 600, 240, true);
    egui_input_touch(ctx, 600, 240, false);
    CHECK(!egui_drawer_is_open(ctx));

    /* Popover all 4 placements + arrow toggle + backdrop dismiss */
    static const GuiPopoverPlacement places[4] = {EGUI_POPOVER_TOP, EGUI_POPOVER_BOTTOM,
                                                  EGUI_POPOVER_LEFT, EGUI_POPOVER_RIGHT};
    for (int pi = 0; pi < 4; pi++) {
        egui_popover_open(ctx, pop, anchor, places[pi], NULL);
        egui_popover_set_arrow(ctx, (pi % 2) == 0);
        GuiRect pr = {0, 0, 0, 0};
        CHECK(egui_popover_rect(ctx, &pr));
        cap_clear(0u);
        egui_render_frame(ctx, g_tile_ptrs);
        egui_popover_close(ctx);
    }
    egui_popover_open(ctx, pop, anchor, EGUI_POPOVER_BOTTOM, NULL);
    egui_input_touch(ctx, 630, 470, true);
    egui_input_touch(ctx, 630, 470, false);
    CHECK(!egui_popover_is_open(ctx));

    /* Combobox open/filter/hover/click + readonly mode */
    ctx->focused_node = cb;
    egui_set_state(ctx, cb, ST_FOCUSED, true);
    egui_input_text(ctx, "a");
    CHECK(egui_combobox_is_open(ctx, cb));
    GuiRect cpop = {0, 0, 0, 0};
    int16_t item_h = 0;
    uint16_t vis = 0u;
    if (egui_combobox_popup_rect(ctx, cb, &cpop, &item_h, &vis) && item_h > 0) {
        egui_input_pointer_move(ctx, (int16_t)(cpop.x1 + 10), (int16_t)(cpop.y1 + item_h / 2 + 2));
        cap_clear(0u);
        egui_render_frame(ctx, g_tile_ptrs);
        egui_input_touch(ctx, (int16_t)(cpop.x1 + 10), (int16_t)(cpop.y1 + item_h / 2 + 2), true);
        egui_input_touch(ctx, (int16_t)(cpop.x1 + 10), (int16_t)(cpop.y1 + item_h / 2 + 2), false);
    }
    egui_combobox_set_flags(ctx, cb, EGUI_COMBO_READONLY);
    egui_input_text(ctx, "x");
    egui_combobox_close(ctx);

    /* Nav mouse interactions + Command Palette & Autocomplete */
    GuiRect cr = {0, 0, 0, 0};
    if (egui_chip_close_rect(ctx, chip, &cr)) {
        egui_input_pointer_move(ctx, (int16_t)((cr.x1 + cr.x2) / 2),
                                (int16_t)((cr.y1 + cr.y2) / 2));
    }
    GuiRect bcr = {0, 0, 0, 0};
    if (egui_breadcrumb_item_rect(ctx, bc, 2u, &bcr)) {
        egui_input_pointer_move(ctx, (int16_t)((bcr.x1 + bcr.x2) / 2),
                                (int16_t)((bcr.y1 + bcr.y2) / 2));
        egui_input_touch(ctx, (int16_t)((bcr.x1 + bcr.x2) / 2), (int16_t)((bcr.y1 + bcr.y2) / 2),
                         true);
        egui_input_touch(ctx, (int16_t)((bcr.x1 + bcr.x2) / 2), (int16_t)((bcr.y1 + bcr.y2) / 2),
                         false);
    }
    GuiRect pgr = {0, 0, 0, 0};
    if (egui_pagination_btn_rect(ctx, pg, -1, &pgr)) {
        egui_input_touch(ctx, (int16_t)((pgr.x1 + pgr.x2) / 2), (int16_t)((pgr.y1 + pgr.y2) / 2),
                         true);
        egui_input_touch(ctx, (int16_t)((pgr.x1 + pgr.x2) / 2), (int16_t)((pgr.y1 + pgr.y2) / 2),
                         false);
    }

    static const GuiCmdItem cmds[10] = {
        {"Open", "Ctrl+O", "open", 1u},   {"Save", "Ctrl+S", "save", 2u},
        {"Close", "Ctrl+W", "close", 3u}, {"Diff", "Alt+D", "diff", 4u},
        {"Find", "Ctrl+F", "find", 5u},   {"Run", "F5", "run", 6u},
        {"Test", "F8", "test", 7u},       {"Theme", "Alt+T", "theme", 8u},
        {"Format", "Alt+F", "fmt", 9u},   {"Help", "F1", "help", 10u}};
    egui_cmdpalette_open(ctx, cmds, 10u, "Search...", NULL, NULL);
    egui_input_text(ctx, "th");
    GuiRect cmr = {0, 0, 0, 0};
    if (egui_cmdpalette_item_rect(ctx, 0u, &cmr)) {
        egui_input_pointer_move(ctx, (int16_t)((cmr.x1 + cmr.x2) / 2),
                                (int16_t)((cmr.y1 + cmr.y2) / 2));
        cap_clear(0u);
        egui_render_frame(ctx, g_tile_ptrs);
        egui_input_touch(ctx, (int16_t)((cmr.x1 + cmr.x2) / 2), (int16_t)((cmr.y1 + cmr.y2) / 2),
                         true);
        egui_input_touch(ctx, (int16_t)((cmr.x1 + cmr.x2) / 2), (int16_t)((cmr.y1 + cmr.y2) / 2),
                         false);
    }
    egui_cmdpalette_close(ctx);

    /* Removing open drawer/popover cleans up overlay pointers safely */
    egui_drawer_open(ctx, drw, EGUI_DRAWER_RIGHT, 100, true, NULL);
    egui_remove_node(ctx, drw);
    CHECK(!egui_drawer_is_open(ctx));
    egui_popover_open(ctx, pop, anchor, EGUI_POPOVER_BOTTOM, NULL);
    egui_remove_node(ctx, pop);
    CHECK(!egui_popover_is_open(ctx));

    free(ctx);
}

static void test_desktop_async_spsc_concurrency(void)
{
    GuiWorkerEvent slots[16];
    GuiWorkerQueue q;
    GuiCancelToken cancel;

    /* Init guards & chunked API coverage on Desktop */
    CHECK(!egui_worker_queue_init(NULL, slots, 16u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 3u, NULL, NULL));
    g_desk_wake_cnt = 0u;
    CHECK(egui_worker_queue_init(&q, slots, 16u, desk_wake_cb, NULL));
    CHECK(egui_worker_queue_is_empty(&q));
    CHECK(egui_worker_queue_free(&q) == 16u);

    static const char k_utf8[] = "Desktop async \xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x9A\x80 chunked "
                                 "push verification payload "
                                 "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ012"
                                 "3456789";
    CHECK(egui_worker_queue_push_chunked(&q, 1u, EGUI_WORKER_EV_TEXT_DELTA, 0u, 0, NULL, 0u) == 0u);
    CHECK(egui_worker_queue_wake_count(&q) == 1u);
    CHECK(g_desk_wake_cnt == 1u);
    uint32_t pushed = egui_worker_queue_push_chunked(&q, 2u, EGUI_WORKER_EV_TEXT_DELTA, 0u, 0,
                                                     k_utf8, (uint32_t)(sizeof(k_utf8) - 1u));
    CHECK(pushed == (uint32_t)(sizeof(k_utf8) - 1u));
    CHECK(!egui_worker_queue_is_empty(&q));
    CHECK(egui_worker_queue_free(&q) < 16u);

    /* Fill remaining slots to test is_full + dropped */
    GuiWorkerEvent fill_ev;
    memset(&fill_ev, 0, sizeof(fill_ev));
    fill_ev.kind = EGUI_WORKER_EV_STATUS;
    while (!egui_worker_queue_is_full(&q)) {
        CHECK(egui_worker_queue_push(&q, &fill_ev));
    }
    CHECK(!egui_worker_queue_push(&q, &fill_ev));
    CHECK(egui_worker_queue_dropped(&q) == 1u);
    egui_worker_queue_reset(&q);
    CHECK(egui_worker_queue_is_empty(&q));
    CHECK(egui_worker_queue_init(&q, slots, 16u, NULL, NULL));

    egui_cancel_init(&cancel);
    CHECK(!egui_cancel_is_requested(&cancel));

    DeskProducerArg pa = {&q, &cancel, 0u, 0u};
    DeskConsumerState cs = {2166136261u, 0u, false, true};

    egui_test_thread_t th;
    int rc = egui_test_thread_create(&th, desk_producer_thread, &pa);
    CHECK(rc == 0);
    if (rc == 0) {
        while (!cs.done) {
            uint32_t cnt = egui_worker_queue_count(&q);
            CHECK(cnt <= 16u);
            (void)egui_worker_queue_poll(&q, 4u, desk_consumer_on_ev, &cs);
        }
        egui_test_thread_join(&th);
        CHECK(egui_cancel_is_requested(&cancel));
        egui_cancel_reset(&cancel);
        CHECK(!egui_cancel_is_requested(&cancel));
        CHECK(cs.tail_ok);
        CHECK(cs.total_bytes == pa.total_bytes && cs.checksum == pa.checksum);
    }
}

#ifdef EGUI_USE_FREETYPE
static void test_desktop_freetype_deep(void)
{
    EguiFtEngine *bad_ft = egui_ft_create("/nonexistent/primary.ttf", "/nonexistent/cjk.ttf");
    if (bad_ft) egui_ft_destroy(bad_ft);

    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    if (!ft) return;

    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL && fb->caret_x != NULL && fb->hit_byte != NULL && fb->paint != NULL);
    if (!fb) {
        egui_ft_destroy(ft);
        return;
    }

    /* Kerning, caret_x, hit_byte across ASCII, CJK, emoji, bold, mono, and edge target_x */
    const uint8_t sizes[3] = {14u, (uint8_t)(16u | EGUI_FONT_BOLD),
                              (uint8_t)(14u | EGUI_FONT_MONO)};
    static const char *const samples[4] = {"", "AVATAR To We",
                                           "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95",
                                           "\xF0\x9F\x9A\x80\xEE\x80\x80?"};
    for (size_t si = 0u; si < 3u; si++) {
        for (size_t ti = 0u; ti < 4u; ti++) {
            const char *s = samples[ti];
            uint16_t len = (uint16_t)strlen(s);
            int16_t cx0 = fb->caret_x(fb->user, s, 0u, sizes[si]);
            int16_t cx_end = fb->caret_x(fb->user, s, len, sizes[si]);
            CHECK(cx0 == 0 && cx_end >= 0);
            uint16_t hb_neg = fb->hit_byte(fb->user, s, -10, sizes[si]);
            uint16_t hb_mid = fb->hit_byte(fb->user, s, (int16_t)(cx_end / 2), sizes[si]);
            uint16_t hb_far = fb->hit_byte(fb->user, s, 10000, sizes[si]);
            CHECK(hb_neg == 0u && hb_mid <= len && hb_far == len);
        }
    }

    /* Paint clipping edges, semi-transparent alpha, synthetic bold CJK, missing glyph, and 2-way
     * LRU eviction */
    const int16_t tw = 48;
    const int16_t th = 28;
    GuiColor *tbuf = (GuiColor *)calloc((size_t)tw * (size_t)th, sizeof(GuiColor));
    CHECK(tbuf != NULL);
    if (tbuf) {
        GuiRect tile = {0, 0, (int16_t)(tw - 1), (int16_t)(th - 1)};
        GuiRect clip = {2, 2, (int16_t)(tw - 3), (int16_t)(th - 3)};
        fb->paint(fb->user, tbuf, tw, &tile, &clip, -20, 18, "ClipLeftRight", 14u, 0x802563EBu);
        fb->paint(fb->user, tbuf, tw, &tile, &clip, 4, -8, "ClipTop", 14u, 0xFFFFFFFFu);
        fb->paint(fb->user, tbuf, tw, &tile, &clip, 4, 40, "ClipBot", 14u, 0xFFFFFFFFu);
        fb->paint(fb->user, tbuf, tw, &tile, &clip, 4, 18, "ZeroAlpha", 14u, 0x00FFFFFFu);
        fb->paint(fb->user, tbuf, tw, &tile, &clip, 4, 18, "\xE4\xB8\xAD\xEE\x80\x80",
                  (uint8_t)(16u | EGUI_FONT_BOLD), 0xFFFFFFFFu);
        fb->paint(fb->user, tbuf, tw, &tile, &clip, 4, 18, "\xEE\x80\x80",
                  (uint8_t)(14u | EGUI_FONT_MONO), 0xFFFFFFFFu);

        const uint8_t lru_px[4] = {11u, 13u, 17u, 19u};
        for (size_t pi = 0u; pi < 4u; pi++) {
            fb->paint(fb->user, tbuf, tw, &tile, &clip, 2, 20,
                      "!\"#$%&'()*+,-./"
                      "0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
                      "abcdefghijklmnopqrstuvwxyz{|}~",
                      lru_px[pi], 0xFFFFFFFFu);
        }
        free(tbuf);
    }

    egui_ft_destroy(ft);
}
#endif

static void test_desktop_layout_and_docview_md_deep(void)
{
    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PX, {.i16 = 320}}, /* 0..4: screen */
        {PROP_HEIGHT, UNIT_PX, {.i16 = 240}},
        {PROP_PAD, UNIT_PX, {.i16 = 8}},
        {PROP_GAP, UNIT_PX, {.i16 = 6}},
        {PROP_OVERFLOW, UNIT_RAW, {.u16 = OVERFLOW_SCROLL}},

        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}}, /* 5..11: wrap row */
        {PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW}},
        {PROP_FLEX_WRAP, UNIT_RAW, {.u16 = FLEX_WRAP}},
        {PROP_JUSTIFY, UNIT_RAW, {.u16 = ALIGN_BETWEEN}},
        {PROP_ALIGN, UNIT_RAW, {.u16 = ALIGN_STRETCH}},
        {PROP_GAP, UNIT_PX, {.i16 = 6}},
        {PROP_MIN_WIDTH, UNIT_PCT, {.i16 = 50}},

        {PROP_WIDTH, UNIT_PCT, {.i16 = 40}}, /* 12..16: child with pct max/min */
        {PROP_HEIGHT, UNIT_PX, {.i16 = 24}},
        {PROP_MAX_WIDTH, UNIT_PCT, {.i16 = 45}},
        {PROP_MIN_WIDTH, UNIT_PX, {.i16 = 60}},
        {PROP_FLEX_GROW, UNIT_RAW, {.i16 = 1}},

        {PROP_POSITION, UNIT_RAW, {.u16 = POS_ABSOLUTE}}, /* 17..21: abs */
        {PROP_LEFT, UNIT_PX, {.i16 = 14}},
        {PROP_TOP, UNIT_PX, {.i16 = 12}},
        {PROP_WIDTH, UNIT_PX, {.i16 = 80}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 24}},
    };
    static const CssRule rules[] = {
        {0x0010u, TAG_BOX, 0u, 0x0001u, 0, 5u},
        {0x0011u, TAG_BOX, 0u, 0x0002u, 5, 7u},
        {0x0012u, TAG_BTN, 0u, 0x0004u, 12, 5u},
        {0x0013u, TAG_LABEL, 0u, 0x0008u, 17, 5u},
    };
    static const GuiStylesheet sheet = {rules, 4u, props};

    GuiCtx *ctx = (GuiCtx *)calloc(1u, sizeof(GuiCtx));
    CHECK(ctx != NULL);
    if (!ctx) return;

    egui_init(ctx, make_hal(640, 480), &sheet);
    egui_set_font(ctx, &g_font_ui);
    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx row = egui_add_node(ctx, root, TAG_BOX, 0x0002u);
    for (int i = 0; i < 5; i++) {
        GuiIdx b = egui_add_node(ctx, row, TAG_BTN, 0x0004u);
        egui_set_text(ctx, b, "Item");
    }
    GuiIdx abs_lbl = egui_add_node(ctx, root, TAG_LABEL, 0x0008u);
    egui_set_text(ctx, abs_lbl, "Abs");

    int16_t mw = 0, mh = 0;
    egui_measure(ctx, row, &mw, &mh);
    CHECK(mw > 0 && mh > 0);
    egui_layout(ctx);
    CHECK(ctx->nodes[abs_lbl].x == 14 && ctx->nodes[abs_lbl].y == 12);
    egui_layout_subtree(ctx, row);

    /* Full Markdown document + selection copy on Desktop */
    egui_init(ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);
    root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(ctx, root, TAG_DOCVIEW, CLS_BODY);
    egui_set_size(ctx, dv, 520, 360);

    static const char k_md[] = "# Heading 1\n## Heading 2\n### Heading 3\n#### Heading 4\n\n"
                               "---\n\n"
                               "> Outer quote\n> > Inner quote\n\n"
                               "- bullet one\n  - nested bullet\n1. ordered one\n2. ordered two\n\n"
                               "Paragraph with **bold**, *italic*, `inline`, ~~strike~~, and "
                               "[link](https://example.com).\n\n"
                               "```c\nint add(int a, int b) { return a + b; }\n```\n\n"
                               "```diff\n--- a/f.c\n+++ b/f.c\n@@ -1 +1 @@\n-old\n+new\n```\n\n"
                               "| Left | Center | Right |\n| :--- | :---: | ---: |\n| a | b | c "
                               "|\n| 1 | 2 | 3 |\n";
    static GuiDocBlock blocks[32];
    uint32_t bc = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), blocks, 32u);
    CHECK(bc >= 8u);
    CHECK(egui_docview_set_blocks(ctx, dv, blocks, bc));
    egui_layout(ctx);
    egui_docview_set_selection(ctx, dv, 0u, 0u, 4u, 8u);
    char copy_buf[256] = "";
    uint32_t copied = egui_docview_copy_selection(ctx, dv, copy_buf, (uint32_t)sizeof(copy_buf));
    CHECK(copied > 0u);
    egui_docview_clear_selection(ctx, dv);
    cap_clear(0u);
    egui_render_frame(ctx, g_tile_ptrs);

    free(ctx);
}

static void test_desktop_range_and_keyboard_deep(void)
{
    GuiCtx *ctx = (GuiCtx *)calloc(1u, sizeof(GuiCtx));
    CHECK(ctx != NULL);
    if (!ctx) return;

    egui_init(ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);
    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    GuiIdx sl = egui_add_node(ctx, root, TAG_SLIDER, 0u);
    egui_set_size(ctx, sl, 220, 28);
    egui_set_range(ctx, sl, 0, 100, 20, 5);
    CHECK(egui_slider_set_dual(ctx, sl, 20, 80));
    egui_slider_set_values(ctx, sl, 25, 75);
    int16_t lo = 0, hi = 0;
    CHECK(egui_slider_get_values(ctx, sl, &lo, &hi) && lo == 25 && hi == 75);

    GuiIdx sb = egui_add_node(ctx, root, TAG_SPINBOX, 0u);
    egui_set_size(ctx, sb, 140, 30);
    egui_set_range(ctx, sb, 0, 10, 5, 2);

    char in_buf[32] = "";
    GuiIdx inp = egui_add_node(ctx, root, TAG_INPUT, 0u);
    egui_set_size(ctx, inp, 180, 28);
    egui_input_bind(ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "kb");

    GuiIdx kb = egui_add_node(ctx, root, TAG_KEYBOARD, 0u);
    egui_set_size(ctx, kb, 320, 160);
    egui_keyboard_configure(ctx, kb, EGUI_KB_UPPER, inp);

    egui_layout(ctx);

    /* Dual slider drag both thumbs */
    int16_t sl_y = (int16_t)(ctx->nodes[sl].y + ctx->nodes[sl].h / 2);
    int16_t lo_x = (int16_t)(ctx->nodes[sl].x + ctx->nodes[sl].w / 4);
    int16_t hi_x = (int16_t)(ctx->nodes[sl].x + (ctx->nodes[sl].w * 3) / 4);
    egui_input_touch(ctx, lo_x, sl_y, true);
    egui_input_pointer_move(ctx, (int16_t)(lo_x + 30), sl_y);
    egui_input_touch(ctx, (int16_t)(lo_x + 30), sl_y, false);
    egui_input_touch(ctx, hi_x, sl_y, true);
    egui_input_pointer_move(ctx, (int16_t)(hi_x - 30), sl_y);
    egui_input_touch(ctx, (int16_t)(hi_x - 30), sl_y, false);
    CHECK(egui_slider_get_values(ctx, sl, &lo, &hi) && lo <= hi);

    /* Spinbox hover & +/- button clicks */
    int16_t sb_y = (int16_t)(ctx->nodes[sb].y + ctx->nodes[sb].h / 2);
    int16_t minus_x = (int16_t)(ctx->nodes[sb].x + 12);
    int16_t plus_x = (int16_t)(ctx->nodes[sb].x + ctx->nodes[sb].w - 12);
    egui_input_pointer_move(ctx, plus_x, sb_y);
    egui_input_touch(ctx, plus_x, sb_y, true);
    egui_input_touch(ctx, plus_x, sb_y, false);
    CHECK(egui_get_value(ctx, sb) == 7);
    egui_input_pointer_move(ctx, minus_x, sb_y);
    egui_input_touch(ctx, minus_x, sb_y, true);
    egui_input_touch(ctx, minus_x, sb_y, false);
    CHECK(egui_get_value(ctx, sb) == 5);

    /* Keyboard all 4 modes + auto-lower touch press */
    GuiRect kr = {0, 0, 0, 0};
    if (egui_keyboard_key_rect(ctx, kb, 0u, 0u, &kr)) {
        int16_t kx = (int16_t)((kr.x1 + kr.x2) / 2);
        int16_t ky = (int16_t)((kr.y1 + kr.y2) / 2);
        egui_input_pointer_move(ctx, kx, ky);
        egui_input_touch(ctx, kx, ky, true);
        egui_input_touch(ctx, kx, ky, false);
        CHECK(egui_keyboard_get_mode(ctx, kb) == EGUI_KB_LOWER);
        CHECK(in_buf[0] != '\0');
    }
    static const GuiKeyboardMode modes[4] = {EGUI_KB_LOWER, EGUI_KB_UPPER, EGUI_KB_SYMBOLS,
                                             EGUI_KB_NUMPAD};
    for (int mi = 0; mi < 4; mi++) {
        egui_keyboard_set_mode(ctx, kb, modes[mi]);
        cap_clear(0u);
        egui_render_frame(ctx, g_tile_ptrs);
    }

    free(ctx);
}

static void test_desktop_memory_safety(void)
{
    /* 1. 32-bit shadow, AA rrect, AA circle & image overflow/canary hardening */
    GuiColor guard_buf[32];
    const GuiColor k_canary = 0xCAFEBABEu;
    for (int i = 0; i < 32; i++)
        guard_buf[i] = k_canary;
    GuiColor *work = &guard_buf[12];
    GuiRect small_tile = {10, 20, 13, 21};
    GuiRect huge_clip = {-100, -100, 500, 500};

    egui_draw_shadow_rrect(work, 0, &small_tile, &huge_clip, small_tile, 8u, 3u);
    egui_draw_shadow_rrect(work, 4, &small_tile, &huge_clip, (GuiRect){32750, 32750, 32767, 32767},
                           255u, 3u);
    egui_draw_shadow_rrect(work, 4, &small_tile, &huge_clip,
                           (GuiRect){-10000, -10000, 25000, 25000}, 255u, 3u);
    egui_draw_rrect(work, 0, &small_tile, &huge_clip, small_tile, 8u, 0xCC112233u);
    egui_draw_rrect(work, 4, &small_tile, &huge_clip, (GuiRect){-10000, -10000, 25000, 25000}, 255u,
                    0xCC112233u);
    egui_draw_rrect_border(work, 4, &small_tile, &huge_clip,
                           (GuiRect){-10000, -10000, 25000, 25000}, 255u, 4u, 0xCC445566u);
    egui_draw_circle(work, 4, &small_tile, &huge_clip, 10, 20, 12000, 0xCC778899u, false);
    egui_draw_circle(work, 0, &small_tile, &huge_clip, 10, 20, 5, 0xCC778899u, true);
    static const uint32_t img32[4] = {0xFF112233u, 0x80445566u, 0xFFFFFFFFu, 0x00000000u};
    GuiImage gimg = {2u, 2u, EGUI_IMG_ARGB8888, 0u, img32};
    egui_draw_image(work, 0, &small_tile, &huge_clip, 10, 20, &gimg, 0u);
    egui_draw_image(work, 4, &small_tile, &huge_clip, 32767, 32767, &gimg, 0u);
    for (int i = 0; i < 12; i++)
        CHECK(guard_buf[i] == k_canary);
    for (int i = 20; i < 32; i++)
        CHECK(guard_buf[i] == k_canary);

    /* 2. HiDPI image & DocView tight selection copy / FreeType stride <= 0 */
    GuiCtx *ctx = (GuiCtx *)calloc(1, sizeof(*ctx));
    CHECK(ctx != NULL);
    if (!ctx) return;
    egui_init(ctx, make_hal(320, 240), &g_pc_light_sheet);
    egui_set_font(ctx, &g_font_ui);
    egui_set_dpi_scale(ctx, 512u);

    GuiIdx root = egui_add_node(ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx im = egui_add_node(ctx, root, TAG_IMAGE, 0u);
    egui_image_set(ctx, im, &gimg);
    egui_set_size(ctx, im, 2, 2);

    GuiDocBlock dbs[2];
    memset(dbs, 0, sizeof(dbs));
    dbs[0].kind = EGUI_DOC_PARAGRAPH;
    dbs[0].id = 1u;
    dbs[0].text = NULL;
    dbs[0].text_len = 0u;
    dbs[1].kind = EGUI_DOC_PARAGRAPH;
    dbs[1].id = 2u;
    dbs[1].text = "Hello\nWorld";
    dbs[1].text_len = 11u;
    GuiIdx dv = egui_add_node(ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(ctx, dv, 200, 100);
    CHECK(egui_docview_set_blocks(ctx, dv, dbs, 2u));
    egui_layout(ctx);
    ctx->nodes[im].x = 319;
    ctx->nodes[im].y = 239;
    egui_docview_set_selection(ctx, dv, 1u, 0u, 1u, 11u);
    char copy_tiny[6];
    uint32_t copied = egui_docview_copy_selection(ctx, dv, copy_tiny, (uint16_t)sizeof(copy_tiny));
    CHECK(copied == 5u && copy_tiny[5] == '\0');
    cap_clear(0u);
    egui_render_frame(ctx, g_tile_ptrs);

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create(NULL, NULL);
    if (ft) {
        const GuiFontBackend *fb = egui_ft_backend(ft);
        CHECK(fb != NULL && fb->paint != NULL);
        if (fb && fb->paint) {
            for (int i = 0; i < 32; i++)
                guard_buf[i] = k_canary;
            fb->paint(fb->user, work, 0, &small_tile, &huge_clip, 10, 20, "AB", 14u, 0xFF000000u);
            fb->paint(fb->user, work, 4, &small_tile, &huge_clip, 32750, 20, "AB", 14u,
                      0xFF000000u);
            for (int i = 0; i < 12; i++)
                CHECK(guard_buf[i] == k_canary);
            for (int i = 20; i < 32; i++)
                CHECK(guard_buf[i] == k_canary);
        }
        egui_ft_destroy(ft);
    }
#endif
    free(ctx);
}

void run_desktop_coverage_tests(void)
{
    test_desktop_keyboard_dispatch_coverage();
    test_desktop_vector_font_and_ft_dpi();
#ifdef EGUI_USE_FREETYPE
    test_desktop_freetype_deep();
#endif
    test_desktop_datepicker_nav_overlays_and_reentrancy();
    test_desktop_overlays_palette_combobox_nav_deep();
    test_desktop_layout_and_docview_md_deep();
    test_desktop_range_and_keyboard_deep();
    test_desktop_async_spsc_concurrency();
    test_desktop_memory_safety();
}
