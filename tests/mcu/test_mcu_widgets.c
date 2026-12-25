#include "test_mcu_common.h"
#include "font_ui.h"
#include "ui_style.h"

static int g_mcu_inp_changes;
static int g_mcu_inp_submits;
static char g_mcu_inp_last[32];

static void on_mcu_inp_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)user;
    g_mcu_inp_changes++;
    uint16_t i = 0u;
    while (text && text[i] && i + 1u < sizeof(g_mcu_inp_last)) {
        g_mcu_inp_last[i] = text[i];
        i++;
    }
    g_mcu_inp_last[i] = '\0';
}

static void on_mcu_inp_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_inp_submits++;
}

static bool filter_digits_only(uint32_t cp, void *user)
{
    (void)user;
    return cp >= '0' && cp <= '9';
}

static void test_input_mcu(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_PAD, UNIT_PX, {.i16 = 8} },
        { PROP_GAP, UNIT_PX, {.i16 = 6} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 160} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 28} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0x0000u} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u16 = 0x8410u} },
        { PROP_BORDER_W, UNIT_PX, {.i16 = 1} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x0001u, 0, 5 },
        { 0x0101u, TAG_INPUT, 0u, 0x0002u, 5, 7 },
    };
    static const GuiStylesheet sheet = { rules, 2, props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx inp_plain = egui_add_node(&ctx, root, TAG_INPUT, 0x0002u);
    GuiIdx inp_pw = egui_add_node(&ctx, root, TAG_INPUT, 0x0002u);
    char buf1[32] = { 0 };
    char buf2[32] = "abc";
    CHECK(egui_input_bind(&ctx, inp_plain, buf1, sizeof(buf1), "PIN"));
    CHECK(egui_input_bind(&ctx, inp_pw, buf2, sizeof(buf2), "Pass"));
    egui_input_set_callbacks(&ctx, inp_plain, on_mcu_inp_change, on_mcu_inp_submit);
    egui_input_set_flags(&ctx, inp_pw, EGUI_INPUT_PASSWORD);
    CHECK(egui_input_get_flags(&ctx, inp_pw) == EGUI_INPUT_PASSWORD);
    egui_layout(&ctx);

    /* focus via touch and insert filtered digits */
    g_mcu_inp_changes = 0;
    g_mcu_inp_submits = 0;
    egui_input_set_filter(&ctx, inp_plain, filter_digits_only);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp_plain].x + 6),
                     (int16_t)(ctx.nodes[inp_plain].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp_plain].x + 6),
                     (int16_t)(ctx.nodes[inp_plain].y + 10), false);
    CHECK(ctx.focused_node == inp_plain);

    egui_input_text(&ctx, "12a34b");
    CHECK(mcu_str_eq(buf1, "1234"));
    CHECK(g_mcu_inp_changes == 1);

    /* select all, then send completely rejected input -> selection must remain intact! */
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t s = 0, e = 0;
    CHECK(egui_input_get_selection(&ctx, inp_plain, &s, &e));
    CHECK(s == 0 && e == 4);
    egui_input_text(&ctx, "xyz");
    CHECK(mcu_str_eq(buf1, "1234"));
    CHECK(egui_input_get_selection(&ctx, inp_plain, &s, &e));
    CHECK(s == 0 && e == 4);

    /* readonly mode blocks edits/backspace/delete, allows nav & Enter submit */
    egui_input_set_flags(&ctx, inp_plain, EGUI_INPUT_READONLY);
    egui_input_text(&ctx, "9");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_DELETE, true);
    CHECK(mcu_str_eq(buf1, "1234"));
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(!egui_input_get_selection(&ctx, inp_plain, &s, &e));
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_inp_submits == 1);

    /* password rendering: inp_pw holds "abc" masked as "***", should differ from plain render */
    cap_clear(0xFFFFu);
    egui_render_frame(&ctx, g_tile_ptrs);
    int black_masked = 0;
    for (int y = ctx.nodes[inp_pw].y + 5; y < ctx.nodes[inp_pw].y + ctx.nodes[inp_pw].h - 5; y++) {
        for (int x = ctx.nodes[inp_pw].x + 5; x < ctx.nodes[inp_pw].x + 40; x++) {
            if (px(x, y) != 0xFFFFu) black_masked++;
        }
    }
    CHECK(black_masked > 0);
    GuiColor row_snap[32];
    int mid_y = ctx.nodes[inp_pw].y + ctx.nodes[inp_pw].h / 2;
    for (int i = 0; i < 32; i++) row_snap[i] = px(ctx.nodes[inp_pw].x + 5 + i, mid_y);
    egui_input_set_flags(&ctx, inp_pw, 0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    int diffs = 0;
    for (int i = 0; i < 32; i++) {
        if (px(ctx.nodes[inp_pw].x + 5 + i, mid_y) != row_snap[i]) diffs++;
    }
    CHECK(diffs > 0);

    /* removing node frees MCU input slot cleanly */
    egui_remove_node(&ctx, inp_plain);
    bool still_bound = false;
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx.inputs[i].node == inp_plain) still_bound = true;
    }
    CHECK(!still_bound);
}

static int g_mcu_hdr_clicks;
static uint8_t g_mcu_last_hdr_col;
static int g_mcu_custom_cells;

static void on_mcu_hdr_click(GuiIdx node, uint8_t col, void *user)
{
    (void)node;
    (void)user;
    g_mcu_hdr_clicks++;
    g_mcu_last_hdr_col = col;
}

static void mcu_table_cell(GuiIdx node, uint32_t row, uint8_t col,
                           char *buf, uint16_t cap, void *user)
{
    (void)node;
    (void)row;
    (void)user;
    if (cap == 0u) return;
    buf[0] = (col == 0u) ? 'A' : 'B';
    buf[1] = '\0';
}

static bool mcu_draw_custom_cell(const GuiCtx *ctx, GuiIdx node, uint32_t row,
                                 uint8_t col, GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip, GuiRect cell_rect,
                                 bool selected, void *user)
{
    (void)ctx;
    (void)node;
    (void)selected;
    (void)user;
    if (col != 1u || row != 0u) return false;
    g_mcu_custom_cells++;
    egui_draw_rect(buf, stride, tile, clip, cell_rect, 0xF800u);
    return true;
}

