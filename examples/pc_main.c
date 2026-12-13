/*
 * examples/pc_main.c - Native PC Desktop Workbench for eGUI (EGUI_DESKTOP=1).
 * Features:
 *   - True resizable OS window + HiDPI + dynamic responsive layout
 *   - 32-bit ARGB8888 alpha blending + 4x4 AA rounded corners
 *   - FreeType2 + Fontconfig UTF-8 Chinese/English multi-size rendering
 *   - Full widget set: box, btn, label (wrapped), input, checkbox, switch, radio,
 *     progress, slider, select, divider, image, modal, tabs, spinbox + tooltip/toast
 */
#include "egui.h"
#include "egui_ft.h"
#include "font_ui.h"
#include "pc_logo.h"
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
    uint8_t cat; /* 1 = Desktop, 2 = MCU & HAL, 3 = Toolchain */
    GuiIdx row_node;
    GuiIdx badge_btn;
} WorkItem;

static WorkItem g_items[] = {
    { "Core Layout Engine · 整数弹性布局引擎", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "ARGB8888 Compositor · 32位真彩透明合成", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Anti-Aliased Rounded Rect · 4x4抗锯齿圆角", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "FreeType2 CJK Font Cache · 中英混排缓存", "UTF-8", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "SDL2 Native Window · 原生可变分辨率", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Scroll Container · 滚轮与裁剪视口", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "UTF-8 Text Input · 文本编辑与输入法", "IME", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Slider & Progress · 滑块与进度条控件", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Select Dropdown · 弹出下拉选择框", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Checkbox, Switch & Radio · 开关与单复选", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "STM32 DMA2D HAL · 嵌入式显示端口", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "ESP32-S3 RGB/SPI Panel · 面板驱动", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Zero-Malloc MCU Core · 双配置共用核心", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Dirty Rect Scheduler · 局部脏矩形重绘", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "AOT CSS Compiler · css2c 32位样式表", "Tool", 3, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "1bpp Font Baker · font2c 点阵字体烘焙", "Tool", 3, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Translucent Modal · 半透明居中对话框", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX },
    { "Sanitizer Verification · ASan/UBSan 零泄漏", "Tool", 3, EGUI_NULL_IDX, EGUI_NULL_IDX },
};

#define ITEM_COUNT ((int)(sizeof(g_items) / sizeof(g_items[0])))

static const char *const g_view_opts[] = {
    "All · 全部模块",
    "Desktop · 桌面引擎",
    "MCU & HAL · 嵌入式",
    "Toolchain · 工具链",
};

static GuiCtx g_ctx;
static EguiFtEngine *g_ft;
static bool g_dark;
static int g_level = 60;
static char g_filter[128];

static GuiIdx g_nav_btns[4];
static GuiIdx g_radios[3];
static GuiIdx g_search, g_heading, g_count_label, g_level_label;
static GuiIdx g_progress, g_slider, g_spinbox, g_select, g_tabs, g_theme_switch, g_badges_chk;
static GuiIdx g_status_dot, g_modal, g_list_card, g_panel_wrap, g_panel_arch;
static GuiIdx g_tab_panels[3];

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

static void sync_level_ui(int16_t val)
{
    g_level = val;
    egui_set_value(&g_ctx, g_progress, val);
    egui_set_value(&g_ctx, g_slider, val);
    egui_set_value(&g_ctx, g_spinbox, val);
    static char bufs[2][32];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "负载 Level: %d%%", g_level);
    egui_set_text(&g_ctx, g_level_label, bufs[cur]);
}

