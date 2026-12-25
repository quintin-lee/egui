#include "test_desktop_common.h"
#include "font_ui.h"
#include "pc_style_light.h"

static bool desk_digits_only(uint32_t cp, void *user)
{
    (void)user;
    return cp >= '0' && cp <= '9';
}

static void test_input_password_readonly_filter_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 200), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, CLS_SEARCH);
    char buf[32] = {0};
    CHECK(egui_input_bind(&ctx, inp, buf, sizeof(buf), "Code"));
    egui_input_set_flags(&ctx, inp, EGUI_INPUT_PASSWORD);
    egui_input_set_filter(&ctx, inp, desk_digits_only);
    egui_layout(&ctx);

    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == inp);
    egui_input_text(&ctx, "a1b2c3");
    CHECK(strcmp(buf, "123") == 0);

    /* capture masked framebuffer, then unmask and verify rendered glyphs change */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    int mid_y = ctx.nodes[inp].y + ctx.nodes[inp].h / 2;
    GuiColor masked_row[40];
    for (int i = 0; i < 40; i++)
        masked_row[i] = px_at(ctx.nodes[inp].x + 6 + i, mid_y);

    egui_input_set_flags(&ctx, inp, EGUI_INPUT_READONLY);
    egui_input_text(&ctx, "9");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(strcmp(buf, "123") == 0);

    egui_render_frame(&ctx, g_tile_ptrs);
    int diffs = 0;
    for (int i = 0; i < 40; i++) {
        if (px_at(ctx.nodes[inp].x + 6 + i, mid_y) != masked_row[i]) diffs++;
    }
    CHECK(diffs > 0);
}

static int g_desk_hdr_clicks;
static uint8_t g_desk_hdr_col;

static void on_desk_hdr_click(GuiIdx node, uint8_t col, void *user)
{
    (void)node;
    (void)user;
    g_desk_hdr_clicks++;
    g_desk_hdr_col = col;
}

static bool on_desk_draw_cell(const GuiCtx *ctx, GuiIdx node, uint32_t row, uint8_t col,
                              GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, GuiRect cell_rect, bool selected, void *user)
{
    (void)ctx;
    (void)node;
    (void)selected;
    (void)user;
    if (row == 1u && col == 1u) {
        egui_draw_rect(buf, stride, tile, clip, cell_rect, 0xFF10B981u);
        return true;
    }
    return false;
}

static void test_list_enhancements_desktop(void)
{
    static const char *const hdrs[3] = {"ColA", "ColB", "ColC"};
    static const uint16_t widths[3] = {80u, 100u, 0u};

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 260), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 320, 200);
    CHECK(egui_list_configure(&ctx, list, 10u, 24, desk_list_cell));
    CHECK(egui_list_set_columns(&ctx, list, 3u, hdrs, widths, 28));
    egui_list_set_on_header_click(&ctx, list, on_desk_hdr_click);
    egui_list_set_draw_cell(&ctx, list, on_desk_draw_cell);
    egui_layout(&ctx);

    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    int16_t div0_x = (int16_t)(cx[0] + cw[0]);
    int16_t hy = (int16_t)(ctx.nodes[list].y + 12);

    /* hovering divider yields EGUI_CURSOR_RESIZE_H */
    egui_input_pointer_move(&ctx, div0_x, hy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);

    /* drag divider right by +40 px -> col 0 widens to 120 */
    egui_input_touch(&ctx, div0_x, hy, true);
    egui_input_pointer_move(&ctx, (int16_t)(div0_x + 40), hy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
    egui_input_touch(&ctx, (int16_t)(div0_x + 40), hy, false);
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cw[0] == 120);

    /* dragging far left clamps at 24px minimum */
    div0_x = (int16_t)(cx[0] + cw[0]);
    egui_input_touch(&ctx, div0_x, hy, true);
    egui_input_pointer_move(&ctx, (int16_t)(div0_x - 200), hy);
    egui_input_touch(&ctx, (int16_t)(div0_x - 200), hy, false);
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cw[0] == 24);

    /* disable resizable -> no RESIZE_H cursor, clicking header fires on_header_click */
    egui_list_set_resizable(&ctx, list, false);
    egui_input_pointer_move(&ctx, (int16_t)(cx[0] + cw[0]), hy);
    CHECK(egui_get_cursor(&ctx) != EGUI_CURSOR_RESIZE_H);
    g_desk_hdr_clicks = 0;
    egui_input_touch(&ctx, (int16_t)(cx[1] + 15), hy, true);
    egui_input_touch(&ctx, (int16_t)(cx[1] + 15), hy, false);
    CHECK(g_desk_hdr_clicks == 1 && g_desk_hdr_col == 1u);

    egui_list_set_sort(&ctx, list, 1, EGUI_SORT_DESC);
    egui_list_set_multi_select(&ctx, list, true);
    egui_list_toggle_row_selected(&ctx, list, 1u);
    egui_list_toggle_row_selected(&ctx, list, 3u);
    CHECK(egui_list_get_selected_count(&ctx, list) == 2u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect body;
    CHECK(egui_list_viewport(&ctx, list, &body, NULL));
    CHECK(px_at((int)(cx[1] + 10), (int)(body.y1 + 24 + 5)) == 0xFF10B981u);
}

static int g_desk_tab_closes;
static uint16_t g_desk_tab_closed_idx;

static void on_desk_tab_close(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_desk_tab_closes++;
    g_desk_tab_closed_idx = index;
}

static void test_tabs_enhancements_desktop(void)
{
    static const char *const labels[6] = {"Home",    "Metrics",  "Network",
                                          "Storage", "Security", "Logs"};
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 260), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    egui_set_size(&ctx, tabs, 220, 34);
    CHECK(egui_tabs_set_items(&ctx, tabs, labels, 6u, 0u));
    egui_tabs_set_flags(&ctx, tabs, EGUI_TABS_CLOSABLE | EGUI_TABS_SCROLLABLE);
    egui_tabs_set_on_close(&ctx, tabs, on_desk_tab_close);
    egui_layout(&ctx);

    GuiRect vp, prev_r, next_r, t0, c0;
    int16_t max_s = 0;
    CHECK(egui_tabs_scroll_info(&ctx, tabs, &vp, &prev_r, &next_r, &max_s));
    CHECK(max_s > 0);
    CHECK(egui_tabs_item_rect(&ctx, tabs, 0u, &t0, &c0));
    CHECK(c0.x1 <= c0.x2);

    /* hover close button -> hover_close updated, click triggers on_close */
    egui_input_pointer_move(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2));
    g_desk_tab_closes = 0;
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), false);
    CHECK(g_desk_tab_closes == 1 && g_desk_tab_closed_idx == 0u);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 0u);

    /* mouse wheel over scrollable tabs updates scroll_offset */
    egui_input_wheel(&ctx, (int16_t)((vp.x1 + vp.x2) / 2), (int16_t)((vp.y1 + vp.y2) / 2), 0, 50);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) == 50);

    /* programmatic set_active on last tab auto-scrolls it into view */
    egui_tabs_set_active(&ctx, tabs, 5u);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) > 50);

    /* vertical closable tabs render & hit-test cleanly */
    GuiIdx vtabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    egui_set_size(&ctx, vtabs, 140, 120);
    CHECK(egui_tabs_set_items(&ctx, vtabs, labels, 4u, 2u));
    egui_tabs_set_flags(&ctx, vtabs, EGUI_TABS_VERTICAL | EGUI_TABS_CLOSABLE);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect vt2, vc2;
    CHECK(egui_tabs_item_rect(&ctx, vtabs, 2u, &vt2, &vc2));
    CHECK(px_at((int)(vt2.x1 + 3), (int)((vt2.y1 + vt2.y2) / 2)) == 0xFF2563EBu);
}