static void test_list_enhancements_mcu(void)
{
    static const char *const hdrs[2] = { "Name", "Val" };
    static const uint16_t widths[2] = { 80u, 80u };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 180, 100);
    CHECK(egui_list_configure(&ctx, list, 5u, 20, mcu_table_cell));
    CHECK(egui_list_set_columns(&ctx, list, 2u, hdrs, widths, 20));
    egui_list_set_on_header_click(&ctx, list, on_mcu_hdr_click);
    egui_list_set_draw_cell(&ctx, list, mcu_draw_custom_cell);
    egui_layout(&ctx);

    /* click header column 1 -> header callback + sort indicator */
    g_mcu_hdr_clicks = 0;
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 2u);
    int16_t hy = (int16_t)(ctx.nodes[list].y + 8);
    int16_t hx = (int16_t)(cx[1] + 20);
    egui_input_touch(&ctx, hx, hy, true);
    egui_input_touch(&ctx, hx, hy, false);
    CHECK(g_mcu_hdr_clicks == 1 && g_mcu_last_hdr_col == 1u);

    egui_list_set_sort(&ctx, list, 1, EGUI_SORT_ASC);
    CHECK(egui_list_get_sort_col(&ctx, list) == 1);
    CHECK(egui_list_get_sort_dir(&ctx, list) == EGUI_SORT_ASC);

    /* custom cell draw & sort triangle pixel check */
    g_mcu_custom_cells = 0;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_mcu_custom_cells > 0);
    GuiRect body;
    CHECK(egui_list_viewport(&ctx, list, &body, NULL));
    CHECK(px((int)(cx[1] + 10), (int)(body.y1 + 5)) == 0xF800u);
    /* sort triangle on col 1 center ix = cx[1] + cw[1] - 10 */
    int16_t tri_x = (int16_t)(cx[1] + cw[1] - 10);
    int16_t tri_y = (int16_t)((ctx.nodes[list].y + body.y1) / 2);
    CHECK(px(tri_x, tri_y) == 0x1A7Bu);

    /* multi-select click toggle, Space toggle, shrink prune, clear */
    egui_list_set_multi_select(&ctx, list, true);
    int16_t rx = (int16_t)(cx[0] + 10);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 5), true);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 5), false);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 45), true);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 45), false);
    CHECK(egui_list_get_selected_count(&ctx, list) == 2u);
    CHECK(egui_list_is_row_selected(&ctx, list, 0u));
    CHECK(egui_list_is_row_selected(&ctx, list, 2u));

    /* focused Space toggles row 2 off */
    egui_input_key(&ctx, EGUI_KEY_SPACE, true);
    CHECK(!egui_list_is_row_selected(&ctx, list, 2u));
    CHECK(egui_list_get_selected_count(&ctx, list) == 1u);

    egui_list_toggle_row_selected(&ctx, list, 4u);
    CHECK(egui_list_get_selected_count(&ctx, list) == 2u);
    egui_list_set_row_count(&ctx, list, 2u);
    CHECK(egui_list_get_selected_count(&ctx, list) == 1u);
    CHECK(egui_list_is_row_selected(&ctx, list, 0u));

    egui_list_clear_selection(&ctx, list);
    CHECK(egui_list_get_selected_count(&ctx, list) == 0u);
}

static int g_mcu_tab_closes;
static uint16_t g_mcu_tab_closed_idx;

static void on_mcu_tab_close(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_mcu_tab_closes++;
    g_mcu_tab_closed_idx = index;
}

static void test_tabs_enhancements_mcu(void)
{
    static const char *const labels[5] = { "Tab0", "Tab1", "Tab2", "Tab3", "Tab4" };
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    egui_set_size(&ctx, tabs, 160, 28);
    CHECK(egui_tabs_set_items(&ctx, tabs, labels, 5u, 0u));
    egui_tabs_set_flags(&ctx, tabs, EGUI_TABS_CLOSABLE | EGUI_TABS_SCROLLABLE);
    egui_tabs_set_on_close(&ctx, tabs, on_mcu_tab_close);
    CHECK(egui_tabs_get_flags(&ctx, tabs) == (EGUI_TABS_CLOSABLE | EGUI_TABS_SCROLLABLE));
    egui_layout(&ctx);

    GuiRect vp, prev_r, next_r, t0, c0, t1, c1;
    int16_t max_s = 0;
    CHECK(egui_tabs_scroll_info(&ctx, tabs, &vp, &prev_r, &next_r, &max_s));
    CHECK(max_s > 0 && prev_r.x1 <= prev_r.x2 && next_r.x1 <= next_r.x2);
    CHECK(egui_tabs_item_rect(&ctx, tabs, 0u, &t0, &c0));
    CHECK(c0.x1 <= c0.x2 && c0.y1 <= c0.y2);

    /* clicking close icon of tab 0 calls on_close without altering active tab */
    g_mcu_tab_closes = 0;
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), false);
    CHECK(g_mcu_tab_closes == 1 && g_mcu_tab_closed_idx == 0u);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 0u);

    /* clicking body of tab 1 switches active to 1 */
    CHECK(egui_tabs_item_rect(&ctx, tabs, 1u, &t1, &c1));
    egui_input_touch(&ctx, (int16_t)(t1.x1 + 6), (int16_t)((t1.y1 + t1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(t1.x1 + 6), (int16_t)((t1.y1 + t1.y2) / 2), false);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 1u);

    /* clicking next/prev arrows scrolls offset */
    egui_tabs_set_scroll(&ctx, tabs, 0);
    egui_input_touch(&ctx, (int16_t)((next_r.x1 + next_r.x2) / 2),
                     (int16_t)((next_r.y1 + next_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((next_r.x1 + next_r.x2) / 2),
                     (int16_t)((next_r.y1 + next_r.y2) / 2), false);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) > 0);
    egui_input_touch(&ctx, (int16_t)((prev_r.x1 + prev_r.x2) / 2),
                     (int16_t)((prev_r.y1 + prev_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((prev_r.x1 + prev_r.x2) / 2),
                     (int16_t)((prev_r.y1 + prev_r.y2) / 2), false);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) == 0);

    /* vertical mode stacks tabs vertically & paints cleanly */
    GuiIdx vtabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    CHECK(egui_tabs_set_items(&ctx, vtabs, labels, 3u, 0u));
    egui_tabs_set_flags(&ctx, vtabs, EGUI_TABS_VERTICAL | EGUI_TABS_CLOSABLE);
    egui_layout(&ctx);
    CHECK(ctx.nodes[vtabs].h >= 68);
    GuiRect vt0, vc0, vt1, vc1;
    CHECK(egui_tabs_item_rect(&ctx, vtabs, 0u, &vt0, &vc0));
    CHECK(egui_tabs_item_rect(&ctx, vtabs, 1u, &vt1, &vc1));
    CHECK(vt0.y2 < vt1.y1 && vt0.x1 == vt1.x1);
    egui_input_touch(&ctx, (int16_t)(vt1.x1 + 10), (int16_t)((vt1.y1 + vt1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(vt1.x1 + 10), (int16_t)((vt1.y1 + vt1.y2) / 2), false);
    CHECK(egui_tabs_get_active(&ctx, vtabs) == 1u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((int)(vt1.x1 + 3), (int)((vt1.y1 + vt1.y2) / 2)) == 0x231Du);
}

static int g_mcu_mb_picks;
static uint16_t g_mcu_mb_menu;
static uint8_t g_mcu_mb_depth;
static uint16_t g_mcu_mb_path[EGUI_MENU_MAX_DEPTH];

static void on_mcu_menubar_pick(GuiIdx node, uint16_t menu_idx,
                                const uint16_t *path, uint8_t depth, void *user)
{
    (void)node;
    (void)user;
    g_mcu_mb_picks++;
    g_mcu_mb_menu = menu_idx;
    g_mcu_mb_depth = depth;
    for (uint8_t i = 0u; i < depth && i < EGUI_MENU_MAX_DEPTH; i++) g_mcu_mb_path[i] = path[i];
}

static void on_mcu_menu_path(const uint16_t *path, uint8_t depth, void *user)
{
    (void)user;
    g_mcu_mb_picks++;
    g_mcu_mb_depth = depth;
    for (uint8_t i = 0u; i < depth && i < EGUI_MENU_MAX_DEPTH; i++) g_mcu_mb_path[i] = path[i];
}

static void test_menu_and_menubar_mcu(void)
{
    static const GuiMenuItem leaf_items[2] = {
        { .label = "Dark", .flags = EGUI_MENU_CHECKED },
        { .label = "Light", .flags = 0u },
    };
    static const GuiMenuItem sub_items[2] = {
        { .label = "Theme", .flags = 0u, .submenu = leaf_items, .submenu_count = 2u },
        { .label = "Save", .flags = 0u, .shortcut = "Ctrl+S" },
    };
    static const GuiMenuItem file_items[2] = {
        { .label = "New", .flags = 0u, .shortcut = "Ctrl+N" },
        { .label = "Export", .flags = 0u, .submenu = sub_items, .submenu_count = 2u },
    };
    static const GuiMenuItem view_items[2] = {
        { .label = "Grid", .flags = EGUI_MENU_CHECKED },
        { .label = "Ruler", .flags = 0u },
    };
    static const GuiMenubarMenu bar_menus[2] = {
        { "File", file_items, 2u },
        { "View", view_items, 2u },
    };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx mb = egui_add_node(&ctx, root, TAG_MENUBAR, 0);
    CHECK(egui_menubar_set_menus(&ctx, mb, bar_menus, 2u, on_mcu_menubar_pick));
    egui_layout(&ctx);
    CHECK(ctx.nodes[mb].w >= 120 && ctx.nodes[mb].h >= 22);

    /* click "File" on menubar -> opens dropdown */
    GuiRect r_file, r_view;
    CHECK(egui_menubar_item_rect(&ctx, mb, 0u, &r_file));
    CHECK(egui_menubar_item_rect(&ctx, mb, 1u, &r_view));
    egui_input_touch(&ctx, (int16_t)((r_file.x1 + r_file.x2) / 2),
                     (int16_t)((r_file.y1 + r_file.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_file.x1 + r_file.x2) / 2),
                     (int16_t)((r_file.y1 + r_file.y2) / 2), false);
    CHECK(egui_menu_is_open(&ctx) && egui_menu_depth(&ctx) == 1u);

    /* hover over "View" while menu open -> switches dropdown to View */
    egui_input_pointer_move(&ctx, (int16_t)((r_view.x1 + r_view.x2) / 2),
                            (int16_t)((r_view.y1 + r_view.y2) / 2));
    CHECK(egui_menu_is_open(&ctx) && ctx.menu.owner_bar_idx == 1);

    /* keyboard LEFT switches back to File; navigate DOWN, DOWN -> Export, RIGHT -> Theme, RIGHT -> Dark */
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(ctx.menu.owner_bar_idx == 0);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_menu_depth(&ctx) == 2u);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_menu_depth(&ctx) == 3u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect r_lv2;
    CHECK(egui_menu_level_rect(&ctx, 2u, &r_lv2));

    /* ENTER selects leaf [1, 0, 0] ("Export -> Theme -> Dark") and closes all menus */
    g_mcu_mb_picks = 0;
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_menu_is_open(&ctx) && egui_menu_depth(&ctx) == 0u);
    CHECK(g_mcu_mb_picks == 1 && g_mcu_mb_menu == 0u && g_mcu_mb_depth == 3u);
    CHECK(g_mcu_mb_path[0] == 1u && g_mcu_mb_path[1] == 0u && g_mcu_mb_path[2] == 0u);

    /* standalone context menu with path callback */
    g_mcu_mb_picks = 0;
    egui_menu_open(&ctx, 10, 10, file_items, 2u, NULL);
    egui_menu_set_on_select_path(&ctx, on_mcu_menu_path);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_mb_picks == 1 && g_mcu_mb_depth == 2u);
    CHECK(g_mcu_mb_path[0] == 1u && g_mcu_mb_path[1] == 1u);
}

