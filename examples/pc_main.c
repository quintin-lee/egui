/*
 * examples/pc_main.c - Native PC Desktop Workbench for eGUI (EGUI_DESKTOP=1).
 * Features:
 *   - True resizable OS window + HiDPI + dynamic responsive layout
 *   - 32-bit ARGB8888 alpha blending + 4x4 AA rounded corners
 *   - FreeType2 + Fontconfig UTF-8 Chinese/English multi-size rendering
 *   - Scrollable list with mouse wheel & scrollbar
 *   - Editable UTF-8 search input (IME, selection, clipboard)
 */
#include "egui.h"
#include "egui_ft.h"
#include "font_ui.h"
#include "pc_port.h"
#include "pc_style_dark.h"
#include "pc_style_light.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *title;
    const char *badge;
    GuiIdx row_node;
    GuiIdx badge_btn;
} WorkItem;

static WorkItem g_items[] = {
    { "Core Layout Engine · 整数弹性布局引擎", "Active", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "ARGB8888 Compositor · 32位真彩透明合成", "Ready", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Anti-Aliased Rounded Rect · 4x4抗锯齿圆角", "Ready", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "FreeType2 CJK Font Cache · 中英混排缓存", "UTF-8", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "SDL2 Native Window · 原生可变分辨率", "PC", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Scroll Container · 滚轮与裁剪视口", "L3", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "UTF-8 Text Input · 文本编辑与输入法", "IME", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "STM32 DMA2D HAL · 嵌入式显示端口", "MCU", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "ESP32-S3 RGB/SPI Panel · 面板驱动", "MCU", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "AOT CSS Compiler · css2c 32位样式表", "Tool", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Hover & System Cursor · 悬停与原生光标", "UX", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Keyboard Focus Ring · Tab 键盘导航", "A11y", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Dark & Light Themes · F2 明暗主题切换", "Theme", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Translucent Modal · 半透明居中对话框", "Overlay", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Clipboard Integration · Ctrl+C/V 剪贴板", "OS", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Zero-Malloc MCU Core · 双配置共用核心", "Core", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Dirty Rect Scheduler · 局部脏矩形重绘", "Perf", EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Sanitizer Verification · ASan/UBSan 零泄漏", "QA", EGUI_NULL_IDX, EGUI_NULL_IDX },
};

#define ITEM_COUNT ((int)(sizeof(g_items) / sizeof(g_items[0])))

static GuiCtx g_ctx;
static EguiFtEngine *g_ft;
static bool g_dark;
static int g_level = 60;
static int16_t g_last_w;
static char g_filter[128];

static GuiIdx g_nav_btns[4];
static GuiIdx g_search, g_heading, g_count_label, g_level_label, g_track, g_fill;
static GuiIdx g_status_dot, g_modal_overlay, g_list_card;

static const char *g_nav_titles[4] = {
    "Overview · 系统概览",
    "Devices · 设备节点",
    "Logs · 运行日志",
    "Settings · 外观设置",
};

static bool contains_ci(const char *hay, const char *needle)
{
    if (!needle || !needle[0]) return true;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static void apply_level(void)
{
    const GuiNode *track = &g_ctx.nodes[g_track];
    int16_t fw = (int16_t)(track->w * g_level / 100);
    if (fw < 10) fw = 10;
    egui_set_size(&g_ctx, g_fill, fw, track->h);

    static char bufs[2][32];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "负载 Level: %d%%", g_level);
    egui_set_text(&g_ctx, g_level_label, bufs[cur]);
}

static void apply_filter(const char *q)
{
    int shown = 0;
    for (int i = 0; i < ITEM_COUNT; i++) {
        bool match = contains_ci(g_items[i].title, q) || contains_ci(g_items[i].badge, q);
        if (match) {
            egui_remove_class(&g_ctx, g_items[i].row_node, CLS_HIDDEN);
            shown++;
        } else {
            egui_add_class(&g_ctx, g_items[i].row_node, CLS_HIDDEN);
        }
    }
    static char cnt_bufs[2][64];
    static int cnt_cur;
    cnt_cur ^= 1;
    snprintf(cnt_bufs[cnt_cur], sizeof(cnt_bufs[cnt_cur]),
             "项目列表: %d / %d (支持滚轮与中英文筛选)", shown, ITEM_COUNT);
    egui_set_text(&g_ctx, g_count_label, cnt_bufs[cnt_cur]);
    egui_layout(&g_ctx);
}