static int g_desk_mb_picks;
static uint16_t g_desk_mb_menu;
static uint8_t g_desk_mb_depth;
static uint16_t g_desk_mb_path[EGUI_MENU_MAX_DEPTH];

static void on_desk_menubar_pick(GuiIdx node, uint16_t menu_idx, const uint16_t *path,
                                 uint8_t depth, void *user)
{
    (void)node;
    (void)user;
    g_desk_mb_picks++;
    g_desk_mb_menu = menu_idx;
    g_desk_mb_depth = depth;
    for (uint8_t i = 0u; i < depth && i < EGUI_MENU_MAX_DEPTH; i++)
        g_desk_mb_path[i] = path[i];
}

static void test_menubar_and_cascading_desktop(void)
{
    static const GuiMenuItem depth2[2] = {
        {.label = "UTF-8", .flags = EGUI_MENU_CHECKED, .shortcut = "U"},
        {.label = "ASCII", .flags = 0u},
    };
    static const GuiMenuItem depth1[2] = {
        {.label = "Encoding", .flags = 0u, .submenu = depth2, .submenu_count = 2u},
        {.label = "Close", .flags = 0u, .shortcut = "Ctrl+W"},
    };
    static const GuiMenuItem file_items[2] = {
        {.label = "Open", .flags = 0u, .shortcut = "Ctrl+O"},
        {.label = "Prefs", .flags = 0u, .submenu = depth1, .submenu_count = 2u},
    };
    static const GuiMenuItem edit_items[2] = {
        {.label = "Undo", .flags = 0u, .shortcut = "Ctrl+Z"},
        {.label = "Redo", .flags = EGUI_MENU_DISABLED, .shortcut = "Ctrl+Y"},
    };
    static const GuiMenubarMenu bar[2] = {
        {"File", file_items, 2u},
        {"Edit", edit_items, 2u},
    };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 280), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx mb = egui_add_node(&ctx, root, TAG_MENUBAR, 0);
    CHECK(egui_menubar_set_menus(&ctx, mb, bar, 2u, on_desk_menubar_pick));
    egui_layout(&ctx);

    GuiRect r0, r1;
    CHECK(egui_menubar_item_rect(&ctx, mb, 0u, &r0));
    CHECK(egui_menubar_item_rect(&ctx, mb, 1u, &r1));
    egui_input_touch(&ctx, (int16_t)((r0.x1 + r0.x2) / 2), (int16_t)((r0.y1 + r0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r0.x1 + r0.x2) / 2), (int16_t)((r0.y1 + r0.y2) / 2), false);
    CHECK(egui_menu_is_open(&ctx));

    /* hover over "Prefs" -> opens depth 1 submenu */
    GuiRect m0, m1, m2;
    CHECK(egui_menu_level_rect(&ctx, 0u, &m0));
    egui_input_pointer_move(&ctx, (int16_t)(m0.x1 + 20), (int16_t)(m0.y1 + 4 + 26 + 10));
    CHECK(egui_menu_depth(&ctx) == 2u);
    CHECK(egui_menu_level_rect(&ctx, 1u, &m1));

    /* hover over "Encoding" in depth 1 -> opens depth 2 submenu */
    egui_input_pointer_move(&ctx, (int16_t)(m1.x1 + 20), (int16_t)(m1.y1 + 14));
    CHECK(egui_menu_depth(&ctx) == 3u);
    CHECK(egui_menu_level_rect(&ctx, 2u, &m2));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* click "UTF-8" in level 2 -> closes menu & fires path [1, 0, 0] */
    g_desk_mb_picks = 0;
    egui_input_touch(&ctx, (int16_t)(m2.x1 + 20), (int16_t)(m2.y1 + 14), true);
    egui_input_touch(&ctx, (int16_t)(m2.x1 + 20), (int16_t)(m2.y1 + 14), false);
    CHECK(!egui_menu_is_open(&ctx));
    CHECK(g_desk_mb_picks == 1 && g_desk_mb_menu == 0u && g_desk_mb_depth == 3u);
    CHECK(g_desk_mb_path[0] == 1u && g_desk_mb_path[1] == 0u && g_desk_mb_path[2] == 0u);

    /* right-edge flip check for submenu opened near screen_w */
    egui_menu_open(&ctx, 460, 20, file_items, 2u, NULL);
    GuiRect rm0, rm1;
    CHECK(egui_menu_level_rect(&ctx, 0u, &rm0));
    egui_input_pointer_move(&ctx, (int16_t)(rm0.x1 + 20), (int16_t)(rm0.y1 + 4 + 26 + 10));
    CHECK(egui_menu_level_rect(&ctx, 1u, &rm1));
    CHECK(rm1.x2 <= rm0.x1 + 2);
    egui_menu_close(&ctx);
}

static int g_desk_split_changes;

static void on_desk_split_change(GuiIdx node, int16_t ratio, void *user)
{
    (void)node;
    (void)ratio;
    (void)user;
    g_desk_split_changes++;
}