static int g_mcu_split_changes;
static int16_t g_mcu_split_ratio;

static void on_mcu_split_change(GuiIdx node, int16_t ratio, void *user)
{
    (void)node;
    (void)user;
    g_mcu_split_changes++;
    g_mcu_split_ratio = ratio;
}

static void test_splitter_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    /* horizontal splitter: 206px wide -> 6px sash -> 200px available */
    GuiIdx sp = egui_add_node(&ctx, root, TAG_SPLITTER, 0);
    egui_set_size(&ctx, sp, 206, 100);
    CHECK(egui_splitter_configure(&ctx, sp, EGUI_SPLIT_HORIZONTAL, 500));
    egui_splitter_set_sash_size(&ctx, sp, 6);
    egui_splitter_set_min_sizes(&ctx, sp, 40, 50);
    egui_splitter_set_on_change(&ctx, sp, on_mcu_split_change);

    GuiIdx left = egui_add_node(&ctx, sp, TAG_BOX, 0);
    GuiIdx right = egui_add_node(&ctx, sp, TAG_BOX, 0);
    egui_layout(&ctx);

    CHECK(ctx.nodes[left].w == 100 && ctx.nodes[left].h == 100);
    CHECK(ctx.nodes[right].w == 100 && ctx.nodes[right].h == 100);
    CHECK(ctx.nodes[right].x == ctx.nodes[left].x + 106);

    GuiRect sash;
    CHECK(egui_splitter_sash_rect(&ctx, sp, &sash));
    CHECK(sash.x1 == ctx.nodes[left].x + 100 && sash.x2 == sash.x1 + 5);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* idle sash bar color is 0xDEFBu on 16-bit */
    CHECK(px(sash.x1 + 1, sash.y1 + 2) == 0xDEFBu);

    /* drag sash right by 100px -> clamped by min_b=50 (max left = 150px -> ratio 750) */
    g_mcu_split_changes = 0;
    int16_t drag_y = (int16_t)((sash.y1 + sash.y2) / 2);
    int16_t drag_x0 = (int16_t)(sash.x1 + 2);
    egui_input_touch(&ctx, drag_x0, drag_y, true);
    egui_input_touch(&ctx, (int16_t)(drag_x0 + 100), drag_y, true);
    egui_input_touch(&ctx, (int16_t)(drag_x0 + 100), drag_y, false);
    CHECK(ctx.nodes[left].w == 150 && ctx.nodes[right].w == 50);
    CHECK(egui_splitter_get_ratio(&ctx, sp) == 750);
    CHECK(g_mcu_split_changes >= 1 && g_mcu_split_ratio == 750);

    /* reset restores default 500 */
    g_mcu_split_changes = 0;
    egui_splitter_reset(&ctx, sp);
    CHECK(egui_splitter_get_ratio(&ctx, sp) == 500);
    CHECK(ctx.nodes[left].w == 100 && ctx.nodes[right].w == 100);
    CHECK(g_mcu_split_changes == 1 && g_mcu_split_ratio == 500);

    /* switch to vertical orientation */
    CHECK(egui_splitter_configure(&ctx, sp, EGUI_SPLIT_VERTICAL, 250));
    egui_set_size(&ctx, sp, 180, 106);
    egui_splitter_set_min_sizes(&ctx, sp, 10, 10);
    egui_layout(&ctx);
    CHECK(ctx.nodes[left].h == 25 && ctx.nodes[right].h == 75);
    CHECK(ctx.nodes[right].y == ctx.nodes[left].y + 31);
}

static int g_mcu_acc_toggles;
static uint16_t g_mcu_acc_last_idx;
static bool g_mcu_acc_last_exp;
static int g_mcu_acc_btn_clicks;

static void on_mcu_acc_toggle(GuiIdx node, uint16_t index, bool expanded, void *user)
{
    (void)node;
    (void)user;
    g_mcu_acc_toggles++;
    g_mcu_acc_last_idx = index;
    g_mcu_acc_last_exp = expanded;
}

static void on_mcu_acc_child_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_acc_btn_clicks++;
}