static void on_filter_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)user;
    apply_filter(text);
}

static void on_theme_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_pc_toggle_theme();
}

static void on_open_modal(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_add_class(&g_ctx, g_modal_overlay, CLS_SHOWN);
    egui_remove_class(&g_ctx, g_status_dot, CLS_DOT_OFF);
    egui_add_class(&g_ctx, g_status_dot, CLS_DOT_OK);
}

static void on_close_modal(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_remove_class(&g_ctx, g_modal_overlay, CLS_SHOWN);
}

static void on_nav_click(GuiIdx node, void *user)
{
    (void)user;
    for (int i = 0; i < 4; i++) {
        bool active = (g_nav_btns[i] == node);
        egui_set_state(&g_ctx, g_nav_btns[i], ST_CHECKED, active);
        if (active) egui_set_text(&g_ctx, g_heading, g_nav_titles[i]);
    }
}

static void on_toggle_chip(GuiIdx node, void *user)
{
    (void)user;
    egui_toggle_state(&g_ctx, node, ST_CHECKED);
}

static void on_level_down(GuiIdx node, void *user)
{
    (void)node;
    int *lvl = (int *)user;
    if (*lvl > 0) *lvl -= 10;
    apply_level();
}

static void on_level_up(GuiIdx node, void *user)
{
    (void)node;
    int *lvl = (int *)user;
    if (*lvl < 100) *lvl += 10;
    apply_level();
}

void egui_pc_toggle_theme(void)
{
    g_dark = !g_dark;
    egui_set_theme(&g_ctx, g_dark ? &g_pc_dark_sheet : &g_pc_light_sheet);
}