static void test_splitter_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    /* Horizontal outer splitter (406 x 300) containing left pane and right vertical splitter */
    GuiIdx hsp = egui_add_node(&ctx, root, TAG_SPLITTER, 0);
    egui_set_size(&ctx, hsp, 406, 300);
    CHECK(egui_splitter_configure(&ctx, hsp, EGUI_SPLIT_HORIZONTAL, 500));
    egui_splitter_set_sash_size(&ctx, hsp, 6);
    egui_splitter_set_min_sizes(&ctx, hsp, 60, 60);

    GuiIdx left_pane = egui_add_node(&ctx, hsp, TAG_BOX, 0);
    GuiIdx vsp = egui_add_node(&ctx, hsp, TAG_SPLITTER, 0);
    CHECK(egui_splitter_configure(&ctx, vsp, EGUI_SPLIT_VERTICAL, 500));
    egui_splitter_set_sash_size(&ctx, vsp, 6);
    egui_splitter_set_min_sizes(&ctx, vsp, 40, 40);
    egui_splitter_set_on_change(&ctx, vsp, on_desk_split_change);

    GuiIdx top_pane = egui_add_node(&ctx, vsp, TAG_BOX, 0);
    GuiIdx bot_pane = egui_add_node(&ctx, vsp, TAG_BOX, 0);
    egui_layout(&ctx);

    CHECK(ctx.nodes[left_pane].w == 200);
    CHECK(ctx.nodes[vsp].w == 200 && ctx.nodes[vsp].h == 300);
    /* 300 - 6 = 294 -> 147 / 147 */
    CHECK(ctx.nodes[top_pane].h == 147 && ctx.nodes[bot_pane].h == 147);

    GuiRect hsash, vsash;
    CHECK(egui_splitter_sash_rect(&ctx, hsp, &hsash));
    CHECK(egui_splitter_sash_rect(&ctx, vsp, &vsash));

    /* Hovering horizontal sash yields EGUI_CURSOR_RESIZE_H */
    egui_input_pointer_move(&ctx, (int16_t)(hsash.x1 + 2), (int16_t)(hsash.y1 + 20));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);

    /* Hovering nested vertical sash yields EGUI_CURSOR_RESIZE_V */
    egui_input_pointer_move(&ctx, (int16_t)(vsash.x1 + 20), (int16_t)(vsash.y1 + 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_V);

    /* Drag vertical sash up by 50px -> top_pane shrinks */
    g_desk_split_changes = 0;
    int16_t vx = (int16_t)(vsash.x1 + 20);
    int16_t vy0 = (int16_t)(vsash.y1 + 2);
    egui_input_touch(&ctx, vx, vy0, true);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_V);
    egui_input_touch(&ctx, vx, (int16_t)(vy0 - 50), true);
    egui_input_touch(&ctx, vx, (int16_t)(vy0 - 50), false);
    CHECK(g_desk_split_changes >= 1);
    CHECK(ctx.nodes[top_pane].h == 97 && ctx.nodes[bot_pane].h == 197);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(vsash.x1 + 4, (int16_t)(ctx.nodes[top_pane].y + ctx.nodes[top_pane].h + 1)) != 0u);
}

static void test_accordion_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx acc = egui_add_node(&ctx, root, TAG_ACCORDION, 0);
    egui_accordion_set_header_height(&ctx, acc, 30);
    egui_accordion_set_flags(&ctx, acc, EGUI_ACCORDION_MULTI);

    GuiIdx p0 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p0, 240, 50);
    GuiIdx p1 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p1, 240, 60);
    GuiIdx btn = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "Inspect");
    egui_set_size(&ctx, btn, 80, 28);

    static const char *const titles[2] = {"Layer A", "Layer B"};
    GuiIdx panels[2] = {p0, p1};
    CHECK(egui_accordion_set_sections(&ctx, acc, titles, panels, 2u));
    egui_accordion_set_expanded(&ctx, acc, 1u, true);
    egui_layout(&ctx);

    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(ctx.nodes[acc].h == 170);

    GuiRect h0, h1;
    CHECK(egui_accordion_header_rect(&ctx, acc, 0u, &h0));
    CHECK(egui_accordion_header_rect(&ctx, acc, 1u, &h1));
    CHECK(h1.y1 == h0.y1 + 30 + 50);

    /* Hovering header yields EGUI_CURSOR_POINTER; hovering empty panel yields EGUI_CURSOR_DEFAULT
     */
    egui_input_pointer_move(&ctx, (int16_t)(h0.x1 + 20), (int16_t)(h0.y1 + 15));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[p0].x + 200),
                            (int16_t)(ctx.nodes[p0].y + 40));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);

    /* Hovering child button inside panel yields EGUI_CURSOR_POINTER */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[btn].x + 10),
                            (int16_t)(ctx.nodes[btn].y + 10));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Clearing MULTI flag collapses extra sections down to lowest expanded bit (0) */
    egui_accordion_set_flags(&ctx, acc, 0u);
    egui_layout(&ctx);
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(ctx.nodes[acc].h == 110);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(h0.x1 + 4, h0.y1 + 15) == 0xFFE2E8F0u);
}

static void test_tree_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0);
    egui_set_size(&ctx, tr, 240, 110); /* 4 rows * 26 = 104 < body -> 8 items scrolls */

    GuiTreeItem items[8] = {
        {"Workspace", 0u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
        {"include", 1u, EGUI_TREE_EXPANDED, NULL, 0u},
        {"egui.h", 2u, 0u, NULL, 0u},
        {"locked", 2u, EGUI_TREE_DISABLED, NULL, 0u},
        {"src", 1u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
        {"core.c", 2u, 0u, NULL, 0u},
        {"tree.c", 2u, 0u, NULL, 0u},
        {"README.md", 0u, 0u, NULL, 0u}};
    CHECK(egui_tree_set_items(&ctx, tr, items, 8u));
    egui_tree_set_row_height(&ctx, tr, 26);
    egui_layout(&ctx);

    /* Disabled item (index 3) cannot be selected by click or keyboard */
    egui_tree_set_selected(&ctx, tr, 2);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    /* wait: let's focus via touch on row 2 first, then DOWN should skip disabled row 3 -> land on 4
     */
    GuiRect r2, c2, r3, c3;
    CHECK(egui_tree_item_rect(&ctx, tr, 2u, &r2, &c2));
    egui_input_touch(&ctx, (int16_t)(c2.x2 + 12), (int16_t)((r2.y1 + r2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(c2.x2 + 12), (int16_t)((r2.y1 + r2.y2) / 2), false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 2);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 4);

    /* Touch on disabled row 3 leaves selection unchanged */
    CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    egui_input_touch(&ctx, (int16_t)(c3.x2 + 12), (int16_t)((r3.y1 + r3.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(c3.x2 + 12), (int16_t)((r3.y1 + r3.y2) / 2), false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 4);

    /* Wheel scroll down advances scroll_y by 40 */
    int32_t s_before = egui_tree_get_scroll(&ctx, tr);
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[tr].x + 20), (int16_t)(ctx.nodes[tr].y + 20), 0, 40);
    CHECK(egui_tree_get_scroll(&ctx, tr) == s_before + 40);

    /* Scrollbar drag sets scroll_y to max */
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, tr, &sb_tr, &sb_th, &sb_ms) && sb_ms > 0);
    egui_input_touch(&ctx, sb_th.x1, sb_th.y1, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, false);
    CHECK(egui_tree_get_scroll(&ctx, tr) == sb_ms);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect r4, c4;
    CHECK(egui_tree_item_rect(&ctx, tr, 4u, &r4, &c4));
    CHECK(px_at(r4.x1 + 3, (int16_t)((r4.y1 + r4.y2) / 2)) == 0xFFDBEAFEu);
}