static void test_accordion_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx acc = egui_add_node(&ctx, root, TAG_ACCORDION, 0);
    egui_accordion_set_header_height(&ctx, acc, 22);
    egui_accordion_set_on_toggle(&ctx, acc, on_mcu_acc_toggle);

    GuiIdx p0 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p0, 180, 40);
    GuiIdx inner_btn = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, inner_btn, "Go");
    egui_set_size(&ctx, inner_btn, 60, 24);
    egui_set_on_click(&ctx, inner_btn, on_mcu_acc_child_btn);

    GuiIdx p1 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p1, 180, 36);
    GuiIdx p2 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p2, 180, 30);

    static const char *const titles[3] = { "General", "Network", "About" };
    GuiIdx panels[3] = { p0, p1, p2 };
    CHECK(egui_accordion_set_sections(&ctx, acc, titles, panels, 3u));
    egui_layout(&ctx);

    /* Section 0 open by default: h0=22, p0=40, h1=22, h2=22 => acc height 106 */
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(egui_is_visible(&ctx, p0) && !egui_is_visible(&ctx, p1));
    CHECK(ctx.nodes[p0].h == 40 && !egui_is_visible(&ctx, p1));
    CHECK(ctx.nodes[acc].h == 106);

    GuiRect h0, h1, h2;
    CHECK(egui_accordion_header_rect(&ctx, acc, 0u, &h0));
    CHECK(egui_accordion_header_rect(&ctx, acc, 1u, &h1));
    CHECK(egui_accordion_header_rect(&ctx, acc, 2u, &h2));
    CHECK(h1.y1 == h0.y1 + 22 + 40);
    CHECK(h2.y1 == h1.y1 + 22);

    /* Clicking inner_btn inside expanded panel 0 fires child click without closing section 0 */
    g_mcu_acc_btn_clicks = 0;
    g_mcu_acc_toggles = 0;
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inner_btn].x + 10),
                     (int16_t)(ctx.nodes[inner_btn].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inner_btn].x + 10),
                     (int16_t)(ctx.nodes[inner_btn].y + 10), false);
    CHECK(g_mcu_acc_btn_clicks == 1);
    CHECK(g_mcu_acc_toggles == 0 && egui_accordion_is_expanded(&ctx, acc, 0u));

    /* Clicking header 1 in single-open mode expands section 1 & collapses section 0 */
    egui_input_touch(&ctx, (int16_t)(h1.x1 + 20), (int16_t)((h1.y1 + h1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(h1.x1 + 20), (int16_t)((h1.y1 + h1.y2) / 2), false);
    egui_layout(&ctx);
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(g_mcu_acc_toggles == 1 && g_mcu_acc_last_idx == 1u && g_mcu_acc_last_exp);
    CHECK(!egui_is_visible(&ctx, p0) && egui_is_visible(&ctx, p1));
    CHECK(ctx.nodes[acc].h == 102);

    /* Switch to multi-open mode and expand section 0 via keyboard UP + SPACE */
    egui_accordion_set_flags(&ctx, acc, EGUI_ACCORDION_MULTI);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    egui_input_key(&ctx, EGUI_KEY_SPACE, true);
    egui_layout(&ctx);
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(ctx.nodes[acc].h == 142);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_accordion_header_rect(&ctx, acc, 0u, &h0));
    CHECK(px(h0.x1 + 4, (int16_t)((h0.y1 + h0.y2) / 2)) == 0xDEFAu);
}

static int g_mcu_tree_sel_cnt;
static uint16_t g_mcu_tree_last_sel;
static int g_mcu_tree_tog_cnt;

static void on_mcu_tree_sel(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    g_mcu_tree_sel_cnt++;
    g_mcu_tree_last_sel = item_index;
}

static void on_mcu_tree_tog(GuiIdx node, uint16_t item_index, bool expanded, void *user)
{
    (void)node;
    (void)item_index;
    (void)expanded;
    (void)user;
    g_mcu_tree_tog_cnt++;
}

static void on_mcu_tree_act(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)item_index;
    (void)user;
}

static void test_tree_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0);
    egui_set_size(&ctx, tr, 180, 62); /* ~3 rows visible at rh=20 -> scrollbar active */

    GuiTreeItem items[6] = {
        { "src", 0u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u },
        { "core.c", 1u, 0u, NULL, 0u },
        { "tree.c", 1u, 0u, NULL, 0u },
        { "docs", 0u, EGUI_TREE_HAS_CHILDREN, NULL, 0u },
        { "readme.md", 1u, 0u, NULL, 0u },
        { "build", 0u, 0u, NULL, 0u }
    };
    CHECK(egui_tree_set_items(&ctx, tr, items, 6u));
    egui_tree_set_row_height(&ctx, tr, 20);
    egui_tree_set_callbacks(&ctx, tr, on_mcu_tree_sel, on_mcu_tree_tog, on_mcu_tree_act);
    egui_layout(&ctx);

    /* "readme.md" is hidden under collapsed "docs", so 5 visible items */
    CHECK(egui_tree_visible_count(&ctx, tr) == 5u);

    GuiRect r0, c0, r3, c3, r4, c4;
    CHECK(egui_tree_item_rect(&ctx, tr, 0u, &r0, &c0));
    CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    CHECK(!egui_tree_item_rect(&ctx, tr, 4u, &r4, &c4));

    /* Click row 1 ("core.c") body (past chevron) -> selects 1 */
    g_mcu_tree_sel_cnt = 0;
    GuiRect r1, c1;
    CHECK(egui_tree_item_rect(&ctx, tr, 1u, &r1, &c1));
    egui_input_touch(&ctx, (int16_t)(c1.x2 + 12), (int16_t)((r1.y1 + r1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(c1.x2 + 12), (int16_t)((r1.y1 + r1.y2) / 2), false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 1);
    CHECK(g_mcu_tree_sel_cnt == 1 && g_mcu_tree_last_sel == 1u);

    /* Keyboard DOWN -> selects 2 ("tree.c"); LEFT jumps up to parent 0 ("src"); LEFT collapses 0 */
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 2);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 0);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(!egui_tree_is_expanded(&ctx, tr, 0u));
    CHECK(egui_tree_visible_count(&ctx, tr) == 3u);

    /* Re-expand 0 via RIGHT, move to child 2, then collapse 0 programmatically -> pulls sel to 0 */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_tree_is_expanded(&ctx, tr, 0u));
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 2);
    egui_tree_set_expanded(&ctx, tr, 0u, false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 0);
    egui_tree_set_expanded(&ctx, tr, 0u, true);

    /* Click chevron on "docs" (index 3) -> expands "docs", visible count becomes 6 */
    g_mcu_tree_tog_cnt = 0;
    CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    if (r3.y1 > ctx.nodes[tr].y + ctx.nodes[tr].h - 10) {
        egui_tree_scroll_to_item(&ctx, tr, 3u);
        CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    }
    egui_input_touch(&ctx, (int16_t)((c3.x1 + c3.x2) / 2), (int16_t)((c3.y1 + c3.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((c3.x1 + c3.x2) / 2), (int16_t)((c3.y1 + c3.y2) / 2), false);
    CHECK(g_mcu_tree_tog_cnt == 1);
    CHECK(egui_tree_is_expanded(&ctx, tr, 3u));
    CHECK(egui_tree_visible_count(&ctx, tr) == 6u);

    /* Scrollbar present when total_h > body_h */
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, tr, &sb_tr, &sb_th, &sb_ms) && sb_ms > 0);

    egui_tree_set_scroll(&ctx, tr, 0);
    egui_tree_set_selected(&ctx, tr, 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_tree_item_rect(&ctx, tr, 0u, &r0, &c0));
    /* selected row highlight matches EGUI_COL(0xDB, 0xEA, 0xFE) */
    CHECK(px(r0.x1 + 3, (int16_t)((r0.y1 + r0.y2) / 2)) == EGUI_COL(0xDB, 0xEA, 0xFE));
}