static void build_desktop_ui(void)
{
    egui_init(&g_ctx, pc_hal(), &g_pc_light_sheet);
    egui_set_font(&g_ctx, &g_font_ui);
#ifdef EGUI_USE_FREETYPE
    g_ft = egui_ft_create(NULL, NULL);
    if (g_ft) egui_set_font_backend(&g_ctx, egui_ft_backend(g_ft));
#endif
    egui_set_user_data(&g_ctx, &g_level);

    GuiIdx root = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* top bar */
    GuiIdx topbar = egui_add_node(&g_ctx, root, TAG_BOX, CLS_TOPBAR);
    GuiIdx brand = egui_add_node(&g_ctx, topbar, TAG_LABEL, CLS_BRAND);
    egui_set_text(&g_ctx, brand, "eGUI Desktop · 桌面工作台");

    g_search = egui_add_node(&g_ctx, topbar, TAG_INPUT, CLS_SEARCH);
    egui_input_bind(&g_ctx, g_search, g_filter, sizeof(g_filter), "搜索项目 / Filter (支持中文)...");
    egui_input_set_callbacks(&g_ctx, g_search, on_filter_change, NULL);

    GuiIdx theme_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, theme_btn, "Theme · 主题");
    egui_set_on_click(&g_ctx, theme_btn, on_theme_click);

    GuiIdx modal_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, modal_btn, "Dialog · 弹窗");
    egui_set_on_click(&g_ctx, modal_btn, on_open_modal);

    /* split body: sidebar + main content */
    GuiIdx workspace = egui_add_node(&g_ctx, root, TAG_BOX, CLS_WORKSPACE);
    GuiIdx sidebar = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_SIDEBAR);
    GuiIdx nav_hdr = egui_add_node(&g_ctx, sidebar, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, nav_hdr, "NAVIGATION 导航");

    static const char *nav_labels[4] = {
        "Overview 概览", "Devices 设备", "Logs 日志", "Settings 设置"
    };
    for (int i = 0; i < 4; i++) {
        g_nav_btns[i] = egui_add_node(&g_ctx, sidebar, TAG_BTN, CLS_NAV);
        egui_set_text(&g_ctx, g_nav_btns[i], nav_labels[i]);
        egui_set_on_click(&g_ctx, g_nav_btns[i], on_nav_click);
    }
    egui_set_state(&g_ctx, g_nav_btns[0], ST_CHECKED, true);

    (void)egui_add_node(&g_ctx, sidebar, TAG_BOX, CLS_GROW);
    GuiIdx ver = egui_add_node(&g_ctx, sidebar, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, ver, "32-bit ARGB8888 · Native");

    GuiIdx main_pane = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_MAIN_PANE);

    /* control & status card */
    GuiIdx card = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_CARD);
    GuiIdx head_row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    g_status_dot = egui_add_node(&g_ctx, head_row, TAG_BOX, CLS_DOT_OFF);
    g_heading = egui_add_node(&g_ctx, head_row, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, g_heading, g_nav_titles[0]);
    (void)egui_add_node(&g_ctx, head_row, TAG_BOX, CLS_GROW);
    g_level_label = egui_add_node(&g_ctx, head_row, TAG_LABEL, CLS_MUTED);

    g_track = egui_add_node(&g_ctx, card, TAG_LABEL, CLS_TRACK);
    g_fill = egui_add_node(&g_ctx, g_track, TAG_BOX, CLS_FILL);

    GuiIdx ctrl_row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    GuiIdx minus = egui_add_node(&g_ctx, ctrl_row, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, minus, "-10%");
    egui_set_on_click(&g_ctx, minus, on_level_down);
    GuiIdx plus = egui_add_node(&g_ctx, ctrl_row, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, plus, "+10%");
    egui_set_on_click(&g_ctx, plus, on_level_up);
    GuiIdx auto_chip = egui_add_node(&g_ctx, ctrl_row, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, auto_chip, "Auto 自动");
    egui_set_on_click(&g_ctx, auto_chip, on_toggle_chip);
    (void)egui_add_node(&g_ctx, ctrl_row, TAG_BOX, CLS_GROW);
    g_count_label = egui_add_node(&g_ctx, ctrl_row, TAG_LABEL, CLS_MUTED);

    /* scrollable items container */
    g_list_card = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    for (int i = 0; i < ITEM_COUNT; i++) {
        GuiIdx row = egui_add_node(&g_ctx, g_list_card, TAG_BOX, CLS_LIST_ITEM);
        GuiIdx lbl = egui_add_node(&g_ctx, row, TAG_LABEL, CLS_BODY);
        egui_set_text(&g_ctx, lbl, g_items[i].title);
        (void)egui_add_node(&g_ctx, row, TAG_BOX, CLS_GROW);
        GuiIdx b = egui_add_node(&g_ctx, row, TAG_BTN, CLS_BADGE);
        egui_set_text(&g_ctx, b, g_items[i].badge);
        egui_set_on_click(&g_ctx, b, on_toggle_chip);
        g_items[i].row_node = row;
        g_items[i].badge_btn = b;
    }

    /* centered translucent overlay modal */
    g_modal_overlay = egui_add_node(&g_ctx, root, TAG_BOX, CLS_OVERLAY);
    GuiIdx mcard = egui_add_node(&g_ctx, g_modal_overlay, TAG_BOX, CLS_MODAL_CARD);
    GuiIdx mtitle = egui_add_node(&g_ctx, mcard, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, mtitle, "Desktop Modal · 确认对话框");
    GuiIdx mdesc = egui_add_node(&g_ctx, mcard, TAG_LABEL, CLS_BODY);
    egui_set_text(&g_ctx, mdesc, "32-bit RGBA 半透明背景遮罩与居中布局");
    GuiIdx mrow = egui_add_node(&g_ctx, mcard, TAG_BOX, CLS_ROW);
    (void)egui_add_node(&g_ctx, mrow, TAG_BOX, CLS_GROW);
    GuiIdx ok = egui_add_node(&g_ctx, mrow, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, ok, "Close 关闭");
    egui_set_on_click(&g_ctx, ok, on_close_modal);

    egui_layout(&g_ctx);
    g_last_w = g_ctx.hal.screen_w;
    apply_level();
    apply_filter(g_filter);
    egui_layout(&g_ctx);
}

static void sync_responsive_bars(void)
{
    if (g_ctx.hal.screen_w != g_last_w) {
        egui_layout(&g_ctx);
        g_last_w = g_ctx.hal.screen_w;
        apply_level();
        egui_layout(&g_ctx);
    }
}