static void apply_filter(void)
{
    int shown = 0;
    uint16_t cat_filter = egui_select_get_index(&g_ctx, g_select);
    bool only_ready = (g_ctx.nodes[g_radios[1]].state & ST_CHECKED) != 0;
    bool only_mcu = (g_ctx.nodes[g_radios[2]].state & ST_CHECKED) != 0;
    bool show_badges = (g_ctx.nodes[g_badges_chk].state & ST_CHECKED) != 0;

    for (int i = 0; i < ITEM_COUNT; i++) {
        bool match = contains_ci(g_items[i].title, g_filter) || contains_ci(g_items[i].badge, g_filter);
        if (cat_filter != 0 && g_items[i].cat != cat_filter) match = false;
        if (only_ready && strcmp(g_items[i].badge, "Ready") != 0) match = false;
        if (only_mcu && strcmp(g_items[i].badge, "MCU") != 0) match = false;

        if (match) {
            egui_remove_class(&g_ctx, g_items[i].row_node, CLS_HIDDEN);
            shown++;
        } else {
            egui_add_class(&g_ctx, g_items[i].row_node, CLS_HIDDEN);
        }
        if (show_badges) egui_remove_class(&g_ctx, g_items[i].badge_btn, CLS_HIDDEN);
        else egui_add_class(&g_ctx, g_items[i].badge_btn, CLS_HIDDEN);
    }

    static char cnt_bufs[2][64];
    static int cnt_cur;
    cnt_cur ^= 1;
    snprintf(cnt_bufs[cnt_cur], sizeof(cnt_bufs[cnt_cur]), "显示 %d / %d 项", shown, ITEM_COUNT);
    egui_set_text(&g_ctx, g_count_label, cnt_bufs[cnt_cur]);
    egui_layout(&g_ctx);
}

static void on_filter_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    apply_filter();
}

static void on_slider_change(GuiIdx node, int16_t value, void *user)
{
    (void)node;
    (void)user;
    sync_level_ui(value);
}

static void on_spin_change(GuiIdx node, int16_t value, void *user)
{
    (void)node;
    (void)user;
    sync_level_ui(value);
}

static void on_tab_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    static const char *const msg[3] = {
        "视图: 模块列表 / Modules",
        "视图: 排版与浮层 / Layout & Overlays",
        "视图: 双端架构 / Architecture"
    };
    if (index < 3) egui_toast_show(&g_ctx, msg[index], EGUI_TOAST_INFO, 1800u);
}

static void on_select_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)index;
    (void)user;
    apply_filter();
}

static void on_filter_widget_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    apply_filter();
}

static void on_theme_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_pc_toggle_theme();
}

static void on_switch_theme(GuiIdx node, void *user)
{
    (void)user;
    g_dark = (g_ctx.nodes[node].state & ST_CHECKED) != 0;
    egui_set_theme(&g_ctx, g_dark ? &g_pc_dark_sheet : &g_pc_light_sheet);
    egui_toast_show(&g_ctx, g_dark ? "Dark Theme · 暗色主题" : "Light Theme · 亮色主题",
                    EGUI_TOAST_INFO, 2000u);
}

static void on_open_modal(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_modal_open(&g_ctx, g_modal, true, NULL);
    egui_remove_class(&g_ctx, g_status_dot, CLS_DOT_OFF);
    egui_add_class(&g_ctx, g_status_dot, CLS_DOT_OK);
}

static void on_close_modal(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_modal_close(&g_ctx);
    egui_toast_show(&g_ctx, "Confirmed · 对话框已确认关闭", EGUI_TOAST_SUCCESS, 2200u);
}

static void on_toast_demo_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_toast_show(&g_ctx, "Toast 通知支持自动倒计时与多行文本自动折行。",
                    EGUI_TOAST_WARN, 2500u);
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