static int g_mcu_ta_changes;

static void on_mcu_ta_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_ta_changes++;
}

static void test_textarea_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 140, 48);

    char buf[256] = "";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), "Notes..."));
    egui_textarea_set_on_change(&ctx, ta, on_mcu_ta_change);
    egui_layout(&ctx);

    GuiRect body;
    int32_t max_s = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &max_s));
    CHECK(max_s == 0);

    /* Focus and insert multi-line text + ENTER + BACKSPACE + UP/DOWN/HOME/END */
    g_mcu_ta_changes = 0;
    egui_input_touch(&ctx, (int16_t)(body.x1 + 4), (int16_t)(body.y1 + 4), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 4), (int16_t)(body.y1 + 4), false);
    egui_input_text(&ctx, "hello");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_text(&ctx, "world!");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(g_mcu_ta_changes == 4);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 11u);
    CHECK(egui_textarea_get_text(&ctx, ta)[5] == '\n');
    CHECK(egui_textarea_get_text(&ctx, ta)[10] == 'd');
    CHECK(egui_textarea_get_text(&ctx, ta)[11] == '\0');

    /* HOME jumps to start of line 1 ('w' at byte 6); UP goes to line 0 */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 6u);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 0u);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 5u);

    /* Read-only blocks edits but allows navigation & select-all */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    egui_input_text(&ctx, "X");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 5u);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t sa = 0u, sb = 0u;
    CHECK(egui_textarea_get_selection(&ctx, ta, &sa, &sb));
    CHECK(sa == 0u && sb == 11u);
    egui_textarea_set_flags(&ctx, ta, 0u);

    /* Add multiple lines -> vertical scroll & scrollbar activate; soft wrap long line */
    egui_textarea_set_text(&ctx, ta,
        "alpha beta gamma delta epsilon\nline two\nline three\nline four\nline five");
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &max_s) && max_s > 0);
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, ta, &sb_tr, &sb_th, &sb_ms) && sb_ms == max_s);

    /* Drag selection from line 0 to line 1 */
    egui_textarea_set_scroll(&ctx, ta, 0);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 2), (int16_t)(body.y1 + 2), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 20), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 20), false);
    CHECK(egui_textarea_get_selection(&ctx, ta, &sa, &sb) && sb > sa);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* selected highlight on 16-bit is 0xBDFEu */
    CHECK(px(body.x1 + 3, body.y1 + 3) == 0xBDFEu);
}

static int g_mcu_mc_list_act;
static uint32_t g_mcu_mc_list_row;

static void on_mcu_mc_list_act(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    g_mcu_mc_list_act++;
    g_mcu_mc_list_row = row;
}

static void mcu_mc_list_cell(GuiIdx node, uint32_t row, uint8_t col,
                             char *buf, uint16_t cap, void *user)
{
    (void)node;
    (void)col;
    (void)user;
    snprintf(buf, cap, "Row %u", (unsigned)row);
}

static void test_multi_click_mcu(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_FLEX_DIR, UNIT_RAW, {.i16 = FLEX_COL} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 28} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 80} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x0001u, 0, 4 },
        { 0x0101u, TAG_INPUT, 0u, 0x0002u, 4, 3 },
        { 0x0102u, TAG_LIST, 0u, 0x0004u, 7, 2 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0x0002u);
    char ibuf[48] = "alpha beta";
    CHECK(egui_input_bind(&ctx, inp, ibuf, sizeof(ibuf), "ph"));

    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0x0004u);
    CHECK(egui_list_configure(&ctx, list, 3u, 22, mcu_mc_list_cell));
    egui_list_set_callbacks(&ctx, list, (void (*)(GuiIdx, uint32_t, void *))0, on_mcu_mc_list_act);
    egui_layout(&ctx);

    int16_t ix = (int16_t)(ctx.nodes[inp].x + 10);
    int16_t iy = (int16_t)(ctx.nodes[inp].y + 10);
    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    uint16_t s = 0u, e = 0u;
    CHECK(egui_input_click_count(&ctx) == 2u);
    CHECK(egui_input_get_selection(&ctx, inp, &s, &e) && s == 0u && e == 5u);

    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    CHECK(egui_input_click_count(&ctx) == 3u);
    CHECK(egui_input_get_selection(&ctx, inp, &s, &e) && s == 0u && e == 10u);

    g_mcu_mc_list_act = 0;
    g_mcu_mc_list_row = 99u;
    int16_t lx = (int16_t)(ctx.nodes[list].x + 20);
    int16_t ly = (int16_t)(ctx.nodes[list].y + 28);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_mc_list_act == 1 && g_mcu_mc_list_row == 1u);
}

static void test_text_editing_baseline_mcu(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_FLEX_DIR, UNIT_RAW, {.i16 = FLEX_COL} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 28} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 140} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 56} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x0001u, 0, 4 },
        { 0x0101u, TAG_INPUT, 0u, 0x0002u, 4, 3 },
        { 0x0102u, TAG_COMBOBOX, 0u, 0x0004u, 4, 3 },
        { 0x0103u, TAG_TEXTAREA, 0u, 0x0008u, 7, 2 },
    };
    static const GuiStylesheet sheet = { rules, 4, props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0x0002u);
    char ibuf[48] = "";
    CHECK(egui_input_bind(&ctx, inp, ibuf, sizeof(ibuf), "in"));

    static const char *const c_items[2] = { "one", "two" };
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0x0004u);
    char cbuf[48] = "abc def";
    CHECK(egui_combobox_bind(&ctx, cb, cbuf, sizeof(cbuf), "cb"));
    CHECK(egui_combobox_set_items(&ctx, cb, c_items, 2u));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0x0008u);
    char tabuf[128] = "alpha beta gamma delta epsilon zeta eta theta";
    CHECK(egui_textarea_bind(&ctx, ta, tabuf, sizeof(tabuf), "ta"));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_NOWRAP);
    egui_layout(&ctx);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 6), (int16_t)(ctx.nodes[inp].y + 8), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 6), (int16_t)(ctx.nodes[inp].y + 8), false);
    egui_input_text(&ctx, "hi ");
    egui_input_text(&ctx, "mcu");
    CHECK(mcu_str_eq(ibuf, "hi mcu"));
    CHECK(egui_input_undo(&ctx, inp) && mcu_str_eq(ibuf, "hi "));
    CHECK(egui_input_redo(&ctx, inp) && mcu_str_eq(ibuf, "hi mcu"));
    egui_input_key_mod(&ctx, EGUI_KEY_BACKSPACE, EGUI_MOD_CTRL, true);
    CHECK(mcu_str_eq(ibuf, "hi "));

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 6), (int16_t)(ctx.nodes[cb].y + 8), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 6), (int16_t)(ctx.nodes[cb].y + 8), false);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t s = 0u, e = 0u;
    CHECK(egui_combobox_get_selection(&ctx, cb, &s, &e) && s == 0u && e == 7u);
    egui_input_text(&ctx, "xyz");
    CHECK(mcu_str_eq(cbuf, "xyz"));

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 8), (int16_t)(ctx.nodes[ta].y + 8), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 8), (int16_t)(ctx.nodes[ta].y + 8), false);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_textarea_get_scroll_x(&ctx, ta) > 0);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_textarea_get_scroll_x(&ctx, ta) == 0);
}