static void run_headless_script(int argc, char **argv, const char *dump)
{
    egui_render_frame(&g_ctx, pc_tile_bufs());
    for (int i = 1; i < argc; i++) {
        int x = 0, y = 0, w = 0, h = 0, dy = 0;
        if (!strcmp(argv[i], "--resize") && i + 1 < argc &&
            sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
            pc_resize_surface(&g_ctx, w, h);
            sync_responsive_bars();
        } else if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
            const char *th = argv[++i];
            g_dark = (strcmp(th, "dark") == 0);
            egui_set_theme(&g_ctx, g_dark ? &g_pc_dark_sheet : &g_pc_light_sheet);
        } else if (!strcmp(argv[i], "--click") && i + 1 < argc &&
                   sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
            egui_input_pointer_move(&g_ctx, (int16_t)x, (int16_t)y);
            egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true);
            egui_render_frame(&g_ctx, pc_tile_bufs());
            egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, false);
        } else if (!strcmp(argv[i], "--focus-search")) {
            const GuiNode *sn = &g_ctx.nodes[g_search];
            egui_input_touch(&g_ctx, (int16_t)(sn->x + 6), (int16_t)(sn->y + 6), true);
            egui_input_touch(&g_ctx, (int16_t)(sn->x + 6), (int16_t)(sn->y + 6), false);
        } else if (!strcmp(argv[i], "--type") && i + 1 < argc) {
            egui_input_text(&g_ctx, argv[++i]);
        } else if (!strcmp(argv[i], "--wheel") && i + 1 < argc) {
            dy = atoi(argv[++i]);
            const GuiNode *ln = &g_ctx.nodes[g_list_card];
            egui_input_wheel(&g_ctx, (int16_t)(ln->x + 20), (int16_t)(ln->y + 20), 0, (int16_t)dy);
        } else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
            const char *k = argv[++i];
            if (!strcmp(k, "tab")) egui_input_key(&g_ctx, EGUI_KEY_TAB, true);
            else if (!strcmp(k, "shift-tab")) egui_input_key(&g_ctx, EGUI_KEY_SHIFT_TAB, true);
            else if (!strcmp(k, "enter")) egui_input_key(&g_ctx, EGUI_KEY_ENTER, true);
            else if (!strcmp(k, "backspace")) egui_input_key(&g_ctx, EGUI_KEY_BACKSPACE, true);
            else if (!strcmp(k, "select-all")) egui_input_key(&g_ctx, EGUI_KEY_SELECT_ALL, true);
            else if (!strcmp(k, "page-down")) egui_input_key(&g_ctx, EGUI_KEY_PAGE_DOWN, true);
            else if (!strcmp(k, "page-up")) egui_input_key(&g_ctx, EGUI_KEY_PAGE_UP, true);
        }
        egui_render_frame(&g_ctx, pc_tile_bufs());
    }
    pc_dump_ppm(dump);
}

int main(int argc, char **argv)
{
    PcPortConfig cfg = {
        .title = "eGUI Desktop · 原生桌面示例",
        .width = 960,
        .height = 640,
        .min_width = 520,
        .min_height = 380,
        .headless = 0,
    };
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        int w = 0, h = 0;
        if (!strcmp(argv[i], "--headless")) cfg.headless = 1;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc &&
                 sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
            cfg.width = w;
            cfg.height = h;
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
            dump = argv[++i];
        }
    }
    if (cfg.headless && !dump) dump = "egui_pc_frame.ppm";
    if (pc_init(&cfg) != 0) return 1;

    build_desktop_ui();

    if (cfg.headless) {
        run_headless_script(argc, argv, dump);
    } else {
        int redraw = 1;
        for (;;) {
            if (!pc_poll(&g_ctx, &redraw, 100)) break;
            sync_responsive_bars();
            if (redraw || g_ctx.has_dirty) {
                egui_render_frame(&g_ctx, pc_tile_bufs());
                pc_present();
                redraw = 0;
            }
        }
    }

    if (g_ft) egui_ft_destroy(g_ft);
    pc_shutdown();
    return 0;
}