void egui_pc_toggle_theme(void)
{
    g_dark = !g_dark;
    egui_set_state(&g_ctx, g_theme_switch, ST_CHECKED, g_dark);
    egui_set_theme(&g_ctx, g_dark ? &g_pc_dark_sheet : &g_pc_light_sheet);
    egui_toast_show(&g_ctx, g_dark ? "Dark Theme · 暗色主题" : "Light Theme · 亮色主题",
                    EGUI_TOAST_INFO, 2000u);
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
    GuiIdx logo = egui_add_node(&g_ctx, topbar, TAG_IMAGE, 0);
    egui_image_set(&g_ctx, logo, &g_pc_logo);
    GuiIdx brand = egui_add_node(&g_ctx, topbar, TAG_LABEL, CLS_BRAND);
    egui_set_text(&g_ctx, brand, "eGUI Desktop · 桌面工作台");

    g_search = egui_add_node(&g_ctx, topbar, TAG_INPUT, CLS_SEARCH);
    egui_input_bind(&g_ctx, g_search, g_filter, sizeof(g_filter), "搜索项目 / Filter (支持中文)...");
    egui_input_set_callbacks(&g_ctx, g_search, on_filter_change, NULL);

    GuiIdx theme_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, theme_btn, "Theme · 主题");
    egui_set_on_click(&g_ctx, theme_btn, on_theme_click);
    egui_set_tooltip(&g_ctx, theme_btn, "切换 Light / Dark 主题 (F2)");

    GuiIdx modal_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, modal_btn, "Dialog · 弹窗");
    egui_set_on_click(&g_ctx, modal_btn, on_open_modal);
    egui_set_tooltip(&g_ctx, modal_btn, "打开原生居中 Modal 对话框 (焦点陷阱 + Esc)");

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

    (void)egui_add_node(&g_ctx, sidebar, TAG_DIVIDER, 0);
    GuiIdx pref_hdr = egui_add_node(&g_ctx, sidebar, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, pref_hdr, "PREFERENCES 偏好");

    g_theme_switch = egui_add_node(&g_ctx, sidebar, TAG_SWITCH, 0);
    egui_set_text(&g_ctx, g_theme_switch, "Dark 暗色");
    egui_set_on_click(&g_ctx, g_theme_switch, on_switch_theme);

    g_badges_chk = egui_add_node(&g_ctx, sidebar, TAG_CHECKBOX, 0);
    egui_set_text(&g_ctx, g_badges_chk, "Badges 标签");
    egui_set_state(&g_ctx, g_badges_chk, ST_CHECKED, true);
    egui_set_on_click(&g_ctx, g_badges_chk, on_filter_widget_click);

    (void)egui_add_node(&g_ctx, sidebar, TAG_BOX, CLS_GROW);
    GuiIdx ver = egui_add_node(&g_ctx, sidebar, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, ver, "15 Widgets · ARGB8888");

    GuiIdx main_pane = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_MAIN_PANE);

    /* control & status card */
    GuiIdx card = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_CARD);
    GuiIdx head_row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    g_status_dot = egui_add_node(&g_ctx, head_row, TAG_BOX, CLS_DOT_OFF);
    g_heading = egui_add_node(&g_ctx, head_row, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, g_heading, g_nav_titles[0]);
    (void)egui_add_node(&g_ctx, head_row, TAG_BOX, CLS_GROW);
    g_level_label = egui_add_node(&g_ctx, head_row, TAG_LABEL, CLS_MUTED);

    g_progress = egui_add_node(&g_ctx, card, TAG_PROGRESS, 0);
    egui_set_range(&g_ctx, g_progress, 0, 100, (int16_t)g_level, 1);

    g_slider = egui_add_node(&g_ctx, card, TAG_SLIDER, 0);
    egui_set_range(&g_ctx, g_slider, 0, 100, (int16_t)g_level, 5);
    egui_set_on_value_change(&g_ctx, g_slider, on_slider_change);

    (void)egui_add_node(&g_ctx, card, TAG_DIVIDER, 0);

    GuiIdx ctrl_row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    static const char *radio_labels[3] = { "All 全部", "Ready 就绪", "MCU" };
    for (int i = 0; i < 3; i++) {
        g_radios[i] = egui_add_node(&g_ctx, ctrl_row, TAG_RADIO, 0);
        egui_set_text(&g_ctx, g_radios[i], radio_labels[i]);
        egui_set_on_click(&g_ctx, g_radios[i], on_filter_widget_click);
    }
    egui_set_state(&g_ctx, g_radios[0], ST_CHECKED, true);

    (void)egui_add_node(&g_ctx, ctrl_row, TAG_BOX, CLS_GROW);
    g_spinbox = egui_add_node(&g_ctx, ctrl_row, TAG_SPINBOX, 0);
    egui_set_range(&g_ctx, g_spinbox, 0, 100, (int16_t)g_level, 5);
    egui_set_text(&g_ctx, g_spinbox, "%");
    egui_set_on_value_change(&g_ctx, g_spinbox, on_spin_change);
    egui_set_tooltip(&g_ctx, g_spinbox, "SpinBox 数字步进器 (支持点击/方向键/滚轮)");

    g_count_label = egui_add_node(&g_ctx, ctrl_row, TAG_LABEL, CLS_MUTED);
    g_select = egui_add_node(&g_ctx, ctrl_row, TAG_SELECT, 0);
    egui_select_set_options(&g_ctx, g_select, g_view_opts,
                            (uint16_t)(sizeof(g_view_opts) / sizeof(g_view_opts[0])), 0);
    egui_select_set_on_change(&g_ctx, g_select, on_select_change);

    /* tabs bar switching 3 live panels */
    static const char *const tab_labels[3] = {
        "Modules · 模块列表", "Wrap & Overlay · 折行与浮层", "Architecture · 双端架构"
    };
    g_tabs = egui_add_node(&g_ctx, main_pane, TAG_TABS, 0);
    egui_tabs_set_items(&g_ctx, g_tabs, tab_labels, 3, 0);
    egui_tabs_set_on_change(&g_ctx, g_tabs, on_tab_change);

    /* tab 0: scrollable items container */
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

    /* tab 1: wrapped text + overlay/toast playground */
    g_panel_wrap = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    GuiIdx wrap_title = egui_add_node(&g_ctx, g_panel_wrap, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, wrap_title, "Multi-line Word Wrap & Unified Overlays");
    GuiIdx wrap_body = egui_add_node(&g_ctx, g_panel_wrap, TAG_LABEL, CLS_WRAP);
    egui_set_text(&g_ctx, wrap_body,
                  "eGUI 支持零堆分配的中英文自动折行 (white-space: normal)、"
                  "AOT 图像资源编译 (tools/img2c.py) 以及统一浮层管理："
                  "居中模态对话框 Modal (焦点陷阱与 Esc 关闭)、悬停提示 Tooltip 与定时通知 Toast。");
    (void)egui_add_node(&g_ctx, g_panel_wrap, TAG_DIVIDER, 0);
    GuiIdx play_row = egui_add_node(&g_ctx, g_panel_wrap, TAG_BOX, CLS_ROW);
    GuiIdx toast_btn = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, toast_btn, "Trigger Toast · 触发通知");
    egui_set_on_click(&g_ctx, toast_btn, on_toast_demo_btn);
    GuiIdx dlg_btn2 = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, dlg_btn2, "Open Modal · 打开模态框");
    egui_set_on_click(&g_ctx, dlg_btn2, on_open_modal);

    /* tab 2: dual-profile architecture panel */
    g_panel_arch = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    GuiIdx arch_title = egui_add_node(&g_ctx, g_panel_arch, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, arch_title, "MCU (EGUI_DESKTOP=0) + PC (EGUI_DESKTOP=1)");
    GuiIdx arch_body = egui_add_node(&g_ctx, g_panel_arch, TAG_LABEL, CLS_WRAP);
    egui_set_text(&g_ctx, arch_body,
                  "同一套 C11 核心同时服务 STM32/ESP32/RISC-V (RGB565、零 malloc、零浮点) "
                  "与桌面操作系统 (ARGB8888、FreeType2 UTF-8、4x4 抗锯齿圆角、原生 SDL2 窗口)。\n"
                  "新增控件：Image、Modal、Tabs、SpinBox，以及通用 Tooltip/Toast/egui_tick 调度。");

    g_tab_panels[0] = g_list_card;
    g_tab_panels[1] = g_panel_wrap;
    g_tab_panels[2] = g_panel_arch;
    egui_tabs_set_panels(&g_ctx, g_tabs, g_tab_panels, 3);

    /* native TAG_MODAL overlay */
    g_modal = egui_add_node(&g_ctx, root, TAG_MODAL, 0);
    GuiIdx mtitle = egui_add_node(&g_ctx, g_modal, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, mtitle, "Native Modal · 原生模态对话框");
    GuiIdx mdesc = egui_add_node(&g_ctx, g_modal, TAG_LABEL, CLS_WRAP);
    egui_set_text(&g_ctx, mdesc,
                  "自动居中对齐并半透明遮罩背景。支持焦点锁定 (Tab 循环限制在弹窗内)、"
                  "点击外部关闭及 Esc 快捷键退出。");
    GuiIdx mrow = egui_add_node(&g_ctx, g_modal, TAG_BOX, CLS_ROW);
    (void)egui_add_node(&g_ctx, mrow, TAG_BOX, CLS_GROW);
    GuiIdx ok = egui_add_node(&g_ctx, mrow, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, ok, "Confirm 确认");
    egui_set_on_click(&g_ctx, ok, on_close_modal);

    sync_level_ui((int16_t)g_level);
    apply_filter();
}