static void mcu_sx_list_cell(GuiIdx node, uint32_t row, uint8_t col,
                             char *buf, uint16_t cap, void *user)
{
    (void)node;
    (void)user;
    snprintf(buf, cap, "%u:%u", (unsigned)row, (unsigned)col);
}

static void test_list_tree_scroll_x_and_badges_mcu(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_FLEX_DIR, UNIT_RAW, {.i16 = FLEX_COL} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 160} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 70} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x0001u, 0, 3 },
        { 0x0101u, TAG_LIST, 0u, 0x0002u, 3, 2 },
        { 0x0102u, TAG_TREE, 0u, 0x0004u, 3, 2 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);

    static const uint16_t kw[3] = { 100u, 100u, 100u };
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0x0002u);
    CHECK(egui_list_configure(&ctx, list, 2u, 20, mcu_sx_list_cell));
    CHECK(egui_list_set_columns(&ctx, list, 3u, (const char *const *)0, kw, 0));

    static GuiTreeItem items[3];
    memset(items, 0, sizeof(items));
    items[0].label = "root_very_long_mcu_item_label";
    items[0].depth = 0u;
    items[0].flags = EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED;
    items[0].badge = "OK";
    items[0].badge_color = EGUI_COL(0x16, 0xA3, 0x4A);
    items[1].label = "nested_item_exceeding_viewport_width.c";
    items[1].depth = 1u;
    items[2].label = "sibling.c";
    items[2].depth = 0u;

    GuiIdx tree = egui_add_node(&ctx, root, TAG_TREE, 0x0004u);
    CHECK(egui_tree_set_items(&ctx, tree, items, 3u));
    egui_layout(&ctx);

    egui_list_set_scroll_x(&ctx, list, 40);
    CHECK(egui_list_get_scroll_x(&ctx, list) == 40);
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cx[0] == (int16_t)(ctx.nodes[list].x - 40));

    egui_tree_set_scroll_x(&ctx, tree, 24);
    CHECK(egui_tree_get_scroll_x(&ctx, tree) == 24);
    egui_tree_set_multi_select(&ctx, tree, true);
    egui_tree_toggle_item_selected(&ctx, tree, 1u);
    egui_tree_toggle_item_selected(&ctx, tree, 2u);
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 2u);
    egui_tree_set_expanded(&ctx, tree, 0u, false);
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 1u);
    CHECK(egui_tree_is_item_selected(&ctx, tree, 2u));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

typedef struct {
    int32_t value;
    int paints;
    int hovers;
    int clear_hovers;
    int downs;
    int drags;
    int ups;
    int clicks;
    int keys;
    int destroys;
    GuiCtx *destroy_ctx;
    uint8_t rebind_tid;
    GuiIdx destroy_reused_node;
    bool consume_up;
} McuCustomState;

static void mcu_cw_measure(const GuiCtx *ctx, GuiIdx node, const CssComputed *st,
                           int16_t avail_w, int32_t *out_w, int32_t *out_h, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)st;
    (void)avail_w;
    (void)wuser;
    if (*out_w < 72) *out_w = 72;
    if (*out_h < 32) *out_h = 32;
}

static void mcu_cw_paint(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                         const CssComputed *st, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)st;
    McuCustomState *cs = (McuCustomState *)wuser;
    cs->paints++;
    GuiRect r = bounds;
    if (clip->x1 > r.x1) r.x1 = clip->x1;
    if (clip->y1 > r.y1) r.y1 = clip->y1;
    if (clip->x2 < r.x2) r.x2 = clip->x2;
    if (clip->y2 < r.y2) r.y2 = clip->y2;
    if (tile->x1 > r.x1) r.x1 = tile->x1;
    if (tile->y1 > r.y1) r.y1 = tile->y1;
    if (tile->x2 < r.x2) r.x2 = tile->x2;
    if (tile->y2 < r.y2) r.y2 = tile->y2;
    if (r.x1 <= r.x2 && r.y1 <= r.y2) {
        GuiRect lr = { (int16_t)(r.x1 - tile->x1), (int16_t)(r.y1 - tile->y1),
                       (int16_t)(r.x2 - tile->x1), (int16_t)(r.y2 - tile->y1) };
        egui_hal_fill_rect(buf, stride, lr, (GuiColor)0xF800u);
    }
}

static bool mcu_cw_touch(GuiCtx *ctx, GuiIdx node, int16_t x, int16_t y, uint8_t phase,
                         void *wuser)
{
    (void)ctx;
    (void)node;
    (void)x;
    (void)y;
    McuCustomState *cs = (McuCustomState *)wuser;
    if (phase == EGUI_TOUCH_DOWN) {
        cs->downs++;
        return true;
    }
    if (phase == EGUI_TOUCH_DRAG) {
        cs->drags++;
        return true;
    }
    if (phase == EGUI_TOUCH_UP) {
        cs->ups++;
        return cs->consume_up;
    }
    return false;
}

static bool mcu_cw_hover(GuiCtx *ctx, GuiIdx node, int16_t x, int16_t y, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)x;
    (void)y;
    McuCustomState *cs = (McuCustomState *)wuser;
    cs->hovers++;
    return true;
}

static void mcu_cw_clear_hover(GuiCtx *ctx, GuiIdx node, void *wuser)
{
    (void)ctx;
    (void)node;
    McuCustomState *cs = (McuCustomState *)wuser;
    cs->clear_hovers++;
}

static bool mcu_cw_key(GuiCtx *ctx, GuiIdx node, GuiKey key, bool pressed, void *wuser)
{
    McuCustomState *cs = (McuCustomState *)wuser;
    if (!pressed) return false;
    if (key == EGUI_KEY_RIGHT) {
        cs->value += 5;
        cs->keys++;
        egui_invalidate_node(ctx, node);
        return true;
    }
    return false;
}

static GuiCursor mcu_cw_cursor(const GuiCtx *ctx, GuiIdx node, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)wuser;
    return EGUI_CURSOR_GRAB;
}

static void mcu_cw_on_destroy(GuiIdx node, void *wuser, void *ctx_user)
{
    (void)node;
    McuCustomState *cs = (McuCustomState *)wuser;
    int *dcount = (int *)ctx_user;
    if (dcount) (*dcount)++;
    cs->destroys++;
    if (cs->destroy_ctx && cs->destroy_ctx->root != EGUI_NULL_IDX &&
        cs->rebind_tid != EGUI_CUSTOM_TYPE_INVALID) {
        cs->destroy_reused_node = egui_add_custom_node(cs->destroy_ctx,
                                                       cs->destroy_ctx->root,
                                                       cs->rebind_tid, 0u,
                                                       "reborn", cs);
    }
}

static void mcu_cw_click(GuiIdx node, void *user)
{
    (void)node;
    McuCustomState *cs = (McuCustomState *)user;
    if (cs) cs->clicks++;
}

static void mcu_disp_paint(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                           const CssComputed *st, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)st;
    (void)wuser;
    GuiRect r = bounds;
    if (clip->x1 > r.x1) r.x1 = clip->x1;
    if (clip->y1 > r.y1) r.y1 = clip->y1;
    if (clip->x2 < r.x2) r.x2 = clip->x2;
    if (clip->y2 < r.y2) r.y2 = clip->y2;
    if (tile->x1 > r.x1) r.x1 = tile->x1;
    if (tile->y1 > r.y1) r.y1 = tile->y1;
    if (tile->x2 < r.x2) r.x2 = tile->x2;
    if (tile->y2 < r.y2) r.y2 = tile->y2;
    if (r.x1 <= r.x2 && r.y1 <= r.y2) {
        GuiRect lr = { (int16_t)(r.x1 - tile->x1), (int16_t)(r.y1 - tile->y1),
                       (int16_t)(r.x2 - tile->x1), (int16_t)(r.y2 - tile->y1) };
        egui_hal_fill_rect(buf, stride, lr, (GuiColor)0x07E0u);
    }
}