static void test_textarea_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 240, 80);

    char buf[512] = "Row1\nRow2\nRow3\nRow4\nRow5\nRow6\nRow7";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), "Type..."));
    egui_layout(&ctx);

    GuiRect body;
    int32_t max_s = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &max_s) && max_s > 0);

    /* Hovering textarea body yields EGUI_CURSOR_TEXT */
    egui_input_pointer_move(&ctx, (int16_t)(body.x1 + 20), (int16_t)(body.y1 + 10));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);

    /* Click to focus & verify IME rect is inside body */
    egui_input_touch(&ctx, (int16_t)(body.x1 + 10), (int16_t)(body.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 10), (int16_t)(body.y1 + 6), false);
    GuiRect ime_r;
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    CHECK(ime_r.x1 >= body.x1 && ime_r.y1 >= body.y1);

    /* UTF-8 multi-byte insertion & backspace */
    egui_textarea_set_caret(&ctx, ta, 0u);
    egui_input_text(&ctx, "\xE4\xB8\xAD\xE6\x96\x87");
    CHECK(egui_textarea_get_caret(&ctx, ta) == 6u);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 3u);

    /* NOWRAP disables soft-wrapping for long single lines */
    egui_textarea_set_text(&ctx, ta,
                           "this is a very long single line that would normally wrap across "
                           "multiple rows in 240px width");
    int32_t wrap_ms = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &wrap_ms));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_NOWRAP);
    int32_t nowrap_ms = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &nowrap_ms));
    CHECK(nowrap_ms == 0 && wrap_ms >= nowrap_ms);

    /* Wheel scroll + scrollbar drag on multi-line content */
    egui_textarea_set_flags(&ctx, ta, 0u);
    egui_textarea_set_text(&ctx, ta, "1\n2\n3\n4\n5\n6\n7\n8\n9\n10");
    egui_textarea_set_scroll(&ctx, ta, 0);
    egui_input_wheel(&ctx, (int16_t)(body.x1 + 20), (int16_t)(body.y1 + 20), 0, 30);
    CHECK(egui_textarea_get_scroll(&ctx, ta) == 30);

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, ta, &sb_tr, &sb_th, &sb_ms) && sb_ms > 0);
    egui_input_pointer_move(&ctx, sb_th.x1, sb_th.y1);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_input_touch(&ctx, sb_th.x1, sb_th.y1, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, false);
    CHECK(egui_textarea_get_scroll(&ctx, ta) == sb_ms);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(body.x1 + 4, body.y1 + 4) != 0u);
}

static int g_dt_prompt_submits;
static uint8_t g_dt_prompt_mods;

static void on_dt_prompt_submit(GuiIdx node, const char *text, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    (void)node;
    (void)text;
    g_dt_prompt_submits++;
    g_dt_prompt_mods = egui_input_get_mods(ctx);
}

static void test_key_mods_and_prompt_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    ctx.user_data = &ctx;
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 240, 72);
    char buf[256] = "prompt";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), "Ask..."));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);
    egui_textarea_set_on_submit(&ctx, ta, on_dt_prompt_submit);
    egui_layout(&ctx);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    egui_input_key_mod(&ctx, EGUI_KEY_END, EGUI_MOD_NONE, true);
    g_dt_prompt_submits = 0;
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_NONE, true);
    CHECK(g_dt_prompt_submits == 1 && g_dt_prompt_mods == EGUI_MOD_NONE);
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_SHIFT, true);
    CHECK(g_dt_prompt_submits == 1 && strcmp(egui_textarea_get_text(&ctx, ta), "prompt\n") == 0);
    egui_input_text(&ctx, "line2");
    egui_input_key_mod(&ctx, EGUI_KEY_UP, EGUI_MOD_SHIFT, true);
    uint16_t s0 = 0u, s1 = 0u;
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s1 == 12u && s0 < s1);

    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    egui_textarea_set_text(&ctx, ta, "1\n2\n3\n4\n5");
    egui_textarea_scroll_to_bottom(&ctx, ta);
    int32_t before = egui_textarea_get_scroll(&ctx, ta);
    CHECK(egui_textarea_append(&ctx, ta, "\n6\n7\n8", true));
    CHECK(egui_textarea_get_scroll(&ctx, ta) > before);
    CHECK(egui_textarea_is_at_bottom(&ctx, ta));
}

static void test_textarea_undo_redo_and_mono_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 260, 80);
    char buf[256] = "";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), NULL));
    egui_layout(&ctx);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 8), (int16_t)(ctx.nodes[ta].y + 8), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 8), (int16_t)(ctx.nodes[ta].y + 8), false);
    egui_input_text(&ctx, "abc");
    egui_input_key_mod(&ctx, EGUI_KEY_UNDO, EGUI_MOD_CTRL, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "") == 0);
    egui_input_key_mod(&ctx, EGUI_KEY_REDO, EGUI_MOD_CTRL, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "abc") == 0);

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);
    if (fb && egui_ft_has_mono(ft)) {
        int16_t mw_i = 0, mh_i = 0, mw_w = 0, mh_w = 0;
        fb->measure(fb->user, "iii", (uint8_t)(14u | EGUI_FONT_MONO), &mw_i, &mh_i);
        fb->measure(fb->user, "WWW", (uint8_t)(14u | EGUI_FONT_MONO), &mw_w, &mh_w);
        CHECK(mw_i > 0 && mw_i == mw_w && mh_i >= 14);
    }
    if (fb && egui_ft_has_bold(ft)) {
        int16_t bw = 0, bh = 0;
        fb->measure(fb->user, "Nova Bold", (uint8_t)(14u | EGUI_FONT_BOLD), &bw, &bh);
        CHECK(bw > 0 && bh >= 14);
    }

    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);

    GuiIdx fta = egui_add_node(&fctx, froot, TAG_TEXTAREA, 0);
    egui_set_size(&fctx, fta, 240, 60);
    char fbuf[128] = "const int x = 42;";
    CHECK(egui_textarea_bind(&fctx, fta, fbuf, (uint16_t)sizeof(fbuf), NULL));
    egui_textarea_set_flags(&fctx, fta, EGUI_TEXTAREA_MONO);

    static const GuiRichSpan mono_spans[] = {
        {"Run ", 0u, 0u, 0u},
        {"cmake --build", EGUI_RICH_MONO, 0u, 0u},
    };
    GuiIdx frt = egui_add_node(&fctx, froot, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&fctx, frt, 240, 48);
    CHECK(egui_richtext_set_spans(&fctx, frt, mono_spans, 2u));

    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);

    GuiColor ta_bg = px_at(fctx.nodes[fta].x + 2, fctx.nodes[fta].y + 2);
    bool ta_painted = false;
    for (int y = fctx.nodes[fta].y + 4;
         y < fctx.nodes[fta].y + fctx.nodes[fta].h - 4 && !ta_painted; y++) {
        for (int x = fctx.nodes[fta].x + 4; x < fctx.nodes[fta].x + fctx.nodes[fta].w - 4; x++) {
            if (px_at(x, y) != ta_bg) {
                ta_painted = true;
                break;
            }
        }
    }
    CHECK(ta_painted);

    GuiColor rt_bg = px_at(fctx.nodes[frt].x + 2, fctx.nodes[frt].y + 2);
    bool rt_painted = false;
    for (int y = fctx.nodes[frt].y + 4;
         y < fctx.nodes[frt].y + fctx.nodes[frt].h - 4 && !rt_painted; y++) {
        for (int x = fctx.nodes[frt].x + 4; x < fctx.nodes[frt].x + fctx.nodes[frt].w - 4; x++) {
            if (px_at(x, y) != rt_bg) {
                rt_painted = true;
                break;
            }
        }
    }
    CHECK(rt_painted);

    egui_ft_destroy(ft);