static void run_headless_script(int argc, char **argv, const char *dump)
{
    egui_render_frame(&g_ctx, pc_tile_bufs());
    for (int i = 1; i < argc; i++) {
        int x = 0, y = 0, w = 0, h = 0, dy = 0, v = 0;
        if (!strcmp(argv[i], "--resize") && i + 1 < argc &&
            sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
            pc_resize_surface(&g_ctx, w, h);
        } else if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
            const char *th = argv[++i];
            g_dark = (strcmp(th, "dark") == 0);
            egui_set_state(&g_ctx, g_theme_switch, ST_CHECKED, g_dark);
            egui_set_theme(&g_ctx, g_dark ? &g_pc_dark_sheet : &g_pc_light_sheet);
        } else if (!strcmp(argv[i], "--slider") && i + 1 < argc) {
            v = atoi(argv[++i]);
            sync_level_ui((int16_t)v);
        } else if (!strcmp(argv[i], "--spin") && i + 1 < argc) {
            v = atoi(argv[++i]);
            egui_set_value(&g_ctx, g_spinbox, (int16_t)v);
            sync_level_ui((int16_t)egui_get_value(&g_ctx, g_spinbox));
        } else if (!strcmp(argv[i], "--tab") && i + 1 < argc) {
            v = atoi(argv[++i]);
            if (v >= 0) egui_tabs_set_active(&g_ctx, g_tabs, (uint16_t)v);
        } else if (!strcmp(argv[i], "--modal")) {
            egui_modal_open(&g_ctx, g_modal, true, NULL);
        } else if (!strcmp(argv[i], "--toast")) {
            egui_toast_show(&g_ctx, "Headless Toast · 通知展示", EGUI_TOAST_SUCCESS, 2000u);
        } else if (!strcmp(argv[i], "--select") && i + 1 < argc) {
            v = atoi(argv[++i]);
            egui_select_set_index(&g_ctx, g_select, (uint16_t)v);
            apply_filter();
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
            else if (!strcmp(k, "up")) egui_input_key(&g_ctx, EGUI_KEY_UP, true);
            else if (!strcmp(k, "down")) egui_input_key(&g_ctx, EGUI_KEY_DOWN, true);
            else if (!strcmp(k, "escape")) egui_input_key(&g_ctx, EGUI_KEY_ESCAPE, true);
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
        .title = "eGUI Desktop · 原生桌面工作台",
        .width = 960,
        .height = 640,
        .min_width = 560,
        .min_height = 420,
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