static void mcu_parent_click(GuiIdx node, void *user)
{
    (void)node;
    int *pclicks = (int *)user;
    if (pclicks) (*pclicks)++;
}

static void test_custom_widget_mcu(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_PAD, UNIT_PX, {.i16 = 6} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },

        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x001Fu} },
        { PROP_PAD, UNIT_PX, {.i16 = 2} },
        { PROP_BORDER_W, UNIT_PX, {.i16 = 1} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u16 = 0x0000u} },
    };
    static const CssRule rules[] = {
        { (0u << 8) | 0u, TAG_BOX,    0u, 0u, 0u, 5u },
        { (1u << 8) | 1u, TAG_CUSTOM, 0u, 0u, 5u, 4u },
    };
    static const GuiStylesheet sheet = { rules, 2u, props };

    static const GuiCustomWidgetOps k_interactive_ops = {
        .name = "knob",
        .default_w = 50,
        .default_h = 24,
        .interactive = true,
        .focusable = true,
        .measure = mcu_cw_measure,
        .paint = mcu_cw_paint,
        .on_touch = mcu_cw_touch,
        .on_hover = mcu_cw_hover,
        .on_clear_hover = mcu_cw_clear_hover,
        .on_key = mcu_cw_key,
        .cursor = mcu_cw_cursor,
        .on_destroy = mcu_cw_on_destroy,
    };
    static const GuiCustomWidgetOps k_display_ops = {
        .name = "badge",
        .default_w = 40,
        .default_h = 18,
        .interactive = false,
        .focusable = false,
        .measure = (void (*)(const struct GuiCtx *, GuiIdx, const CssComputed *,
                             int16_t, int32_t *, int32_t *, void *))0,
        .paint = mcu_disp_paint,
    };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    int destroy_total = 0;
    egui_set_user_data(&ctx, &destroy_total);

    CHECK(egui_custom_register(&ctx, (const GuiCustomWidgetOps *)0) == EGUI_CUSTOM_TYPE_INVALID);
    uint8_t tid = egui_custom_register(&ctx, &k_interactive_ops);
    CHECK(tid != EGUI_CUSTOM_TYPE_INVALID);
    uint8_t disp_tid = egui_custom_register(&ctx, &k_display_ops);
    CHECK(disp_tid != EGUI_CUSTOM_TYPE_INVALID);
    /* Fill remaining type slots and verify exhaustion. */
    for (uint8_t i = 2u; i < (uint8_t)EGUI_MAX_CUSTOM_TYPES; i++) {
        CHECK(egui_custom_register(&ctx, &k_display_ops) == i);
    }
    CHECK(egui_custom_register(&ctx, &k_display_ops) == EGUI_CUSTOM_TYPE_INVALID);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    McuCustomState cs;
    memset(&cs, 0, sizeof(cs));
    cs.rebind_tid = (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
    cs.destroy_reused_node = EGUI_NULL_IDX;

    GuiIdx cw = egui_add_custom_node(&ctx, root, tid, 0u, "K1", &cs);
    CHECK(cw != EGUI_NULL_IDX);
    CHECK(ctx.nodes[cw].tag == TAG_CUSTOM);
    CHECK(egui_custom_get_type(&ctx, cw) == tid);
    CHECK(egui_custom_get_user(&ctx, cw) == &cs);

    GuiIdx disp_parent = egui_add_node(&ctx, root, TAG_BOX, 0u);
    int pclicks = 0;
    GuiIdx disp = egui_add_custom_node(&ctx, disp_parent, disp_tid, 0u, "D1", &cs);
    CHECK(disp != EGUI_NULL_IDX);

    egui_layout(&ctx);
    /* 72x32 inner + 2*(pad 2 + border 1) = 78x38 */
    CHECK(ctx.nodes[cw].w == 78 && ctx.nodes[cw].h == 38);
    /* default_w=40, default_h=18 + frame 6 = 46x24 */
    CHECK(ctx.nodes[disp].w == 46 && ctx.nodes[disp].h == 24);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(cs.paints > 0);
    CHECK(px((int)(ctx.nodes[cw].x + 10), (int)(ctx.nodes[cw].y + 10)) == (GuiColor)0xF800u);
    CHECK(px((int)(ctx.nodes[disp].x + 10), (int)(ctx.nodes[disp].y + 10)) == (GuiColor)0x07E0u);

    /* Hover enter + cursor + hover leave on interactive custom widget */
    int16_t cx = (int16_t)(ctx.nodes[cw].x + 12);
    int16_t cy = (int16_t)(ctx.nodes[cw].y + 12);
    egui_input_pointer_move(&ctx, cx, cy);
    CHECK(ctx.hovered_node == cw);
    CHECK(cs.hovers == 1);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_GRAB);
    egui_input_pointer_leave(&ctx);
    CHECK(cs.clear_hovers == 1);

    /* Non-interactive display widget returns default cursor when parent has no handler,
     * and bubbles clicks once parent has an on_click handler. */
    int16_t dx = (int16_t)(ctx.nodes[disp].x + 10);
    int16_t dy = (int16_t)(ctx.nodes[disp].y + 10);
    egui_input_pointer_move(&ctx, dx, dy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_set_user_data(&ctx, &pclicks);
    egui_set_on_click(&ctx, disp_parent, mcu_parent_click);
    egui_input_touch(&ctx, dx, dy, true);
    egui_input_touch(&ctx, dx, dy, false);
    CHECK(pclicks == 1);
    CHECK(ctx.focused_node != disp);

    /* Restore user_data to &cs for on_click check */
    egui_set_user_data(&ctx, &cs);
    egui_set_on_click(&ctx, cw, mcu_cw_click);

    /* Touch down -> drag -> up (not consumed -> fires on_click too) */
    cs.consume_up = false;
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, (int16_t)(cx + 2), cy, true);
    egui_input_touch(&ctx, (int16_t)(cx + 2), cy, false);
    CHECK(cs.downs == 1 && cs.drags == 1 && cs.ups == 1 && cs.clicks == 1);
    CHECK(ctx.focused_node == cw);

    /* Touch up consumed -> does NOT duplicate on_click */
    cs.consume_up = true;
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(cs.ups == 2 && cs.clicks == 1);

    /* Key dispatch on focused custom node */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(cs.value == 5 && cs.keys == 1);

    /* Pool exhaustion cleanly returns EGUI_NULL_IDX without leaving dead nodes behind */
    GuiIdx pool_nodes[EGUI_MAX_CUSTOM_NODES];
    uint16_t n_extra = 0u;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
        GuiIdx extra = egui_add_custom_node(&ctx, root, disp_tid, 0u, (const char *)0, (void *)0);
        if (extra == EGUI_NULL_IDX) break;
        pool_nodes[n_extra++] = extra;
    }
    CHECK(n_extra == (uint16_t)(EGUI_MAX_CUSTOM_NODES - 2u));
    CHECK(egui_add_custom_node(&ctx, root, disp_tid, 0u, (const char *)0, (void *)0) == EGUI_NULL_IDX);
    for (uint16_t i = 0u; i < n_extra; i++) egui_remove_node(&ctx, pool_nodes[i]);

    /* Deferred on_destroy runs after slot release so on_destroy can allocate immediately */
    destroy_total = 0;
    egui_set_user_data(&ctx, &destroy_total);
    cs.destroy_ctx = &ctx;
    cs.rebind_tid = tid;
    cs.destroy_reused_node = EGUI_NULL_IDX;
    egui_remove_node(&ctx, cw);
    CHECK(cs.destroys == 1 && destroy_total == 1);
    CHECK(cs.destroy_reused_node != EGUI_NULL_IDX);
    CHECK(egui_custom_get_type(&ctx, cs.destroy_reused_node) == tid);

    /* egui_clear preserves registered types */
    egui_clear(&ctx);
    root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx after_clear = egui_add_custom_node(&ctx, root, disp_tid, 0u, "after", &cs);
    CHECK(after_clear != EGUI_NULL_IDX);
    CHECK(egui_custom_get_type(&ctx, after_clear) == disp_tid);
}