#endif
}

static int g_desk_mc_list_act;
static uint32_t g_desk_mc_list_row;
static int g_desk_mc_tree_act;
static uint16_t g_desk_mc_tree_item;

static void on_desk_mc_list_act(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    g_desk_mc_list_act++;
    g_desk_mc_list_row = row;
}

static void on_desk_mc_tree_act(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    g_desk_mc_tree_act++;
    g_desk_mc_tree_item = item_index;
}

static void test_multi_click_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* 1. TAG_INPUT: double-click selects word, triple-click selects all, timeout resets */
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, CLS_SEARCH);
    egui_set_size(&ctx, inp, 240, 32);
    char ibuf[64] = "hello world test";
    CHECK(egui_input_bind(&ctx, inp, ibuf, sizeof(ibuf), "ph"));

    /* 2. TAG_TEXTAREA: double-click selects word, triple-click selects line */
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, CLS_CARD);
    egui_set_size(&ctx, ta, 260, 80);
    char tabuf[128] = "alpha beta\ngamma delta";
    CHECK(egui_textarea_bind(&ctx, ta, tabuf, sizeof(tabuf), "ta"));

    /* 3. TAG_LIST: double-click on row fires on_activate */
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 200, 90);
    CHECK(egui_list_configure(&ctx, list, 4u, 24, desk_list_cell));
    egui_list_set_callbacks(&ctx, list, (void (*)(GuiIdx, uint32_t, void *))0, on_desk_mc_list_act);

    /* 4. TAG_TREE: double-click on leaf fires on_activate */
    static GuiTreeItem t_items[2] = {
        {"Root", 0u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
        {"LeafItem", 1u, 0u, NULL, 0u}};
    GuiIdx tree = egui_add_node(&ctx, root, TAG_TREE, 0);
    egui_set_size(&ctx, tree, 200, 70);
    CHECK(egui_tree_set_items(&ctx, tree, t_items, 2u));
    egui_tree_set_callbacks(&ctx, tree, (void (*)(GuiIdx, uint16_t, void *))0,
                            (void (*)(GuiIdx, uint16_t, bool, void *))0, on_desk_mc_tree_act);

    /* 5. TAG_DOCVIEW: double-click selects word, triple-click selects block */
    static const GuiDocBlock d_blocks[1] = {
        {EGUI_DOC_PARAGRAPH, 0u, 0u, NULL, 0u, 0u, "hello world block", 0u, 1u, NULL, NULL}};
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 260, 60);
    egui_docview_set_blocks(&ctx, dv, d_blocks, 1u);
    egui_docview_set_flags(&ctx, dv, EGUI_DOCVIEW_SELECTABLE);

    egui_layout(&ctx);

    int16_t ix = (int16_t)(ctx.nodes[inp].x + 12);
    int16_t iy = (int16_t)(ctx.nodes[inp].y + ctx.nodes[inp].h / 2);
    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    CHECK(egui_input_click_count(&ctx) == 1u);
    uint16_t s = 0u, e = 0u;
    CHECK(!egui_input_get_selection(&ctx, inp, &s, &e));

    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    CHECK(egui_input_click_count(&ctx) == 2u);
    CHECK(egui_input_get_selection(&ctx, inp, &s, &e) && s == 0u && e == 5u);

    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    CHECK(egui_input_click_count(&ctx) == 3u);
    CHECK(egui_input_get_selection(&ctx, inp, &s, &e) && s == 0u && e == 16u);

    /* 4th click wraps back to 1; timeout also resets to 1 */
    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    CHECK(egui_input_click_count(&ctx) == 1u);
    egui_tick(&ctx, EGUI_DBLCLICK_MS + 20u);
    egui_input_touch(&ctx, ix, iy, true);
    egui_input_touch(&ctx, ix, iy, false);
    CHECK(egui_input_click_count(&ctx) == 1u);

    /* TextArea double + triple click on first line */
    GuiRect ta_body;
    int32_t ta_ms = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &ta_body, &ta_ms));
    int16_t tx = (int16_t)(ta_body.x1 + 8);
    int16_t ty = (int16_t)(ta_body.y1 + 6);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    CHECK(egui_input_click_count(&ctx) == 2u);
    CHECK(egui_textarea_get_selection(&ctx, ta, &s, &e) && s == 0u && e == 5u);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    CHECK(egui_input_click_count(&ctx) == 3u);
    CHECK(egui_textarea_get_selection(&ctx, ta, &s, &e) && s == 0u && e == 10u);

    /* List double-click row 1 */
    g_desk_mc_list_act = 0;
    g_desk_mc_list_row = 999u;
    int16_t lx = (int16_t)(ctx.nodes[list].x + 24);
    int16_t ly = (int16_t)(ctx.nodes[list].y + 36);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_desk_mc_list_act == 0);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_desk_mc_list_act == 1 && g_desk_mc_list_row == 1u);

    /* Tree double-click leaf (row 1) */
    g_desk_mc_tree_act = 0;
    g_desk_mc_tree_item = 99u;
    GuiRect rbox, cbox;
    CHECK(egui_tree_item_rect(&ctx, tree, 1u, &rbox, &cbox));
    int16_t trx = (int16_t)(rbox.x1 + 40);
    int16_t try_y = (int16_t)((rbox.y1 + rbox.y2) / 2);
    egui_input_touch(&ctx, trx, try_y, true);
    egui_input_touch(&ctx, trx, try_y, false);
    CHECK(g_desk_mc_tree_act == 0);
    egui_input_touch(&ctx, trx, try_y, true);
    egui_input_touch(&ctx, trx, try_y, false);
    CHECK(g_desk_mc_tree_act == 1 && g_desk_mc_tree_item == 1u);

    /* DocView double-click word, triple-click whole block */
    int16_t dx = (int16_t)(ctx.nodes[dv].x + 18);
    int16_t dy = (int16_t)(ctx.nodes[dv].y + 18);
    uint32_t dsb = 0u, dso = 0u, deb = 0u, deo = 0u;
    egui_input_touch(&ctx, dx, dy, true);
    egui_input_touch(&ctx, dx, dy, false);
    egui_input_touch(&ctx, dx, dy, true);
    egui_input_touch(&ctx, dx, dy, false);
    CHECK(egui_docview_get_selection(&ctx, dv, &dsb, &dso, &deb, &deo));
    CHECK(dsb == 0u && deb == 0u && dso == 0u && deo == 5u);
    egui_input_touch(&ctx, dx, dy, true);
    egui_input_touch(&ctx, dx, dy, false);
    CHECK(egui_docview_get_selection(&ctx, dv, &dsb, &dso, &deb, &deo));
    CHECK(dsb == 0u && deb == 0u && dso == 0u && deo == 17u);
}

static void test_text_editing_baseline_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* 1. TAG_COMBOBOX: Shift/Ctrl selection, SelectAll, drag selection, replace on type */
    static const char *const c_items[3] = {"alpha", "beta", "gamma"};
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, CLS_SEARCH);
    egui_set_size(&ctx, cb, 220, 32);
    char cbuf[64] = "hello world";
    CHECK(egui_combobox_bind(&ctx, cb, cbuf, sizeof(cbuf), "Select..."));
    CHECK(egui_combobox_set_items(&ctx, cb, c_items, 3u));

    /* 2. TAG_INPUT: word jump, word delete, undo/redo */
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, CLS_SEARCH);
    egui_set_size(&ctx, inp, 220, 32);
    char ibuf[64] = "";
    CHECK(egui_input_bind(&ctx, inp, ibuf, sizeof(ibuf), "Input"));

    /* 3. TAG_TEXTAREA: NOWRAP scroll_x + wheel dx + Ctrl word ops */
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, CLS_CARD);
    egui_set_size(&ctx, ta, 160, 72);
    char tabuf[256] = "one two three four five six seven eight nine ten eleven twelve";
    CHECK(egui_textarea_bind(&ctx, ta, tabuf, sizeof(tabuf), "ta"));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_NOWRAP);

    egui_layout(&ctx);

    /* ComboBox tests */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 8), (int16_t)(ctx.nodes[cb].y + 16), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 8), (int16_t)(ctx.nodes[cb].y + 16), false);
    CHECK(ctx.focused_node == cb);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t cs = 0u, ce = 0u;
    CHECK(egui_combobox_get_selection(&ctx, cb, &cs, &ce) && cs == 0u && ce == 11u);
    egui_input_text(&ctx, "foo bar");
    CHECK(strcmp(cbuf, "foo bar") == 0);
    CHECK(!egui_combobox_get_selection(&ctx, cb, &cs, &ce));
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_CTRL | EGUI_MOD_SHIFT, true);
    CHECK(egui_combobox_get_selection(&ctx, cb, &cs, &ce) && cs == 4u && ce == 7u);
    egui_input_key_mod(&ctx, EGUI_KEY_BACKSPACE, 0u, true);
    CHECK(strcmp(cbuf, "foo ") == 0);

    /* ComboBox drag selection */
    egui_combobox_set_text(&ctx, cb, "abcdef");
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 6), (int16_t)(ctx.nodes[cb].y + 16), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 60), (int16_t)(ctx.nodes[cb].y + 16), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 60), (int16_t)(ctx.nodes[cb].y + 16), false);
    CHECK(egui_combobox_get_selection(&ctx, cb, &cs, &ce) && ce > cs);

    /* Input word navigation + undo/redo */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 8), (int16_t)(ctx.nodes[inp].y + 16), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 8), (int16_t)(ctx.nodes[inp].y + 16),
                     false);
    CHECK(ctx.focused_node == inp);
    egui_input_text(&ctx, "first ");
    egui_input_text(&ctx, "second");
    CHECK(strcmp(ibuf, "first second") == 0);
    CHECK(egui_input_can_undo(&ctx, inp));
    egui_input_key(&ctx, EGUI_KEY_UNDO, true);
    CHECK(strcmp(ibuf, "first ") == 0);
    CHECK(egui_input_can_redo(&ctx, inp));
    egui_input_key(&ctx, EGUI_KEY_REDO, true);
    CHECK(strcmp(ibuf, "first second") == 0);
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_CTRL | EGUI_MOD_SHIFT, true);
    CHECK(egui_input_get_selection(&ctx, inp, &cs, &ce) && cs == 6u && ce == 12u);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    egui_input_key_mod(&ctx, EGUI_KEY_BACKSPACE, EGUI_MOD_CTRL, true);
    CHECK(strcmp(ibuf, "first ") == 0);
    CHECK(egui_input_undo(&ctx, inp));
    CHECK(strcmp(ibuf, "first second") == 0);

    /* TextArea NOWRAP scroll_x + horizontal wheel + Ctrl word ops */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 12), (int16_t)(ctx.nodes[ta].y + 12), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 12), (int16_t)(ctx.nodes[ta].y + 12), false);
    CHECK(ctx.focused_node == ta);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_textarea_get_scroll_x(&ctx, ta) > 0);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_textarea_get_scroll_x(&ctx, ta) == 0);
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[ta].x + 20), (int16_t)(ctx.nodes[ta].y + 20), 40, 0);
    CHECK(egui_textarea_get_scroll_x(&ctx, ta) > 0);
    egui_textarea_set_scroll_x(&ctx, ta, 30000);
    int16_t max_sx = egui_textarea_get_scroll_x(&ctx, ta);
    CHECK(max_sx > 0 && max_sx < 30000);

    egui_input_key(&ctx, EGUI_KEY_END, true);
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_CTRL | EGUI_MOD_SHIFT, true);
    CHECK(egui_textarea_get_selection(&ctx, ta, &cs, &ce) && ce == strlen(tabuf));
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(strstr(tabuf, "twelve") == NULL);
    CHECK(egui_textarea_undo(&ctx, ta));
    CHECK(strstr(tabuf, "twelve") != NULL);
}

static void list_sx_cell(GuiIdx node, uint32_t row, uint8_t col, char *buf, uint16_t cap,
                         void *user)
{
    (void)node;
    (void)user;
    snprintf(buf, cap, "R%uC%u", (unsigned)row, (unsigned)col);
}