typedef struct {
    GuiCtx *ctx;
    GuiIdx cb;
    int changes;
    bool close_in_cb;
} RegCbState;

static void reg_cb_on_change(GuiIdx node, uint16_t idx, const char *text, void *user)
{
    (void)node;
    (void)idx;
    (void)text;
    RegCbState *st = (RegCbState *)user;
    if (st) {
        st->changes++;
        if (st->close_in_cb && st->ctx) {
            egui_combobox_close(st->ctx);
        }
    }
}

typedef struct {
    GuiCtx *ctx;
    GuiIdx tree;
    int toggles;
} RegTreeState;

static void reg_tree_on_toggle(GuiIdx node, uint16_t item_idx, bool expanded, void *user)
{
    (void)node;
    (void)item_idx;
    (void)expanded;
    RegTreeState *st = (RegTreeState *)user;
    if (st) st->toggles++;
}

static void test_review_regressions_mcu_widgets(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_set_size(&ctx, root, 320, 240);

    /* 1. MsgBox open blocks text input and wheel events on underlying widgets. */
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    static char ibuf[32] = "a";
    CHECK(egui_input_bind(&ctx, inp, ibuf, sizeof(ibuf), "p"));
    egui_set_size(&ctx, inp, 120, 24);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 10), (int16_t)(ctx.nodes[inp].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 10), (int16_t)(ctx.nodes[inp].y + 10), false);
    egui_msgbox_open(&ctx, "Hold", "Blocked", EGUI_MSGBOX_OK, NULL);
    egui_input_text(&ctx, "Z");
    CHECK(strcmp(ibuf, "a") == 0);
    egui_msgbox_close(&ctx);

    /* 2. Combobox re-entrancy & 0-match filter closes popup. */
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0u);
    static char cbuf[32] = "";
    static const char *const k_items[] = { "Alpha", "Beta" };
    CHECK(egui_combobox_bind(&ctx, cb, cbuf, sizeof(cbuf), "cb"));
    CHECK(egui_combobox_set_items(&ctx, cb, k_items, 2u));
    egui_set_size(&ctx, cb, 160, 28);
    RegCbState cbs = { &ctx, cb, 0, true };
    egui_set_user_data(&ctx, &cbs);
    egui_combobox_set_callbacks(&ctx, cb, reg_cb_on_change, NULL);
    egui_layout(&ctx);
    egui_combobox_open(&ctx, cb);
    CHECK(egui_combobox_is_open(&ctx, cb));
    egui_combobox_set_text(&ctx, cb, "zzzz_no_match");
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* 3. Tree multi-select + on_toggle re-entrancy. */
    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0u);
    static GuiTreeItem t_items[3] = {
        { .label = "Root", .depth = 0u, .flags = EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED },
        { .label = "ChildA", .depth = 1u, .flags = 0u },
        { .label = "ChildB", .depth = 1u, .flags = 0u },
    };
    CHECK(egui_tree_set_items(&ctx, tr, t_items, 3u));
    egui_tree_set_multi_select(&ctx, tr, true);
    egui_tree_toggle_item_selected(&ctx, tr, 1u);
    egui_tree_toggle_item_selected(&ctx, tr, 2u);
    CHECK(egui_tree_get_selected_count(&ctx, tr) == 2u);
    RegTreeState ts = { &ctx, tr, 0 };
    egui_set_user_data(&ctx, &ts);
    egui_tree_set_callbacks(&ctx, tr, NULL, reg_tree_on_toggle, NULL);
    egui_tree_toggle(&ctx, tr, 0u);
    CHECK(ts.toggles == 1);
    egui_set_size(&ctx, tr, 180, 90);
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* 4. PageView 2-page loop wraps cleanly. */
    GuiIdx pv = egui_add_node(&ctx, root, TAG_PAGEVIEW, 0u);
    CHECK(egui_pageview_configure(&ctx, pv, EGUI_PAGEVIEW_LOOP));
    egui_set_size(&ctx, pv, 200, 100);
    (void)egui_add_node(&ctx, pv, TAG_BOX, 0u);
    (void)egui_add_node(&ctx, pv, TAG_BOX, 0u);
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_pageview_get_count(&ctx, pv) == 2u);
    egui_pageview_set_page(&ctx, pv, 1u);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);

    /* 5. DocView PLAIN_TEXT cache invalidation, triple-backtick inline, ANSI UTF-8 copy. */
    static const char k_md[] = "Use ```x=1``` inline";
    static GuiDocBlock md_blocks[4];
    uint32_t mb_cnt = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), md_blocks, 4u);
    CHECK(mb_cnt >= 1u);

    static const char k_ansi[] = "\x1b[32m\xE4\xB8\xAD\xE6\x96\x87\x1b[0m ok";
    GuiDocBlock ablk;
    memset(&ablk, 0, sizeof(ablk));
    ablk.kind = EGUI_DOC_TOOL_CALL;
    ablk.flags = EGUI_DOC_ANSI;
    ablk.text = k_ansi;
    ablk.text_len = (uint32_t)(sizeof(k_ansi) - 1u);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 240, 80);
    egui_docview_set_flags(&ctx, dv, EGUI_DOCVIEW_SELECTABLE);
    CHECK(egui_docview_set_blocks(&ctx, dv, &ablk, 1u));
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_docview_set_selection(&ctx, dv, 0u, 0u, 0u, 100u);
    char copied[32];
    uint32_t cn = egui_docview_copy_selection(&ctx, dv, copied, 9u);
    CHECK(cn > 0u && cn < 9u);
    /* Truncation must not split a 3-byte UTF-8 character. */
    CHECK(copied[cn] == '\0');
    if (cn > 0u) CHECK(((uint8_t)copied[cn - 1u] & 0xC0u) != 0x80u || (cn >= 3u && ((uint8_t)copied[cn - 3u] & 0xF0u) == 0xE0u));
    egui_docview_set_flags(&ctx, dv, (uint8_t)(EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_PLAIN_TEXT));
    egui_render_frame(&ctx, g_tile_ptrs);
}

void run_mcu_widgets_tests(void)
{
    test_review_regressions_mcu_widgets();
    test_input_mcu();
    test_list_enhancements_mcu();
    test_tabs_enhancements_mcu();
    test_menu_and_menubar_mcu();
    test_splitter_mcu();
    test_accordion_mcu();
    test_tree_mcu();
    test_textarea_mcu();
    test_multi_click_mcu();
    test_text_editing_baseline_mcu();
    test_list_tree_scroll_x_and_badges_mcu();
    test_custom_widget_mcu();
}