static void test_list_tree_scroll_x_and_badges_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* 1. LIST horizontal scroll */
    static const char *const k_hdrs[3] = {"ColA", "ColB", "ColC"};
    static const uint16_t k_w[3] = {140u, 140u, 140u};
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, CLS_CARD);
    egui_set_size(&ctx, list, 220, 100);
    CHECK(egui_list_configure(&ctx, list, 3u, 24, list_sx_cell));
    CHECK(egui_list_set_columns(&ctx, list, 3u, k_hdrs, k_w, 24));

    /* 2. TREE horizontal scroll, multi-select, and item badges */
    static GuiTreeItem items[5];
    memset(items, 0, sizeof(items));
    items[0].label = "src_root_folder";
    items[0].depth = 0u;
    items[0].flags = EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED;
    items[0].badge = "DIR";
    items[0].badge_color = EGUI_COL(0x16, 0xA3, 0x4A);
    items[1].label = "very_long_nested_source_file_name_for_scroll_x.c";
    items[1].depth = 1u;
    items[1].badge = "MOD";
    items[2].label = "second_child.c";
    items[2].depth = 1u;
    items[3].label = "disabled_leaf.c";
    items[3].depth = 1u;
    items[3].flags = EGUI_TREE_DISABLED;
    items[4].label = "top_sibling.md";
    items[4].depth = 0u;

    GuiIdx tree = egui_add_node(&ctx, root, TAG_TREE, CLS_CARD);
    egui_set_size(&ctx, tree, 180, 140);
    CHECK(egui_tree_set_items(&ctx, tree, items, 5u));
    egui_layout(&ctx);

    GuiRect lbody;
    int32_t lms = 0;
    CHECK(egui_list_viewport(&ctx, list, &lbody, &lms));
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cx[0] == lbody.x1 && cx[1] == (int16_t)(lbody.x1 + 140) && cw[2] == 140);

    egui_list_set_scroll_x(&ctx, list, 50);
    CHECK(egui_list_get_scroll_x(&ctx, list) == 50);
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cx[0] == (int16_t)(lbody.x1 - 50) && cx[1] == (int16_t)(lbody.x1 + 90));

    egui_input_wheel(&ctx, (int16_t)(lbody.x1 + 20), (int16_t)(lbody.y1 + 10), 25, 0);
    CHECK(egui_list_get_scroll_x(&ctx, list) == 75);
    egui_list_set_scroll_x(&ctx, list, 99999);
    int32_t lmax = egui_list_get_scroll_x(&ctx, list);
    CHECK(lmax > 100 && lmax < 99999);

    /* Tree scroll_x & wheel dx */
    GuiRect r0, c0_orig, c0_scrolled;
    CHECK(egui_tree_item_rect(&ctx, tree, 0u, &r0, &c0_orig));
    egui_tree_set_scroll_x(&ctx, tree, 20);
    CHECK(egui_tree_get_scroll_x(&ctx, tree) == 20);
    CHECK(egui_tree_item_rect(&ctx, tree, 0u, &r0, &c0_scrolled));
    CHECK(c0_scrolled.x1 == (int16_t)(c0_orig.x1 - 20));
    egui_input_wheel(&ctx, (int16_t)(r0.x1 + 20), (int16_t)(r0.y1 + 8), 15, 0);
    CHECK(egui_tree_get_scroll_x(&ctx, tree) == 35);
    egui_tree_set_scroll_x(&ctx, tree, 0);

    /* Render badge pixel check on row 0 */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    bool found_badge = false;
    for (int16_t y = r0.y1; y <= r0.y2 && !found_badge; y++) {
        for (int16_t x = (int16_t)(r0.x2 - 60); x <= r0.x2; x++) {
            if (px_at(x, y) == EGUI_COL(0x16, 0xA3, 0x4A)) {
                found_badge = true;
                break;
            }
        }
    }
    CHECK(found_badge);

    /* Tree multi-select API + Ctrl/Shift click + collapse pruning */
    egui_tree_set_multi_select(&ctx, tree, true);
    egui_tree_toggle_item_selected(&ctx, tree, 1u);
    egui_tree_toggle_item_selected(&ctx, tree, 4u);
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 2u);
    CHECK(egui_tree_is_item_selected(&ctx, tree, 1u));
    CHECK(egui_tree_is_item_selected(&ctx, tree, 4u));
    egui_tree_clear_selection(&ctx, tree);
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 0u);

    GuiRect r1, r2, r4, cdummy;
    CHECK(egui_tree_item_rect(&ctx, tree, 1u, &r1, &cdummy));
    CHECK(egui_tree_item_rect(&ctx, tree, 2u, &r2, &cdummy));
    CHECK(egui_tree_item_rect(&ctx, tree, 4u, &r4, &cdummy));
    egui_input_touch(&ctx, (int16_t)(r1.x1 + 30), (int16_t)((r1.y1 + r1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(r1.x1 + 30), (int16_t)((r1.y1 + r1.y2) / 2), false);
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 1u &&
          egui_tree_is_item_selected(&ctx, tree, 1u));

    ctx.key_mods = EGUI_MOD_CTRL;
    egui_input_touch(&ctx, (int16_t)(r4.x1 + 30), (int16_t)((r4.y1 + r4.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(r4.x1 + 30), (int16_t)((r4.y1 + r4.y2) / 2), false);
    ctx.key_mods = EGUI_MOD_NONE;
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 2u);
    CHECK(egui_tree_is_item_selected(&ctx, tree, 1u) && egui_tree_is_item_selected(&ctx, tree, 4u));

    /* Collapsing item 0 prunes hidden child item 1 from multi_items, leaving item 4 */
    egui_tree_set_expanded(&ctx, tree, 0u, false);
    CHECK(!egui_tree_is_item_selected(&ctx, tree, 1u));
    CHECK(egui_tree_is_item_selected(&ctx, tree, 4u));
    CHECK(egui_tree_get_selected_count(&ctx, tree) == 1u);

    /* Expand and test Shift range select (skipping disabled item 3) */
    egui_tree_set_expanded(&ctx, tree, 0u, true);
    egui_input_touch(&ctx, (int16_t)(r1.x1 + 30), (int16_t)((r1.y1 + r1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(r1.x1 + 30), (int16_t)((r1.y1 + r1.y2) / 2), false);
    ctx.key_mods = EGUI_MOD_SHIFT;
    egui_input_touch(&ctx, (int16_t)(r4.x1 + 30), (int16_t)((r4.y1 + r4.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(r4.x1 + 30), (int16_t)((r4.y1 + r4.y2) / 2), false);
    ctx.key_mods = EGUI_MOD_NONE;
    CHECK(egui_tree_is_item_selected(&ctx, tree, 1u));
    CHECK(egui_tree_is_item_selected(&ctx, tree, 2u));
    CHECK(!egui_tree_is_item_selected(&ctx, tree, 3u)); /* disabled */
    CHECK(egui_tree_is_item_selected(&ctx, tree, 4u));
}

typedef struct {
    int paints;
    int clicks;
    int keys;
    int destroys;
    int32_t value;
} DeskCustomState;

static void desk_cw_measure(const GuiCtx *ctx, GuiIdx node, const CssComputed *st, int16_t avail_w,
                            int32_t *out_w, int32_t *out_h, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)st;
    (void)avail_w;
    (void)wuser;
    if (*out_w < 120) *out_w = 120;
    if (*out_h < 48) *out_h = 48;
}

static void desk_cw_paint(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                          const CssComputed *st, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)st;
    DeskCustomState *cs = (DeskCustomState *)wuser;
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
        GuiRect lr = {(int16_t)(r.x1 - tile->x1), (int16_t)(r.y1 - tile->y1),
                      (int16_t)(r.x2 - tile->x1), (int16_t)(r.y2 - tile->y1)};
        egui_hal_fill_rect(buf, stride, lr, (GuiColor)0xFF10B981u);
    }
}

static bool desk_cw_touch(GuiCtx *ctx, GuiIdx node, int16_t x, int16_t y, uint8_t phase,
                          void *wuser)
{
    (void)ctx;
    (void)node;
    (void)x;
    (void)y;
    (void)wuser;
    return phase == EGUI_TOUCH_DOWN;
}

static bool desk_cw_key(GuiCtx *ctx, GuiIdx node, GuiKey key, bool pressed, void *wuser)
{
    (void)ctx;
    (void)node;
    DeskCustomState *cs = (DeskCustomState *)wuser;
    if (!pressed) return false;
    if (key == EGUI_KEY_UP) {
        cs->value += 10;
        cs->keys++;
        return true;
    }
    return false;
}

static GuiCursor desk_cw_cursor(const GuiCtx *ctx, GuiIdx node, void *wuser)
{
    (void)ctx;
    (void)node;
    (void)wuser;
    return EGUI_CURSOR_GRAB;
}

static void desk_cw_destroy(GuiIdx node, void *wuser, void *ctx_user)
{
    (void)node;
    (void)ctx_user;
    DeskCustomState *cs = (DeskCustomState *)wuser;
    cs->destroys++;
}

static void desk_cw_click(GuiIdx node, void *user)
{
    (void)node;
    DeskCustomState *cs = (DeskCustomState *)user;
    if (cs) cs->clicks++;
}

static void test_custom_widget_desktop(void)
{
    static const GuiCustomWidgetOps k_ops = {
        .name = "sparkline",
        .default_w = 100,
        .default_h = 40,
        .interactive = true,
        .focusable = true,
        .measure = desk_cw_measure,
        .paint = desk_cw_paint,
        .on_touch = desk_cw_touch,
        .on_key = desk_cw_key,
        .cursor = desk_cw_cursor,
        .on_destroy = desk_cw_destroy,
    };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 200), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    DeskCustomState cs;
    memset(&cs, 0, sizeof(cs));
    egui_set_user_data(&ctx, &cs);

    uint8_t tid = egui_custom_register(&ctx, &k_ops);
    CHECK(tid != EGUI_CUSTOM_TYPE_INVALID);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx cw = egui_add_custom_node(&ctx, root, tid, 0u, "custom", &cs);
    CHECK(cw != EGUI_NULL_IDX);
    egui_set_on_click(&ctx, cw, desk_cw_click);

    egui_layout(&ctx);
    CHECK(ctx.nodes[cw].w >= 120 && ctx.nodes[cw].h >= 48);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(cs.paints > 0);
    CHECK(px_at((int16_t)(ctx.nodes[cw].x + 8), (int16_t)(ctx.nodes[cw].y + 8)) ==
          (GuiColor)0xFF10B981u);

    int16_t hx = (int16_t)(ctx.nodes[cw].x + 12);
    int16_t hy = (int16_t)(ctx.nodes[cw].y + 12);
    egui_input_pointer_move(&ctx, hx, hy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_GRAB);

    egui_input_touch(&ctx, hx, hy, true);
    egui_input_touch(&ctx, hx, hy, false);
    CHECK(cs.clicks == 1);
    CHECK(ctx.focused_node == cw);

    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(cs.value == 10 && cs.keys == 1);

    egui_remove_node(&ctx, cw);
    CHECK(cs.destroys == 1);
    CHECK(egui_custom_get_user(&ctx, cw) == (void *)0);
}

#ifdef EGUI_USE_FREETYPE
static void noop_gpu_begin(void *u, int16_t w, int16_t h, uint16_t s)
{
    (void)u;
    (void)w;
    (void)h;
    (void)s;
}
static void noop_gpu_end(void *u)
{
    (void)u;
}
static void noop_gpu_rrect(void *u, GuiRect c, GuiRect b, int16_t r, GuiColor fc, bool df,
                           int16_t bw, GuiColor bc)
{
    (void)u;
    (void)c;
    (void)b;
    (void)r;
    (void)fc;
    (void)df;
    (void)bw;
    (void)bc;
}
#endif

static void test_review_regressions_desktop_widgets(void)
{
    /* 1. PageUp/PageDown in TAG_TEXTAREA and TAG_DOCVIEW. */
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 240), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0u);
    static char tbuf[512];
    memset(tbuf, 0, sizeof(tbuf));
    for (int i = 0; i < 20; i++) {
        size_t len = strlen(tbuf);
        (void)snprintf(tbuf + len, sizeof(tbuf) - len, "line %d\n", i);
    }
    CHECK(egui_textarea_bind(&ctx, ta, tbuf, (uint16_t)sizeof(tbuf), "ta"));
    egui_set_size(&ctx, ta, 260, 80);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 12), (int16_t)(ctx.nodes[ta].y + 12), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 12), (int16_t)(ctx.nodes[ta].y + 12), false);
    uint16_t c0 = egui_textarea_get_caret(&ctx, ta);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    uint16_t c1 = egui_textarea_get_caret(&ctx, ta);
    CHECK(c1 > c0);
    egui_input_key(&ctx, EGUI_KEY_PAGE_UP, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) <= c1);

    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    static GuiDocBlock blocks[16];
    for (int i = 0; i < 16; i++) {
        memset(&blocks[i], 0, sizeof(blocks[i]));
        blocks[i].kind = EGUI_DOC_PARAGRAPH;
        blocks[i].text = "paragraph line with enough text to scroll vertically";
        blocks[i].text_len = (uint32_t)strlen(blocks[i].text);
    }
    CHECK(egui_docview_set_blocks(&ctx, dv, blocks, 16u));
    egui_set_size(&ctx, dv, 260, 80);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[dv].x + 12), (int16_t)(ctx.nodes[dv].y + 12), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[dv].x + 12), (int16_t)(ctx.nodes[dv].y + 12), false);
    egui_docview_scroll_to(&ctx, dv, 0);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    int32_t sy1 = egui_docview_get_scroll(&ctx, dv);
    CHECK(sy1 > 0);
    egui_input_key(&ctx, EGUI_KEY_PAGE_UP, true);
    CHECK(egui_docview_get_scroll(&ctx, dv) < sy1);

#ifdef EGUI_USE_FREETYPE
    /* 2. FreeType paint callback in GPU mode with draw_glyph == NULL must not crash. */
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    if (ft && egui_ft_backend(ft)) {
        GuiCtx fctx;
        egui_init(&fctx, make_hal(320, 120), &g_pc_light_sheet);
        egui_set_font_backend(&fctx, egui_ft_backend(ft));
        GuiRenderBackend gpu_no_glyph;
        memset(&gpu_no_glyph, 0, sizeof(gpu_no_glyph));
        gpu_no_glyph.begin_frame = noop_gpu_begin;
        gpu_no_glyph.end_frame = noop_gpu_end;
        gpu_no_glyph.draw_rrect = noop_gpu_rrect;
        gpu_no_glyph.draw_glyph = NULL;
        egui_set_render_backend(&fctx, &gpu_no_glyph);
        GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
        GuiIdx lbl = egui_add_node(&fctx, froot, TAG_LABEL, 0u);
        egui_set_text(&fctx, lbl, "GPU no glyph");
        egui_layout(&fctx);
        egui_render_frame(&fctx, g_tile_ptrs);
        egui_ft_destroy(ft);
        CHECK(true);
    } else if (ft) {
        egui_ft_destroy(ft);
    }
#endif
}

void run_desktop_widgets_tests(void)
{
    test_review_regressions_desktop_widgets();
    test_input_password_readonly_filter_desktop();
    test_list_enhancements_desktop();
    test_tabs_enhancements_desktop();
    test_menubar_and_cascading_desktop();
    test_splitter_desktop();
    test_accordion_desktop();
    test_tree_desktop();
    test_textarea_desktop();
    test_key_mods_and_prompt_desktop();
    test_textarea_undo_redo_and_mono_desktop();
    test_multi_click_desktop();
    test_text_editing_baseline_desktop();
    test_list_tree_scroll_x_and_badges_desktop();
    test_custom_widget_desktop();
}
