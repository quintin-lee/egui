/*
 * examples/pc_main.c - Native PC Desktop Workbench for eGUI (EGUI_DESKTOP=1).
 * Features:
 *   - True resizable OS window + HiDPI + dynamic responsive flexbox/wrap layout
 *   - 32-bit ARGB8888 alpha blending + 4x4 integer AA rounded corners
 *   - FreeType2 + Fontconfig UTF-8 Chinese/English multi-size rendering
 *   - Complete 42-widget & unified overlay showcase:
 *     AI Worker (DocView + incremental Markdown + Streaming + Tool Calls),
 *     MenuBar, Popover, Drawer, Modal, MessageBox, File Dialog Hook,
 *     Virtual Table (sort/resize/multi-select), Chart (line/bar/area/scatter),
 *     Gauge, Arc, LED, Canvas, Spinner, Splitter, TreeView, TextArea, Accordion,
 *     Combobox, Password/Numeric/Readonly Inputs, Dual-Thumb Range Slider,
 *     DatePicker, ColorPicker, Segmented, Chip, Breadcrumb, GridView, Pagination,
 *     PageView, Roller, Virtual Keyboard, RichText, Tooltip, Toast, Context Menu.
 */
#include "egui/egui.h"
#include "egui/async.h"
#include "egui/ft.h"
#include "font_ui.h"
#include "pc_logo.h"
#include "pc_port.h"
#include "pc_style_dark.h"
#include "pc_style_light.h"
#include "pc_worker.h"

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
    {"Core Layout Engine · 整数弹性布局引擎", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"ARGB8888 Compositor · 32位真彩透明合成", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Anti-Aliased Rounded Rect · 4x4抗锯齿圆角", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"FreeType2 CJK Font Cache · 中英混排缓存", "UTF-8", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"SDL2 Native Window · 原生可变分辨率", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Scroll Container · 滚轮与裁剪视口", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"UTF-8 Text Input · 文本编辑与输入法", "IME", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Slider & Dual Range · 单双滑块与进度条", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Select & Combobox · 下拉框与自动补全", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Chart & Gauge · 多系列图表与指针仪表", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"STM32 DMA2D HAL · 嵌入式显示端口", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"ESP32-S3 RGB/SPI Panel · 面板驱动", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Zero-Malloc MCU Core · 双配置共用核心", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Dirty Rect Scheduler · 局部脏矩形重绘", "MCU", 2, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"AOT CSS Compiler · css2c 32位样式表", "Tool", 3, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"1bpp Font Baker · font2c 点阵字体烘焙", "Tool", 3, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Popover, Drawer & MsgBox · 完整浮层体系", "Ready", 1, EGUI_NULL_IDX, EGUI_NULL_IDX},
    {"Sanitizer Verification · ASan/UBSan 零泄漏", "Tool", 3, EGUI_NULL_IDX, EGUI_NULL_IDX},
};

#define ITEM_COUNT ((int)(sizeof(g_items) / sizeof(g_items[0])))
#define VLIST_TOTAL 200u
#define TAB_COUNT 8u
#define NAV_COUNT 5u
#define AI_MAX_TURNS 8u
#define AI_MAX_BLOCKS 128u

static const char *const g_view_opts[] = {
    "All · 全部模块",
    "Desktop · 桌面引擎",
    "MCU & HAL · 嵌入式",
    "Toolchain · 工具链",
};

static const char *const g_tab_labels[TAB_COUNT] = {
    "Table · 数据表",    "Charts · 图表仪表", "IDE · 分栏树编辑", "Pickers · 表单",
    "Grid & Nav · 网格", "HMI · 触控嵌入",    "Overlays · 浮层",  "AI Worker · 智能体",
};

static const char *const g_nav_titles[NAV_COUNT] = {
    "Overview · 系统概览",   "Telemetry · 遥测图表",   "Components · 控件工坊",
    "Overlays · 外观与浮层", "AI Worker · 流式智能体",
};

static const char *const g_bc_roots[4] = {"Home", "eGUI", "Workbench", "Table"};

static GuiCtx g_ctx;
static EguiFtEngine *g_ft;
static bool g_dark;
static int g_level = 60;
static bool g_syncing_level;

/* Caller-owned zero-malloc buffers */
static char g_filter[128];
static char g_notes_buf[1024] = "/* eGUI IDE Notes · 支持多行编辑与 Ctrl+A/C/X/V */\n"
                                "flex-direction: row;\n"
                                "flex-wrap: wrap;\n"
                                "overflow: auto;\n";
static char g_combo_buf[64] = "STM32H743";
static char g_pass_buf[64] = "egui2026";
static char g_num_buf[32] = "115200";
static char g_ro_buf[64] = "Read-Only Status · 只读";
static char g_kb_buf[96] = "Tap virtual keys";
static char g_file_path_buf[256] = "No file selected yet";

static uint16_t g_vlist_map[VLIST_TOTAL];
static uint32_t g_vlist_shown;
static int8_t g_sort_col = -1;
static GuiSortDir g_sort_dir = EGUI_SORT_NONE;

static int16_t g_chart_primary[12] = {24, 38, 32, 54, 68, 52, 76, 82, 64, 72, 88, 60};
static int16_t g_chart_baseline[12] = {18, 22, 26, 30, 38, 42, 46, 52, 48, 55, 60, 58};

static GuiTreeItem g_tree_items[] = {
    {"egui/", 0u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
    {"include/", 1u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
    {"egui.h", 2u, 0u, NULL, 0u},
    {"egui_ft.h", 2u, 0u, NULL, 0u},
    {"src/", 1u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
    {"egui_core.c", 2u, 0u, NULL, 0u},
    {"egui_draw.c", 2u, 0u, NULL, 0u},
    {"egui_chart.c", 2u, 0u, NULL, 0u},
    {"examples/", 1u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL, 0u},
    {"pc_main.c", 2u, 0u, NULL, 0u},
    {"main.c", 2u, 0u, NULL, 0u},
    {"tests/", 1u, EGUI_TREE_HAS_CHILDREN, NULL, 0u},
    {"test_desktop.c", 2u, 0u, NULL, 0u},
};
#define TREE_COUNT ((uint16_t)(sizeof(g_tree_items) / sizeof(g_tree_items[0])))

static const char *const g_combo_items[] = {"STM32H743", "STM32F407", "ESP32-S3",   "ESP32-C3",
                                            "RP2040",    "nRF52840",  "Linux SDL2", "macOS Metal"};

static const char *const g_baud_opts[] = {"9600 bps",  "19200 bps",  "38400 bps",
                                          "57600 bps", "115200 bps", "921600 bps"};

static const GuiColor g_cp_swatches[8] = {0xFF2563EBu, 0xFF16A34Au, 0xFFDC2626u, 0xFFF59E0Bu,
                                          0xFF7C3AEDu, 0xFF0891B2u, 0xFFEC4899u, 0xFF0F172Au};

static const char *const g_seg_modes[4] = {"Line", "Bar", "Area", "Scatter"};

static const GuiRichSpan g_rich_spans[9] = {
    {"eGUI RichText: ", 0u, EGUI_RICH_BOLD, 0u},
    {"42 widgets", 0xFF2563EBu, EGUI_RICH_HAS_COLOR | EGUI_RICH_BOLD, 0u},
    {", pure C11 & ", 0u, 0u, 0u},
    {"malloc", 0u, EGUI_RICH_STRIKE, 0u},
    {" zero-heap ", 0u, 0u, 0u},
    {"egui_md_parse_blocks()", 0u, EGUI_RICH_CODE | EGUI_RICH_MONO, 0u},
    {"  [Open MsgBox]", 0u, EGUI_RICH_LINK | EGUI_RICH_UNDERLINE, 1u},
    {"  [Toggle Drawer]", 0xFF16A34Au, EGUI_RICH_LINK | EGUI_RICH_HAS_COLOR | EGUI_RICH_UNDERLINE,
     2u},
    {"  [Pick File...]", 0u, EGUI_RICH_LINK | EGUI_RICH_BOLD, 3u},
};

/* AI Worker zero-malloc conversation state */
typedef struct {
    char user_prompt[512];
    char tool_title[96];
    char tool_output[384];
    char reply_md[2048];
    uint32_t reply_full_len;
    uint32_t reply_visible_len;
    uint16_t tool_status;
    bool tool_collapsed_default;
} AiTurn;

static AiTurn g_ai_turns[AI_MAX_TURNS];
static uint32_t g_ai_turn_count;
static GuiDocBlock g_ai_blocks[AI_MAX_BLOCKS];
static uint32_t g_ai_block_count;
static bool g_ai_blocks_bound;
static bool g_ai_streaming;
static uint32_t g_ai_demo_seq;
static PcWorker g_ai_worker;
static uint32_t g_ai_active_job_id;
static char g_ai_prompt_buf[1024];
static char g_ai_attach_path[256];
static char g_ai_attach_label[64];
static char g_ai_status_buf[128] = "Ready · Ctrl+K 命令面板 · / 指令 & @ 文件补全 · Enter 发送 · "
                                   "Shift+Enter 换行";
static char g_ai_copy_buf[2048];
static char g_ai_att_mention[72];
static char g_ai_att_insert[76];
enum { AI_AC_NONE = 0, AI_AC_SLASH = 1, AI_AC_MENTION = 2 };
static uint8_t g_ai_ac_mode;
static uint16_t g_ai_ac_start;
static uint16_t g_ai_ac_end;
static bool g_ai_ac_suppress;

/* Widget node handles */
static GuiIdx g_menubar;
static GuiIdx g_popover_btn, g_drawer_btn;
static GuiIdx g_nav_btns[NAV_COUNT], g_radios[3];
static GuiIdx g_search, g_heading, g_breadcrumb, g_count_label, g_level_label;
static GuiIdx g_progress, g_slider, g_spinbox, g_select, g_tabs;
static GuiIdx g_theme_switch, g_badges_chk, g_multi_chk;
static GuiIdx g_status_dot, g_led_ok, g_led_pulse;
static GuiIdx g_vlist;
static GuiIdx g_panel_charts, g_chart_seg, g_chart, g_gauge, g_arc, g_canvas;
static GuiIdx g_panel_ide, g_splitter, g_tree, g_textarea, g_accordion;
static GuiIdx g_panel_pickers, g_range_slider, g_range_label;
static GuiIdx g_combobox, g_date_label, g_datepicker, g_color_label, g_colorpicker;
static GuiIdx g_panel_grid, g_chips[4], g_gridview, g_pagination, g_page_label;
static GuiIdx g_panel_hmi, g_pageview, g_roller, g_roller_label, g_kb_target, g_keyboard;
static GuiIdx g_list_card, g_richtext, g_file_label;
static GuiIdx g_panel_ai, g_ai_docview, g_ai_prompt, g_ai_status_label;
static GuiIdx g_ai_attach_chip, g_ai_mono_chip, g_ai_send_btn, g_ai_stop_btn;
static GuiIdx g_modal, g_popover, g_drawer;
static GuiIdx g_tab_panels[TAB_COUNT];

static void sync_level_ui(int16_t val);
static void apply_filter(void);
static void switch_tab(uint16_t index);
static void open_demo_msgbox(void);
static void open_demo_popover(void);
static void open_demo_drawer(void);
static void trigger_file_dialog(void);
static void open_command_palette(void);
static void on_ai_demo_prompt_click(GuiIdx node, void *user);
static void on_ai_clear_click(GuiIdx node, void *user);
static void on_ai_mono_toggle(GuiIdx node, void *user);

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

static bool digit_only_filter(uint32_t cp, void *user)
{
    (void)user;
    return cp >= (uint32_t)'0' && cp <= (uint32_t)'9';
}

static void sync_chart_series(int16_t lvl)
{
    static const int16_t k_wave[12] = {24, 38, 32, 54, 68, 52, 76, 82, 64, 72, 88, 60};
    for (int i = 0; i < 12; i++) {
        int32_t v = ((int32_t)k_wave[i] * (40 + (int32_t)lvl)) / 100;
        if (v > 100) v = 100;
        g_chart_primary[i] = (int16_t)v;
    }
    if (g_chart != EGUI_NULL_IDX) egui_invalidate_node(&g_ctx, g_chart);
}

static void sync_level_ui(int16_t val)
{
    if (g_syncing_level) return;
    if (val < 0) val = 0;
    if (val > 100) val = 100;
    g_syncing_level = true;
    g_level = val;

    if (g_progress != EGUI_NULL_IDX) egui_set_value(&g_ctx, g_progress, val);
    if (g_slider != EGUI_NULL_IDX) egui_set_value(&g_ctx, g_slider, val);
    if (g_spinbox != EGUI_NULL_IDX) egui_set_value(&g_ctx, g_spinbox, val);
    if (g_gauge != EGUI_NULL_IDX) egui_gauge_set_value(&g_ctx, g_gauge, val);
    if (g_arc != EGUI_NULL_IDX) egui_arc_set_value(&g_ctx, g_arc, val);
    sync_chart_series(val);

    if (g_led_pulse != EGUI_NULL_IDX) {
        GuiColor c = (val >= 80) ? 0xFFDC2626u : (val >= 50 ? 0xFF38BDF8u : 0xFF22C55Eu);
        egui_led_set_color(&g_ctx, g_led_pulse, c);
    }

    if (g_level_label != EGUI_NULL_IDX) {
        static char bufs[2][32];
        static int cur;
        cur ^= 1;
        snprintf(bufs[cur], sizeof(bufs[cur]), "负载 Level: %d%%", g_level);
        egui_set_text(&g_ctx, g_level_label, bufs[cur]);
    }
    if (g_canvas != EGUI_NULL_IDX) egui_invalidate_node(&g_ctx, g_canvas);
    g_syncing_level = false;
}

static void vlist_row_info(uint16_t raw_idx, char *title_out, uint16_t title_cap,
                           const char **badge_out, uint8_t *cat_out)
{
    if (raw_idx < (uint16_t)ITEM_COUNT) {
        snprintf(title_out, title_cap, "%s", g_items[raw_idx].title);
        *badge_out = g_items[raw_idx].badge;
        *cat_out = g_items[raw_idx].cat;
    } else {
        uint8_t cat = (uint8_t)((raw_idx % 3u) + 1u);
        *cat_out = cat;
        *badge_out = (cat == 2u) ? "MCU" : ((raw_idx % 4u == 0u) ? "Ready" : "OK");
        snprintf(title_out, title_cap, "Telemetry Channel #%03u · 虚拟监控通道",
                 (unsigned)(raw_idx + 1u));
    }
}

static int compare_vlist_rows(const void *pa, const void *pb)
{
    uint16_t a = *(const uint16_t *)pa;
    uint16_t b = *(const uint16_t *)pb;
    int cmp = 0;
    if (g_sort_col == 0) {
        cmp = (a < b) ? -1 : ((a > b) ? 1 : 0);
    } else {
        char ta[96], tb[96];
        const char *ba = "", *bb = "";
        uint8_t ca = 0u, cb = 0u;
        vlist_row_info(a, ta, (uint16_t)sizeof(ta), &ba, &ca);
        vlist_row_info(b, tb, (uint16_t)sizeof(tb), &bb, &cb);
        if (g_sort_col == 1)
            cmp = strcmp(ta, tb);
        else
            cmp = strcmp(ba, bb);
        if (cmp == 0) cmp = (a < b) ? -1 : ((a > b) ? 1 : 0);
    }
    return (g_sort_dir == EGUI_SORT_DESC) ? -cmp : cmp;
}

static void vlist_get_cell(GuiIdx node, uint32_t row, uint8_t col, char *buf, uint16_t cap,
                           void *user)
{
    (void)node;
    (void)user;
    if (row >= g_vlist_shown) return;
    uint16_t raw = g_vlist_map[row];
    char title[96];
    const char *badge = "OK";
    uint8_t cat = 1u;
    vlist_row_info(raw, title, (uint16_t)sizeof(title), &badge, &cat);
    if (col == 0u)
        snprintf(buf, cap, "#%03u", (unsigned)(raw + 1u));
    else if (col == 1u)
        snprintf(buf, cap, "%s", title);
    else
        snprintf(buf, cap, "%s", badge);
}

static void on_vlist_select(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    if (row < g_vlist_shown) {
        char msg[80];
        uint16_t cnt = egui_list_get_selected_count(&g_ctx, g_vlist);
        snprintf(msg, sizeof(msg), "Row #%03u selected (%u total) · 已选中数据行",
                 (unsigned)(g_vlist_map[row] + 1u), (unsigned)(cnt > 0u ? cnt : 1u));
        egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1500u);
    }
}

static void on_vlist_header(GuiIdx node, uint8_t col, void *user)
{
    (void)user;
    if (g_sort_col != (int8_t)col) {
        g_sort_col = (int8_t)col;
        g_sort_dir = EGUI_SORT_ASC;
    } else if (g_sort_dir == EGUI_SORT_ASC) {
        g_sort_dir = EGUI_SORT_DESC;
    } else if (g_sort_dir == EGUI_SORT_DESC) {
        g_sort_col = -1;
        g_sort_dir = EGUI_SORT_NONE;
    } else {
        g_sort_dir = EGUI_SORT_ASC;
    }
    egui_list_set_sort(&g_ctx, node, g_sort_col, g_sort_dir);
    apply_filter();
}

static void apply_filter(void)
{
    uint16_t cat_filter = egui_select_get_index(&g_ctx, g_select);
    bool only_ready = (g_ctx.nodes[g_radios[1]].state & ST_CHECKED) != 0;
    bool only_mcu = (g_ctx.nodes[g_radios[2]].state & ST_CHECKED) != 0;
    bool show_badges = (g_ctx.nodes[g_badges_chk].state & ST_CHECKED) != 0;

    for (int i = 0; i < ITEM_COUNT; i++) {
        bool match =
            contains_ci(g_items[i].title, g_filter) || contains_ci(g_items[i].badge, g_filter);
        if (cat_filter != 0 && g_items[i].cat != cat_filter) match = false;
        if (only_ready && strcmp(g_items[i].badge, "Ready") != 0) match = false;
        if (only_mcu && strcmp(g_items[i].badge, "MCU") != 0) match = false;

        if (match)
            egui_remove_class(&g_ctx, g_items[i].row_node, CLS_HIDDEN);
        else
            egui_add_class(&g_ctx, g_items[i].row_node, CLS_HIDDEN);
        if (show_badges)
            egui_remove_class(&g_ctx, g_items[i].badge_btn, CLS_HIDDEN);
        else
            egui_add_class(&g_ctx, g_items[i].badge_btn, CLS_HIDDEN);
    }

    g_vlist_shown = 0u;
    for (uint16_t r = 0u; r < VLIST_TOTAL; r++) {
        char title[96];
        const char *badge = "OK";
        uint8_t cat = 1u;
        vlist_row_info(r, title, (uint16_t)sizeof(title), &badge, &cat);
        bool match = contains_ci(title, g_filter) || contains_ci(badge, g_filter);
        if (cat_filter != 0u && cat != cat_filter) match = false;
        if (only_ready && strcmp(badge, "Ready") != 0) match = false;
        if (only_mcu && strcmp(badge, "MCU") != 0) match = false;
        if (match) g_vlist_map[g_vlist_shown++] = r;
    }
    if (g_sort_dir != EGUI_SORT_NONE && g_sort_col >= 0 && g_vlist_shown > 1u) {
        qsort(g_vlist_map, g_vlist_shown, sizeof(g_vlist_map[0]), compare_vlist_rows);
    }
    if (g_vlist != EGUI_NULL_IDX) {
        egui_list_set_row_count(&g_ctx, g_vlist, g_vlist_shown);
    }

    static char cnt_bufs[2][64];
    static int cnt_cur;
    cnt_cur ^= 1;
    snprintf(cnt_bufs[cnt_cur], sizeof(cnt_bufs[cnt_cur]), "显示 %u / %u 行",
             (unsigned)g_vlist_shown, (unsigned)VLIST_TOTAL);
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

static void on_level_widget_change(GuiIdx node, int16_t value, void *user)
{
    (void)node;
    (void)user;
    sync_level_ui(value);
}

static void update_breadcrumb_for_tab(uint16_t tab_idx)
{
    static const char *items[4];
    static const char *const leaf[TAB_COUNT] = {"Table",      "Charts", "IDE",      "Pickers",
                                                "Grid & Nav", "HMI",    "Overlays", "AI Worker"};
    items[0] = g_bc_roots[0];
    items[1] = g_bc_roots[1];
    items[2] = g_bc_roots[2];
    items[3] = (tab_idx < TAB_COUNT) ? leaf[tab_idx] : "Table";
    if (g_breadcrumb != EGUI_NULL_IDX) egui_breadcrumb_set_items(&g_ctx, g_breadcrumb, items, 4u);
}

static uint16_t nav_for_tab(uint16_t index)
{
    if (index == 0u) return 0u;
    if (index == 1u) return 1u;
    if (index <= 5u) return 2u;
    if (index == 6u) return 3u;
    return 4u;
}

static void switch_tab(uint16_t index)
{
    if (index >= TAB_COUNT) index = 0u;
    egui_tabs_set_active(&g_ctx, g_tabs, index);
    update_breadcrumb_for_tab(index);
    uint16_t nav = nav_for_tab(index);
    for (uint16_t i = 0u; i < NAV_COUNT; i++) {
        egui_set_state(&g_ctx, g_nav_btns[i], ST_CHECKED, i == nav);
    }
    egui_set_text(&g_ctx, g_heading, g_nav_titles[nav]);
}

static void on_tab_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    update_breadcrumb_for_tab(index);
    uint16_t nav = nav_for_tab(index);
    for (uint16_t i = 0u; i < NAV_COUNT; i++) {
        egui_set_state(&g_ctx, g_nav_btns[i], ST_CHECKED, i == nav);
    }
    egui_set_text(&g_ctx, g_heading, g_nav_titles[nav]);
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

static void on_multi_toggle(GuiIdx node, void *user)
{
    (void)user;
    bool en = (g_ctx.nodes[node].state & ST_CHECKED) != 0;
    egui_list_set_multi_select(&g_ctx, g_vlist, en);
    egui_toast_show(&g_ctx,
                    en ? "Table Multi-Select ON · 多选开启" : "Table Single-Select · 单选模式",
                    EGUI_TOAST_INFO, 1500u);
}

static void egui_pc_toggle_theme(void);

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
    egui_toast_show(&g_ctx, "Confirmed · 对话框已确认关闭", EGUI_TOAST_SUCCESS, 2000u);
}

static void open_demo_popover(void)
{
    egui_popover_set_arrow(&g_ctx, true);
    egui_popover_open(&g_ctx, g_popover, g_popover_btn, EGUI_POPOVER_AUTO, NULL);
}

static void on_open_popover_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (egui_popover_is_open(&g_ctx))
        egui_popover_close(&g_ctx);
    else
        open_demo_popover();
}

static void on_close_popover_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_popover_close(&g_ctx);
}

static void open_demo_drawer(void)
{
    egui_drawer_open_animated(&g_ctx, g_drawer, EGUI_DRAWER_RIGHT, 260, true, 220u, NULL);
}

static void on_open_drawer_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (egui_drawer_is_open(&g_ctx))
        egui_drawer_close_animated(&g_ctx, 180u);
    else
        open_demo_drawer();
}

static void on_close_drawer_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_drawer_close_animated(&g_ctx, 180u);
}

static void on_msgbox_result(uint8_t button, void *user)
{
    (void)user;
    if (button == EGUI_MSGBOX_YES || button == EGUI_MSGBOX_OK) {
        egui_remove_class(&g_ctx, g_status_dot, CLS_DOT_OFF);
        egui_add_class(&g_ctx, g_status_dot, CLS_DOT_OK);
        egui_toast_show(&g_ctx, "MsgBox: Confirmed (Yes) · 已确认", EGUI_TOAST_SUCCESS, 1800u);
    } else {
        egui_toast_show(&g_ctx, "MsgBox: Cancelled · 已取消", EGUI_TOAST_INFO, 1500u);
    }
}

static void open_demo_msgbox(void)
{
    egui_msgbox_open(&g_ctx, "eGUI MessageBox · 零分配系统弹窗",
                     "Confirm applying workbench telemetry settings?",
                     (uint8_t)(EGUI_MSGBOX_YES | EGUI_MSGBOX_NO | EGUI_MSGBOX_CANCEL),
                     on_msgbox_result);
}

static void on_open_msgbox_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    open_demo_msgbox();
}

static bool demo_file_dialog_handler(const GuiFileDialogOpts *opts, char *out_path,
                                     uint16_t out_cap, void *user)
{
    (void)user;
    const char *sample = (opts && opts->default_path && opts->default_path[0]) ? opts->default_path
                                                                               : "/workspace/egui/"
                                                                                 "examples/"
                                                                                 "pc_light.css";
    snprintf(out_path, out_cap, "%s", sample);
    return true;
}

static void trigger_file_dialog(void)
{
    GuiFileDialogOpts opts = {.mode = EGUI_FILE_OPEN,
                              .title = "Select eGUI Stylesheet",
                              .default_path = "examples/pc_light.css",
                              .filter = "*.css;*.c;*.h"};
    if (egui_open_file_dialog(&g_ctx, &opts, g_file_path_buf, (uint16_t)sizeof(g_file_path_buf))) {
        static char lbls[2][280];
        static int lcur;
        lcur ^= 1;
        snprintf(lbls[lcur], sizeof(lbls[lcur]), "File Dialog: %s", g_file_path_buf);
        if (g_file_label != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_file_label, lbls[lcur]);
        egui_toast_show(&g_ctx, lbls[lcur], EGUI_TOAST_SUCCESS, 2000u);
    }
}

static void on_file_dialog_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    trigger_file_dialog();
}

static void on_toast_demo_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_toast_show(&g_ctx, "Toast 通知支持自动倒计时与多行文本自动折行。", EGUI_TOAST_WARN, 2400u);
}

static void on_nav_click(GuiIdx node, void *user)
{
    (void)user;
    for (uint16_t i = 0u; i < NAV_COUNT; i++) {
        if (g_nav_btns[i] == node) {
            static const uint16_t map[NAV_COUNT] = {0u, 1u, 3u, 6u, 7u};
            switch_tab(map[i]);
            break;
        }
    }
}

static void on_breadcrumb_select(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    if (index <= 2u) {
        switch_tab(0u);
        egui_toast_show(&g_ctx, "Breadcrumb: Returned to Table · 返回总表", EGUI_TOAST_INFO, 1500u);
    }
}

static void on_toggle_chip(GuiIdx node, void *user)
{
    (void)user;
    egui_toggle_state(&g_ctx, node, ST_CHECKED);
}

static const GuiMenuItem g_ctx_menu_items[6] = {
    {.label = "Toggle Theme · 切换主题", .flags = 0u, .shortcut = "F2"},
    {.label = "Open Popover · 锚定浮层", .flags = 0u},
    {.label = "Slide Drawer · 侧边抽屉", .flags = 0u},
    {.label = "Open Modal · 模态对话框", .flags = 0u},
    {.label = "", .flags = EGUI_MENU_SEPARATOR},
    {.label = "Reset Level (65%) · 重置负载", .flags = 0u},
};

static void on_menu_pick(uint16_t index, void *user)
{
    (void)user;
    if (index == 0u)
        egui_pc_toggle_theme();
    else if (index == 1u)
        open_demo_popover();
    else if (index == 2u)
        open_demo_drawer();
    else if (index == 3u)
        on_open_modal(EGUI_NULL_IDX, NULL);
    else if (index == 5u)
        sync_level_ui(65);
}

static void on_context_menu(GuiIdx hit_node, int16_t x, int16_t y, void *user)
{
    (void)hit_node;
    (void)user;
    egui_menu_open(&g_ctx, x, y, g_ctx_menu_items, 6u, on_menu_pick);
}

static void on_open_menu_btn(GuiIdx node, void *user)
{
    (void)user;
    const GuiNode *bn = &g_ctx.nodes[node];
    egui_menu_open(&g_ctx, bn->x, (int16_t)(bn->y + bn->h + 4), g_ctx_menu_items, 6u, on_menu_pick);
}

/* Top menubar definitions with cascading submenu */
static const GuiMenuItem g_mb_panel_sub[TAB_COUNT] = {
    {.label = "Table · 虚拟数据表", .flags = 0u},  {.label = "Charts · 图表仪表", .flags = 0u},
    {.label = "IDE · 分栏树编辑", .flags = 0u},    {.label = "Pickers · 表单选择", .flags = 0u},
    {.label = "Grid & Nav · 网格", .flags = 0u},   {.label = "HMI · 触控嵌入", .flags = 0u},
    {.label = "Overlays · 浮层文档", .flags = 0u}, {.label = "AI Worker · 智能体", .flags = 0u},
};

static const GuiMenuItem g_mb_file_items[4] = {
    {.label = "Open Stylesheet...", .flags = 0u, .shortcut = "Ctrl+O"},
    {.label = "Trigger Toast", .flags = 0u},
    {.label = "", .flags = EGUI_MENU_SEPARATOR},
    {.label = "Toggle Theme", .flags = 0u, .shortcut = "F2"},
};

static const GuiMenuItem g_mb_view_items[5] = {
    {.label = "Switch Tab", .flags = 0u, .submenu = g_mb_panel_sub, .submenu_count = TAB_COUNT},
    {.label = "", .flags = EGUI_MENU_SEPARATOR},
    {.label = "Slide Drawer", .flags = 0u, .shortcut = "Ctrl+B"},
    {.label = "Anchored Popover", .flags = 0u},
    {.label = "MessageBox", .flags = 0u},
};

static const GuiMenuItem g_mb_demo_items[3] = {
    {.label = "Animate Gauge -> 92%", .flags = 0u},
    {.label = "Reset Level (65%)", .flags = 0u},
    {.label = "Open Modal Dialog", .flags = 0u},
};

static const GuiMenubarMenu g_mb_menus[3] = {
    {.label = "File · 文件", .items = g_mb_file_items, .count = 4u},
    {.label = "View · 视图", .items = g_mb_view_items, .count = 5u},
    {.label = "Demo · 演示", .items = g_mb_demo_items, .count = 3u},
};

static void on_menubar_select(GuiIdx node, uint16_t menu_idx, const uint16_t *path, uint8_t depth,
                              void *user)
{
    (void)node;
    (void)user;
    if (depth < 2u) return;
    if (menu_idx == 0u) {
        if (path[1] == 0u)
            trigger_file_dialog();
        else if (path[1] == 1u)
            on_toast_demo_btn(EGUI_NULL_IDX, NULL);
        else if (path[1] == 3u)
            egui_pc_toggle_theme();
    } else if (menu_idx == 1u) {
        if (path[1] == 0u && depth >= 3u)
            switch_tab(path[2]);
        else if (path[1] == 2u)
            open_demo_drawer();
        else if (path[1] == 3u)
            open_demo_popover();
        else if (path[1] == 4u)
            open_demo_msgbox();
    } else if (menu_idx == 2u) {
        if (path[1] == 0u)
            egui_gauge_animate_to(&g_ctx, g_gauge, 92, 480u, EGUI_EASE_OUT_QUAD);
        else if (path[1] == 1u)
            sync_level_ui(65);
        else if (path[1] == 2u)
            on_open_modal(EGUI_NULL_IDX, NULL);
    }
}

/* Tab 1: Charts, Gauge, Arc & Canvas */
static void on_chart_seg_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    if (index <= (uint16_t)EGUI_CHART_SCATTER) {
        egui_chart_set_type(&g_ctx, g_chart, (GuiChartType)index);
    }
}

static void on_anim_gauge_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    int16_t cur = egui_gauge_get_value(&g_ctx, g_gauge);
    int16_t target = (cur >= 85) ? 28 : 92;
    egui_gauge_animate_to(&g_ctx, g_gauge, target, 480u, EGUI_EASE_OUT_QUAD);
}

static void on_chart_point_select(GuiIdx node, uint16_t point_idx, void *user)
{
    (void)node;
    (void)user;
    char msg[64];
    snprintf(msg, sizeof(msg), "Chart Point #%u: value = %d", (unsigned)point_idx,
             (int)g_chart_primary[point_idx % 12u]);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1600u);
}

static void draw_telemetry_canvas(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                                  void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    int16_t bw = (int16_t)(bounds.x2 - bounds.x1 + 1);
    int16_t bh = (int16_t)(bounds.y2 - bounds.y1 + 1);
    if (bw < 60 || bh < 40) return;

    int16_t gx = (int16_t)(bounds.x1 + 52);
    int16_t gy = (int16_t)(bounds.y1 + bh / 2);
    int16_t gr = (int16_t)((bh / 2 - 8 < 38) ? (bh / 2 - 8) : 38);
    if (gr < 14) gr = 14;
    GuiColor track_c = g_dark ? 0xFF334155u : 0xFFE2E8F0u;
    GuiColor gauge_c = (g_level >= 80) ? 0xFFDC2626u : (g_level >= 50 ? 0xFF2563EBu : 0xFF16A34Au);
    egui_draw_arc(buf, stride, tile, clip, gx, gy, gr, 6u, 135, 270, track_c);
    int16_t sweep = (int16_t)(270 * g_level / 100);
    if (sweep > 0) egui_draw_arc(buf, stride, tile, clip, gx, gy, gr, 6u, 135, sweep, gauge_c);
    egui_draw_circle(buf, stride, tile, clip, gx, gy, 7, gauge_c, true);
    egui_draw_circle(buf, stride, tile, clip, gx, gy, (int16_t)(gr - 9), track_c, false);

    int16_t sx1 = (int16_t)(bounds.x1 + 116);
    int16_t sx2 = (int16_t)(bounds.x2 - 10);
    int16_t sy1 = (int16_t)(bounds.y1 + 8);
    int16_t sy2 = (int16_t)(bounds.y2 - 8);
    if (sx2 - sx1 > 40 && sy2 - sy1 > 24) {
        GuiRect chart = {sx1, sy1, sx2, sy2};
        egui_draw_rrect(buf, stride, tile, clip, chart, 6u, g_dark ? 0xFF0F172Au : 0xFFFFFFFFu);
        egui_draw_rrect_border(buf, stride, tile, clip, chart, 6u, 1u, track_c);
        int16_t cw = (int16_t)(sx2 - sx1 - 16);
        int16_t ch = (int16_t)(sy2 - sy1 - 16);
        int16_t px_prev = 0, py_prev = 0;
        for (int i = 0; i < 12; i++) {
            int16_t val = g_chart_primary[i];
            int16_t px_cur = (int16_t)(sx1 + 8 + (cw * i) / 11);
            int16_t py_cur = (int16_t)(sy2 - 8 - (ch * val) / 100);
            if (i > 0) {
                egui_draw_line(buf, stride, tile, clip, px_prev, py_prev, px_cur, py_cur, 2u,
                               0xFF38BDF8u);
            }
            egui_draw_circle(buf, stride, tile, clip, px_cur, py_cur, 3, gauge_c, true);
            px_prev = px_cur;
            py_prev = py_cur;
        }
    }
}

/* Tab 2: TreeView & IDE */
static void on_tree_select(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    if (item_index < TREE_COUNT) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Tree: %s", g_tree_items[item_index].label);
        egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1400u);
    }
}

static void on_tree_activate(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    if (item_index < TREE_COUNT) {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "/* Preview: %s */\n// Zero-malloc integer C11 module\n// Depth: %u\n",
                 g_tree_items[item_index].label, (unsigned)g_tree_items[item_index].depth);
        egui_textarea_set_text(&g_ctx, g_textarea, buf);
    }
}

/* Tab 3: Pickers */
static void on_combo_select(GuiIdx node, uint16_t item_idx, const char *text, void *user)
{
    (void)node;
    (void)item_idx;
    (void)user;
    char msg[80];
    snprintf(msg, sizeof(msg), "Target MCU/Host: %s", text);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1500u);
}

static void on_dual_range_change(GuiIdx node, int16_t low, int16_t high, void *user)
{
    (void)node;
    (void)user;
    static char bufs[2][40];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "Range: %d%% - %d%%", (int)low, (int)high);
    if (g_range_label != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_range_label, bufs[cur]);
}

static void on_date_change(GuiIdx node, int16_t yr, uint8_t mo, uint8_t dy, void *user)
{
    (void)node;
    (void)user;
    static char bufs[2][40];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "Date: %04d-%02u-%02u", (int)yr, (unsigned)mo,
             (unsigned)dy);
    if (g_date_label != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_date_label, bufs[cur]);
}

static void on_color_change(GuiIdx node, GuiColor color, void *user)
{
    (void)node;
    (void)user;
    static char bufs[2][32];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "Color: #%06X", (unsigned)(color & 0xFFFFFFu));
    if (g_color_label != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_color_label, bufs[cur]);
}

/* Tab 4: Chips, GridView & Pagination */
static void on_chip_close(GuiIdx node, void *user)
{
    (void)user;
    egui_set_visible(&g_ctx, node, false);
    egui_toast_show(&g_ctx, "Chip dismissed · 标签已移除", EGUI_TOAST_INFO, 1400u);
}

static void on_restore_chips(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    for (int i = 0; i < 4; i++) {
        if (g_chips[i] != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_chips[i], true);
    }
}

static void grid_get_label(uint32_t item_idx, char *buf, uint16_t cap, void *user)
{
    (void)user;
    snprintf(buf, cap, "Tile #%02u", (unsigned)(item_idx + 1u));
}

static bool grid_draw_cell(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                           const GuiRect *tile, const GuiRect *clip, GuiColor *buf, int16_t stride,
                           bool selected, bool hovered, void *user)
{
    (void)node;
    (void)user;
    static const GuiColor k_pal[6] = {0xFF2563EBu, 0xFF16A34Au, 0xFF0891B2u,
                                      0xFF7C3AEDu, 0xFFD97706u, 0xFFDC2626u};
    GuiColor accent = k_pal[item_idx % 6u];
    GuiColor bg =
        g_dark ? (hovered ? 0xFF1E3A5Fu : 0xFF1E293Bu) : (hovered ? 0xFFE0F2FEu : 0xFFF8FAFCu);
    GuiColor bd = selected ? 0xFF38BDF8u : (g_dark ? 0xFF334155u : 0xFFCBD5E1u);
    egui_draw_rrect(buf, stride, tile, clip, cell_rect, 8u, bg);
    GuiRect hdr = {cell_rect.x1, cell_rect.y1, cell_rect.x2, (int16_t)(cell_rect.y1 + 14)};
    egui_draw_rrect(buf, stride, tile, clip, hdr, 6u, accent);
    egui_draw_rrect_border(buf, stride, tile, clip, cell_rect, 8u, selected ? 2u : 1u, bd);

    char lbl[32];
    snprintf(lbl, sizeof(lbl), "Node #%02u", (unsigned)(item_idx + 1u));
    GuiRect tr = {(int16_t)(cell_rect.x1 + 8), (int16_t)(cell_rect.y1 + 22),
                  (int16_t)(cell_rect.x2 - 8), (int16_t)(cell_rect.y2 - 6)};
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tr, lbl, 12u,
                           g_dark ? 0xFFF1F5F9u : 0xFF0F172Au, TEXT_ALIGN_CENTER);
    return true;
}

static void on_grid_select(GuiIdx node, uint32_t item_idx, void *user)
{
    (void)node;
    (void)user;
    char msg[48];
    snprintf(msg, sizeof(msg), "Grid Tile #%02u selected", (unsigned)(item_idx + 1u));
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1400u);
}

static void on_grid_activate(GuiIdx node, uint32_t item_idx, void *user)
{
    (void)node;
    (void)user;
    char msg[48];
    snprintf(msg, sizeof(msg), "Activated Tile #%02u!", (unsigned)(item_idx + 1u));
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_SUCCESS, 1600u);
}

static void on_pagination_change(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    static char bufs[2][48];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "Page %u / 12", (unsigned)page);
    if (g_page_label != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_page_label, bufs[cur]);
    uint32_t target_idx = (uint32_t)(page - 1u) * 4u;
    if (target_idx < 48u && g_gridview != EGUI_NULL_IDX) {
        egui_gridview_scroll_to(&g_ctx, g_gridview, target_idx);
    }
}

/* Tab 5: HMI PageView, Roller, Keyboard */
static void on_pv_prev(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    uint16_t pg = egui_pageview_get_page(&g_ctx, g_pageview);
    if (pg > 0u) egui_pageview_scroll_to(&g_ctx, g_pageview, (uint16_t)(pg - 1u), 220u);
}

static void on_pv_next(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    uint16_t pg = egui_pageview_get_page(&g_ctx, g_pageview);
    uint16_t cnt = egui_pageview_get_count(&g_ctx, g_pageview);
    if (pg + 1u < cnt) egui_pageview_scroll_to(&g_ctx, g_pageview, (uint16_t)(pg + 1u), 220u);
}

static void on_roller_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    if (index < 6u && g_roller_label != EGUI_NULL_IDX) {
        static char bufs[2][40];
        static int cur;
        cur ^= 1;
        snprintf(bufs[cur], sizeof(bufs[cur]), "UART: %s", g_baud_opts[index]);
        egui_set_text(&g_ctx, g_roller_label, bufs[cur]);
    }
}

static void on_kb_submit(GuiIdx node, GuiIdx target, void *user)
{
    (void)node;
    (void)target;
    (void)user;
    char msg[128];
    snprintf(msg, sizeof(msg), "Keyboard Submitted: %s", g_kb_buf);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_SUCCESS, 1800u);
}

/* Tab 6: RichText links */
static void on_richtext_link(GuiIdx node, uint16_t link_id, void *user)
{
    (void)node;
    (void)user;
    if (link_id == 1u)
        open_demo_msgbox();
    else if (link_id == 2u)
        open_demo_drawer();
    else if (link_id == 3u)
        trigger_file_dialog();
}

/* Tab 7: AI Worker helpers & callbacks (pure C11, zero malloc) */
static const char *ai_basename(const char *path)
{
    if (!path) return "";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base[0] ? base : path;
}

static void ai_set_status(const char *msg)
{
    snprintf(g_ai_status_buf, sizeof(g_ai_status_buf), "%s", msg ? msg : "");
    if (g_ai_status_label != EGUI_NULL_IDX) {
        egui_set_text(&g_ctx, g_ai_status_label, g_ai_status_buf);
    }
}

static void ai_set_streaming_ui(bool streaming)
{
    g_ai_streaming = streaming;
    if (g_ai_stop_btn != EGUI_NULL_IDX) {
        egui_set_state(&g_ctx, g_ai_stop_btn, ST_DISABLED, !streaming);
    }
}

static void on_ai_block_action(GuiIdx node, uint32_t block_idx, uint32_t block_id,
                               uint32_t action_id, void *user)
{
    (void)node;
    (void)block_idx;
    (void)block_id;
    (void)user;
    if (action_id == 1u) {
        ai_set_status("Approved · 已批准执行并应用更改");
        egui_toast_show(&g_ctx, "Action approved", EGUI_TOAST_SUCCESS, 1400u);
    } else if (action_id == 2u) {
        ai_set_status("Rejected · 已拒绝操作");
        egui_toast_show(&g_ctx, "Action rejected", EGUI_TOAST_WARN, 1400u);
    }
}

static void ai_rebuild_blocks(bool follow_bottom)
{
    if (g_ai_docview == EGUI_NULL_IDX) return;
    uint32_t n = 0u;
    for (uint32_t t = 0u; t < g_ai_turn_count && n < AI_MAX_BLOCKS; t++) {
        const AiTurn *turn = &g_ai_turns[t];
        if (t > 0u && n < AI_MAX_BLOCKS) {
            GuiDocBlock *b = &g_ai_blocks[n++];
            memset(b, 0, sizeof(*b));
            b->kind = EGUI_DOC_DIVIDER;
        }
        if (n < AI_MAX_BLOCKS) {
            GuiDocBlock *b = &g_ai_blocks[n++];
            memset(b, 0, sizeof(*b));
            b->kind = EGUI_DOC_PARAGRAPH;
            b->flags = (uint16_t)(EGUI_DOC_ROLE_USER | EGUI_DOC_PLAIN_TEXT);
            b->text = turn->user_prompt;
            b->text_len = (uint32_t)strlen(turn->user_prompt);
        }
        if (turn->tool_title[0] && n < AI_MAX_BLOCKS) {
            static const GuiDocAction k_tool_acts[2] = {{"Reject", 2u, EGUI_DOC_ACT_DANGER, 0u},
                                                        {"Approve", 1u, EGUI_DOC_ACT_PRIMARY, 0u}};
            GuiDocBlock *b = &g_ai_blocks[n++];
            memset(b, 0, sizeof(*b));
            b->kind = EGUI_DOC_TOOL_CALL;
            b->flags = (uint16_t)(turn->tool_status | EGUI_DOC_ANSI |
                                  (turn->tool_collapsed_default ? EGUI_DOC_COLLAPSED : 0u));
            b->title = turn->tool_title;
            b->title_len = (uint16_t)strlen(turn->tool_title);
            b->text = turn->tool_output;
            b->text_len = (uint32_t)strlen(turn->tool_output);
            if (t + 1u == g_ai_turn_count) {
                b->actions = k_tool_acts;
                b->action_count = 2u;
            }
        }
        if (turn->reply_visible_len > 0u && n < AI_MAX_BLOCKS) {
            uint32_t parsed = egui_md_parse_blocks(turn->reply_md, turn->reply_visible_len,
                                                   &g_ai_blocks[n], AI_MAX_BLOCKS - n);
            n += parsed;
        }
    }
    if (!g_ai_blocks_bound || n != g_ai_block_count) {
        bool was_bound = g_ai_blocks_bound;
        int32_t saved_sy =
            (!was_bound || follow_bottom) ? -1 : egui_docview_get_scroll(&g_ctx, g_ai_docview);
        g_ai_block_count = n;
        g_ai_blocks_bound = true;
        if (!was_bound) {
            egui_docview_set_blocks(&g_ctx, g_ai_docview, NULL, 0u);
        }
        egui_docview_set_blocks(&g_ctx, g_ai_docview, g_ai_blocks, g_ai_block_count);
        if (saved_sy >= 0) egui_docview_set_scroll(&g_ctx, g_ai_docview, saved_sy);
    } else {
        egui_docview_notify_changed(&g_ctx, g_ai_docview, follow_bottom);
    }
}

static void ai_seed_welcome(void)
{
    pc_worker_cancel(&g_ai_worker);
    g_ai_active_job_id = 0u;
    ai_set_streaming_ui(false);
    g_ai_turn_count = 1u;
    g_ai_blocks_bound = false;
    g_ai_demo_seq = 0u;
    AiTurn *t0 = &g_ai_turns[0];
    memset(t0, 0, sizeof(*t0));
    snprintf(t0->user_prompt, sizeof(t0->user_prompt), "%s",
             "Summarize eGUI's AI Worker architecture and streaming Markdown rendering.");
    snprintf(t0->tool_title, sizeof(t0->tool_title), "%s", "read_file(\"src/egui_docview.c\")");
    snprintf(t0->tool_output, sizeof(t0->tool_output), "%s",
             "Scanned 1934 lines: checkpoint index (int32_t >32767px), bounded UTF-8 text walk, "
             "sticky-bottom follow mode, and zero-malloc egui_md_parse_blocks().");
    snprintf(t0->reply_md, sizeof(t0->reply_md), "%s",
             "# eGUI AI Worker Workspace\n"
             "Virtualizes long conversations with **zero malloc** across *desktop & MCU*.\n\n"
             "> Scroll up to pause auto-follow; inspect `TAG_DOCVIEW`, click ~~legacy~~ "
             "[docs](egui://docview) or `[Copy]` on code/diff cards, and drag across blocks.\n\n"
             "- `TAG_DOCVIEW`: **9 block kinds**, inline formatting, *italic*, `code`, diffs & "
             "tables\n"
             "- `TAG_TEXTAREA`: **Enter** submit, `Shift+Enter` newline, `Ctrl+Z/Y` undo & Mono\n"
             "- SDL2 Port: Cross-thread `pc_wake()` and `SDL_DROPFILE` attachment\n\n"
             "| Component | Allocation | Target |\n"
             "| :--- | :---: | ---: |\n"
             "| `TAG_DOCVIEW` | zero-malloc | Desktop & MCU |\n"
             "| `EGUI_DOC_DIFF` | gutter + stats | Unified Patch |\n"
             "| `EGUI_DOC_TABLE` | stack 12 cols | Aligned Grid |\n\n"
             "```diff\n"
             "--- a/src/egui_docview.c\n"
             "+++ b/src/egui_docview.c\n"
             "@@ -1420,2 +1420,4 @@\n"
             "     EGUI_DOC_TOOL_CALL = 5,\n"
             "-    EGUI_DOC_DIVIDER   = 6\n"
             "+    EGUI_DOC_DIVIDER   = 6,\n"
             "+    EGUI_DOC_DIFF      = 7,\n"
             "+    EGUI_DOC_TABLE     = 8\n"
             "```");
    t0->reply_full_len = (uint32_t)strlen(t0->reply_md);
    t0->reply_visible_len = t0->reply_full_len;
    t0->tool_status = EGUI_DOC_STATUS_OK;
    t0->tool_collapsed_default = true;
    ai_rebuild_blocks(false);
    if (g_ai_docview != EGUI_NULL_IDX) {
        egui_docview_set_scroll(&g_ctx, g_ai_docview, 0);
    }
    ai_set_status("Ready · Enter 发送 · Shift+Enter 换行 · 拖拽文件可直接附加");
}

typedef struct {
    bool changed;
} AiDrainCtx;

static void on_worker_wake(void *user)
{
    (void)user;
    pc_wake();
}

static void ai_append_bounded(char *dst, uint32_t cap, uint32_t *io_len, const char *src,
                              uint16_t src_len)
{
    if (!dst || !io_len || !src || src_len == 0u || cap <= 1u) return;
    uint32_t cur = *io_len;
    if (cur >= cap - 1u) return;
    uint32_t avail = (cap - 1u) - cur;
    uint32_t copy = (src_len < avail) ? (uint32_t)src_len : avail;
    memcpy(dst + cur, src, copy);
    cur += copy;
    dst[cur] = '\0';
    *io_len = cur;
}

static void on_ai_worker_event(const GuiWorkerEvent *ev, void *user)
{
    AiDrainCtx *dc = (AiDrainCtx *)user;
    if (!ev || ev->job_id == 0u || ev->job_id != g_ai_active_job_id) return;
    if (g_ai_turn_count == 0u) return;
    AiTurn *t = &g_ai_turns[g_ai_turn_count - 1u];

    switch (ev->kind) {
    case EGUI_WORKER_EV_TOOL_START:
        snprintf(t->tool_title, sizeof(t->tool_title), "%.*s", (int)ev->len, ev->text);
        t->tool_output[0] = '\0';
        t->tool_status = (ev->flags != 0u) ? ev->flags : (uint8_t)EGUI_DOC_STATUS_RUNNING;
        if (dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_TOOL_OUTPUT: {
        uint32_t cur = (uint32_t)strlen(t->tool_output);
        ai_append_bounded(t->tool_output, (uint32_t)sizeof(t->tool_output), &cur, ev->text,
                          ev->len);
        if (ev->flags != 0u) t->tool_status = ev->flags;
        if (dc) dc->changed = true;
        break;
    }
    case EGUI_WORKER_EV_TEXT_DELTA: {
        uint32_t cur = t->reply_visible_len;
        ai_append_bounded(t->reply_md, (uint32_t)sizeof(t->reply_md), &cur, ev->text, ev->len);
        t->reply_visible_len = cur;
        t->reply_full_len = cur;
        if (dc) dc->changed = true;
        break;
    }
    case EGUI_WORKER_EV_STATUS:
        if (ev->len > 0u) ai_set_status(ev->text);
        break;
    case EGUI_WORKER_EV_DONE:
        t->tool_status = EGUI_DOC_STATUS_OK;
        g_ai_active_job_id = 0u;
        ai_set_streaming_ui(false);
        ai_set_status("Ready · Reply complete · 可拖拽选择文本 Ctrl+C 复制");
        if (dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_CANCELLED:
        if (t->tool_status == EGUI_DOC_STATUS_RUNNING) {
            t->tool_status = EGUI_DOC_STATUS_OK;
        }
        g_ai_active_job_id = 0u;
        ai_set_streaming_ui(false);
        ai_set_status("Stopped · 已中止流式生成");
        if (dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_ERROR:
        t->tool_status = EGUI_DOC_STATUS_ERR;
        if (ev->len > 0u) {
            uint32_t cur = (uint32_t)strlen(t->tool_output);
            ai_append_bounded(t->tool_output, (uint32_t)sizeof(t->tool_output), &cur, ev->text,
                              ev->len);
        }
        g_ai_active_job_id = 0u;
        ai_set_streaming_ui(false);
        ai_set_status("Worker error · 后台任务出错");
        if (dc) dc->changed = true;
        break;
    default:
        break;
    }
}

static bool ai_drain_worker_events(void)
{
    AiDrainCtx dc = {false};
    uint32_t n = egui_worker_queue_poll(&g_ai_worker.queue, 32u, on_ai_worker_event, &dc);
    if (dc.changed) {
        ai_rebuild_blocks(true);
        return true;
    }
    return n > 0u;
}

static void ai_submit_prompt(const char *raw_prompt)
{
    char trimmed[512];
    size_t len = raw_prompt ? strlen(raw_prompt) : 0u;
    size_t start = 0u;
    while (start < len && isspace((unsigned char)raw_prompt[start]))
        start++;
    while (len > start && isspace((unsigned char)raw_prompt[len - 1u]))
        len--;
    size_t tlen = len - start;
    if (tlen >= sizeof(trimmed)) tlen = sizeof(trimmed) - 1u;
    if (tlen > 0u) memcpy(trimmed, raw_prompt + start, tlen);
    trimmed[tlen] = '\0';

    if (strcmp(trimmed, "/clear") == 0) {
        egui_autocomplete_close(&g_ctx);
        g_ai_ac_mode = AI_AC_NONE;
        on_ai_clear_click(EGUI_NULL_IDX, NULL);
        return;
    }
    if (strcmp(trimmed, "/theme") == 0) {
        egui_autocomplete_close(&g_ctx);
        g_ai_ac_mode = AI_AC_NONE;
        if (g_ai_prompt != EGUI_NULL_IDX) {
            egui_textarea_set_text(&g_ctx, g_ai_prompt, "");
            egui_textarea_clear_history(&g_ctx, g_ai_prompt);
        }
        egui_pc_toggle_theme();
        ai_set_status("Theme toggled via /theme · 已切换主题");
        return;
    }

    if (trimmed[0] == '\0' && g_ai_attach_path[0] == '\0') {
        ai_set_status("Enter a prompt or drop a file first · 请先输入指令或拖入文件");
        return;
    }
    if (trimmed[0] == '\0') {
        snprintf(trimmed, sizeof(trimmed), "Inspect attached file and summarize key points.");
    }

    if (g_ai_streaming) {
        pc_worker_cancel(&g_ai_worker);
        g_ai_active_job_id = 0u;
        if (g_ai_turn_count > 0u) {
            g_ai_turns[g_ai_turn_count - 1u].tool_status = EGUI_DOC_STATUS_OK;
        }
    }

    if (g_ai_turn_count >= AI_MAX_TURNS) {
        memmove(&g_ai_turns[0], &g_ai_turns[1], (AI_MAX_TURNS - 1u) * sizeof(AiTurn));
        g_ai_turn_count = AI_MAX_TURNS - 1u;
        g_ai_blocks_bound = false;
    }
    AiTurn *nt = &g_ai_turns[g_ai_turn_count++];
    memset(nt, 0, sizeof(*nt));

    char att_copy[256];
    snprintf(att_copy, sizeof(att_copy), "%s", g_ai_attach_path);
    const char *att_base = att_copy[0] ? ai_basename(att_copy) : NULL;
    if (att_base) {
        snprintf(nt->user_prompt, sizeof(nt->user_prompt), "%.380s\n[Attached: %.96s]", trimmed,
                 att_base);
    } else {
        snprintf(nt->user_prompt, sizeof(nt->user_prompt), "%s", trimmed);
    }

    bool is_diff = (strncmp(trimmed, "/diff", 5) == 0);
    bool is_table = (strncmp(trimmed, "/table", 6) == 0 || strncmp(trimmed, "/verify", 7) == 0);
    uint32_t variant = is_diff ? 0u : (is_table ? 1u : (g_ai_demo_seq % 3u));
    g_ai_demo_seq++;

    snprintf(nt->tool_title, sizeof(nt->tool_title), "dispatch_worker()");
    nt->tool_output[0] = '\0';
    nt->reply_md[0] = '\0';
    nt->reply_full_len = 0u;
    nt->reply_visible_len = 0u;
    nt->tool_status = EGUI_DOC_STATUS_RUNNING;
    nt->tool_collapsed_default = false;

    g_ai_attach_path[0] = '\0';
    if (g_ai_attach_chip != EGUI_NULL_IDX) {
        egui_set_visible(&g_ctx, g_ai_attach_chip, false);
    }
    if (g_ai_prompt != EGUI_NULL_IDX) {
        egui_textarea_set_text(&g_ctx, g_ai_prompt, "");
        egui_textarea_clear_history(&g_ctx, g_ai_prompt);
    }

    bool mono_loaded = (g_ft && egui_ft_has_mono(g_ft));
    ai_rebuild_blocks(true);
    if (g_ai_docview != EGUI_NULL_IDX) {
        egui_docview_scroll_to_bottom(&g_ctx, g_ai_docview);
        ai_set_streaming_ui(true);
        ai_set_status("Streaming... 后台线程运行中 (pc_wake 驱动)");
        g_ai_active_job_id =
            pc_worker_submit(&g_ai_worker, trimmed, att_copy, variant, mono_loaded);
    }
}

static void on_ai_prompt_submit(GuiIdx node, const char *text, void *user)
{
    (void)user;
    ai_submit_prompt(text ? text : egui_textarea_get_text(&g_ctx, node));
}

static void on_ai_send_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    ai_submit_prompt(egui_textarea_get_text(&g_ctx, g_ai_prompt));
}

static void on_ai_stop_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (!g_ai_streaming) return;
    pc_worker_cancel(&g_ai_worker);
    g_ai_active_job_id = 0u;
    if (g_ai_turn_count > 0u) {
        g_ai_turns[g_ai_turn_count - 1u].tool_status = EGUI_DOC_STATUS_OK;
    }
    ai_rebuild_blocks(false);
    ai_set_streaming_ui(false);
    ai_set_status("Stopped · 已中止流式生成");
    egui_toast_show(&g_ctx, "Generation stopped · 已停止生成", EGUI_TOAST_INFO, 1500u);
}

static void on_ai_demo_prompt_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    static const char *const prompts[3] = {"Trace incremental Markdown fence streaming in "
                                           "egui_docview",
                                           "Verify ASan/UBSan test plan for desktop and MCU",
                                           "Explain TAG_TEXTAREA Undo/Redo and pc_wake "
                                           "integration"};
    ai_submit_prompt(prompts[g_ai_demo_seq % 3u]);
}

static void on_ai_clear_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_ai_attach_path[0] = '\0';
    if (g_ai_attach_chip != EGUI_NULL_IDX) {
        egui_set_visible(&g_ctx, g_ai_attach_chip, false);
    }
    if (g_ai_prompt != EGUI_NULL_IDX) {
        egui_textarea_set_text(&g_ctx, g_ai_prompt, "");
        egui_textarea_clear_history(&g_ctx, g_ai_prompt);
    }
    ai_seed_welcome();
    ai_set_status("Session reset · 会话已重置");
}

static void on_ai_scroll_end_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_ai_docview != EGUI_NULL_IDX) {
        egui_docview_scroll_to_bottom(&g_ctx, g_ai_docview);
    }
}

static void on_ai_mono_toggle(GuiIdx node, void *user)
{
    (void)user;
    if (g_ai_prompt == EGUI_NULL_IDX) return;
    uint8_t flags = egui_textarea_get_flags(&g_ctx, g_ai_prompt);
    if (egui_chip_is_checked(&g_ctx, node))
        flags |= EGUI_TEXTAREA_MONO;
    else
        flags = (uint8_t)(flags & (uint8_t)~EGUI_TEXTAREA_MONO);
    egui_textarea_set_flags(&g_ctx, g_ai_prompt, flags);
}

/* Command Palette (Ctrl+K) + Prompt '/' & '@' Autocomplete integration */

enum {
    CMD_THEME_TOGGLE = 1u,
    CMD_TAB_OVERVIEW = 2u,
    CMD_TAB_CHARTS = 3u,
    CMD_TAB_IDE = 4u,
    CMD_TAB_AI = 5u,
    CMD_AI_DEMO = 6u,
    CMD_AI_CLEAR = 7u,
    CMD_AI_MONO = 8u,
    CMD_OPEN_MODAL = 9u,
    CMD_OPEN_POPOVER = 10u,
    CMD_OPEN_DRAWER = 11u,
    CMD_OPEN_FILE = 12u
};

static const GuiCmdItem g_cmd_items[] = {
    {"Toggle Light / Dark Theme", "Appearance", "Ctrl+D", CMD_THEME_TOGGLE},
    {"Switch to AI Worker Tab", "Navigation", "Tab 8", CMD_TAB_AI},
    {"Run AI Demo Prompt", "AI Worker", NULL, CMD_AI_DEMO},
    {"Clear AI Worker Session", "AI Worker", "/clear", CMD_AI_CLEAR},
    {"Toggle Monospace Composer", "AI Worker", NULL, CMD_AI_MONO},
    {"Switch to Overview List", "Navigation", "Tab 1", CMD_TAB_OVERVIEW},
    {"Switch to Charts & Gauges", "Navigation", "Tab 2", CMD_TAB_CHARTS},
    {"Switch to IDE & Layout", "Navigation", "Tab 3", CMD_TAB_IDE},
    {"Open Native Modal Dialog", "Overlays", NULL, CMD_OPEN_MODAL},
    {"Open Anchored Popover", "Overlays", NULL, CMD_OPEN_POPOVER},
    {"Open Inspector Drawer", "Overlays", NULL, CMD_OPEN_DRAWER},
    {"Open Platform File Dialog", "File", NULL, CMD_OPEN_FILE}};

static void on_cmd_palette_select(uint16_t item_idx, uint32_t id, void *user)
{
    (void)item_idx;
    (void)user;
    switch (id) {
    case CMD_THEME_TOGGLE:
        egui_pc_toggle_theme();
        break;
    case CMD_TAB_OVERVIEW:
        switch_tab(0u);
        break;
    case CMD_TAB_CHARTS:
        switch_tab(1u);
        break;
    case CMD_TAB_IDE:
        switch_tab(2u);
        break;
    case CMD_TAB_AI:
        switch_tab(7u);
        break;
    case CMD_AI_DEMO:
        switch_tab(7u);
        on_ai_demo_prompt_click(EGUI_NULL_IDX, NULL);
        break;
    case CMD_AI_CLEAR:
        switch_tab(7u);
        on_ai_clear_click(EGUI_NULL_IDX, NULL);
        break;
    case CMD_AI_MONO:
        switch_tab(7u);
        if (g_ai_mono_chip != EGUI_NULL_IDX) {
            egui_toggle_state(&g_ctx, g_ai_mono_chip, ST_CHECKED);
            on_ai_mono_toggle(g_ai_mono_chip, NULL);
        }
        break;
    case CMD_OPEN_MODAL:
        on_open_modal(EGUI_NULL_IDX, NULL);
        break;
    case CMD_OPEN_POPOVER:
        open_demo_popover();
        break;
    case CMD_OPEN_DRAWER:
        open_demo_drawer();
        break;
    case CMD_OPEN_FILE:
        trigger_file_dialog();
        break;
    default:
        break;
    }
}

static void open_command_palette(void)
{
    egui_cmdpalette_open(&g_ctx, g_cmd_items,
                         (uint16_t)(sizeof(g_cmd_items) / sizeof(g_cmd_items[0])),
                         "Type a command or search... (Ctrl+K)", on_cmd_palette_select, NULL);
}

static void on_open_cmd_palette_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    open_command_palette();
}

static bool on_pc_shortcut(GuiKey key, uint8_t mods, void *user)
{
    (void)mods;
    (void)user;
    if (key == EGUI_KEY_CMD_PALETTE) {
        open_command_palette();
        return true;
    }
    return false;
}

static const GuiAutoItem g_ai_slash_items[] = {
    {"/help", "Show shortcuts & slash commands", "/help ", 1u},
    {"/diff", "Preview unified diff card", "/diff ", 2u},
    {"/table", "Render aligned Markdown table", "/table ", 3u},
    {"/verify", "Show ASan/UBSan test plan", "/verify ", 4u},
    {"/theme", "Toggle Light / Dark theme", "/theme", 5u},
    {"/clear", "Reset AI Worker session", "/clear", 6u}};

static GuiAutoItem g_ai_mention_items[6] = {
    {"@src/egui_docview.c", "Virtualized DocView", "@src/egui_docview.c ", 10u},
    {"@src/egui_palette.c", "Command Palette", "@src/egui_palette.c ", 11u},
    {"@src/egui_textarea.c", "Composer & Undo/Redo", "@src/egui_textarea.c ", 12u},
    {"@include/egui.h", "Public API & types", "@include/egui.h ", 13u},
    {"@examples/pc_main.c", "PC Desktop workbench", "@examples/pc_main.c ", 14u},
    {NULL, NULL, NULL, 0u}};

static void on_ai_ac_close(void *user)
{
    (void)user;
    g_ai_ac_mode = AI_AC_NONE;
}

static void on_ai_ac_select(uint16_t item_idx, const GuiAutoItem *item, void *user)
{
    (void)item_idx;
    (void)user;
    g_ai_ac_mode = AI_AC_NONE;
    if (!item || g_ai_prompt == EGUI_NULL_IDX) return;
    const char *ins = (item->insert && item->insert[0]) ? item->insert : item->label;
    if (!ins) return;
    g_ai_ac_suppress = true;
    (void)egui_textarea_replace_range(&g_ctx, g_ai_prompt, g_ai_ac_start, g_ai_ac_end, ins);
    g_ai_ac_suppress = false;
}

static void on_ai_prompt_change(GuiIdx node, const char *text, void *user)
{
    (void)user;
    if (g_ai_ac_suppress || !text || node != g_ai_prompt) return;
    uint16_t caret = egui_textarea_get_caret(&g_ctx, node);
    uint16_t tok_start = caret;
    while (tok_start > 0u) {
        char c = text[tok_start - 1u];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') break;
        tok_start--;
    }
    if (tok_start < caret && (text[tok_start] == '/' || text[tok_start] == '@')) {
        uint8_t mode = (text[tok_start] == '/') ? AI_AC_SLASH : AI_AC_MENTION;
        char filter[48];
        uint16_t flen = (uint16_t)(caret - tok_start - 1u);
        if (flen >= sizeof(filter)) flen = (uint16_t)(sizeof(filter) - 1u);
        if (flen > 0u) memcpy(filter, text + tok_start + 1u, flen);
        filter[flen] = '\0';

        GuiRect anchor;
        if (!egui_textarea_caret_rect(&g_ctx, node, &anchor)) {
            g_ai_ac_mode = AI_AC_NONE;
            egui_autocomplete_close(&g_ctx);
            return;
        }
        g_ai_ac_start = tok_start;
        g_ai_ac_end = caret;
        if (egui_autocomplete_is_open(&g_ctx) && g_ai_ac_mode == mode) {
            egui_autocomplete_update(&g_ctx, anchor, filter);
            if (!egui_autocomplete_is_open(&g_ctx)) g_ai_ac_mode = AI_AC_NONE;
            return;
        }
        g_ai_ac_mode = mode;
        if (mode == AI_AC_SLASH) {
            egui_autocomplete_open(
                &g_ctx, node, anchor, "Slash Commands (/)", g_ai_slash_items,
                (uint16_t)(sizeof(g_ai_slash_items) / sizeof(g_ai_slash_items[0])), filter,
                on_ai_ac_select, on_ai_ac_close);
        } else {
            uint16_t mcnt = 5u;
            if (g_ai_attach_path[0] != '\0') {
                const char *base = ai_basename(g_ai_attach_path);
                snprintf(g_ai_att_mention, sizeof(g_ai_att_mention), "@%.60s", base);
                snprintf(g_ai_att_insert, sizeof(g_ai_att_insert), "@%.60s ", base);
                g_ai_mention_items[5].label = g_ai_att_mention;
                g_ai_mention_items[5].detail = "Attached file";
                g_ai_mention_items[5].insert = g_ai_att_insert;
                g_ai_mention_items[5].id = 15u;
                mcnt = 6u;
            }
            egui_autocomplete_open(&g_ctx, node, anchor, "Context Files (@)", g_ai_mention_items,
                                   mcnt, filter, on_ai_ac_select, on_ai_ac_close);
        }
        if (!egui_autocomplete_is_open(&g_ctx)) g_ai_ac_mode = AI_AC_NONE;
    } else {
        g_ai_ac_mode = AI_AC_NONE;
        egui_autocomplete_close(&g_ctx);
    }
}

static void on_ai_copy_code(GuiIdx node, uint32_t block_idx, const char *code, uint32_t len,
                            void *user)
{
    (void)node;
    (void)user;
    uint32_t copy_n = len;
    if (copy_n >= (uint32_t)sizeof(g_ai_copy_buf)) {
        copy_n = (uint32_t)sizeof(g_ai_copy_buf) - 1u;
    }
    if (code && copy_n > 0u) memcpy(g_ai_copy_buf, code, copy_n);
    g_ai_copy_buf[copy_n] = '\0';
    pc_set_clipboard_text(g_ai_copy_buf);
    char msg[96];
    snprintf(msg, sizeof(msg), "Copied code block #%u (%u bytes)", (unsigned)block_idx,
             (unsigned)copy_n);
    ai_set_status(msg);
    egui_toast_show(&g_ctx, "Code copied to clipboard · 已复制代码", EGUI_TOAST_SUCCESS, 1800u);
}

static void on_ai_toggle_block(GuiIdx node, uint32_t block_idx, bool collapsed, void *user)
{
    (void)node;
    (void)user;
    char msg[96];
    snprintf(msg, sizeof(msg), "Tool block #%u %s", (unsigned)block_idx,
             collapsed ? "collapsed · 已折叠" : "expanded · 已展开");
    ai_set_status(msg);
}

static void on_ai_link_click(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                             const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    int lbl_n = (label && label_len > 0u) ? (int)(label_len > 24u ? 24u : label_len) : 0;
    int url_n = (url && url_len > 0u) ? (int)(url_len > 64u ? 64u : url_len) : 0;
    char msg[128];
    snprintf(msg, sizeof(msg), "Link [%.*s] -> %.*s", lbl_n, label ? label : "", url_n,
             url ? url : "");
    ai_set_status(msg);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 2000u);
}

static void on_ai_attach_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_ai_attach_path[0] = '\0';
    if (g_ai_attach_chip != EGUI_NULL_IDX) {
        egui_set_visible(&g_ctx, g_ai_attach_chip, false);
    }
    ai_set_status("Attachment removed · 已移除附件");
}

static void on_pc_drop_file(const char *path, void *user)
{
    (void)user;
    if (!path || !path[0]) return;
    snprintf(g_ai_attach_path, sizeof(g_ai_attach_path), "%s", path);
    snprintf(g_ai_attach_label, sizeof(g_ai_attach_label), "File: %.56s", ai_basename(path));
    if (g_ai_attach_chip != EGUI_NULL_IDX) {
        egui_set_text(&g_ctx, g_ai_attach_chip, g_ai_attach_label);
        egui_set_visible(&g_ctx, g_ai_attach_chip, true);
    }
    if (g_tabs != EGUI_NULL_IDX && egui_tabs_get_active(&g_ctx, g_tabs) != 7u) {
        switch_tab(7u);
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "Attached %.64s · 按 Send 或 Enter 发送解析", ai_basename(path));
    ai_set_status(msg);
    egui_toast_show(&g_ctx, "File attached to AI Worker · 已附加文件", EGUI_TOAST_INFO, 1800u);
    pc_wake();
}

static void egui_pc_toggle_theme(void)
{
    g_dark = !g_dark;
    egui_set_state(&g_ctx, g_theme_switch, ST_CHECKED, g_dark);
    egui_set_theme(&g_ctx, g_dark ? &g_pc_dark_sheet : &g_pc_light_sheet);
    egui_toast_show(&g_ctx, g_dark ? "Dark Theme · 暗色主题" : "Light Theme · 亮色主题",
                    EGUI_TOAST_INFO, 2000u);
}

static void pc_toggle_theme_cb(void *user)
{
    (void)user;
    egui_pc_toggle_theme();
}

static void build_desktop_ui(void)
{
    egui_init(&g_ctx, pc_hal(), &g_pc_light_sheet);
    egui_set_font(&g_ctx, &g_font_ui);
#ifdef EGUI_USE_FREETYPE
    g_ft = egui_ft_create(NULL, NULL);
    if (g_ft) egui_set_font_backend(&g_ctx, egui_ft_backend(g_ft));
#endif
    pc_sync_dpi(&g_ctx, g_ft);
    egui_set_user_data(&g_ctx, &g_level);
    egui_set_on_context_menu(&g_ctx, on_context_menu);
    egui_set_on_shortcut(&g_ctx, on_pc_shortcut);
    egui_set_file_dialog_handler(&g_ctx, demo_file_dialog_handler, NULL);
    pc_set_drop_file_cb(on_pc_drop_file, NULL);

    GuiIdx root = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* Top cascading MenuBar */
    GuiIdx mb_row = egui_add_node(&g_ctx, root, TAG_BOX, CLS_ROW);
    g_menubar = egui_add_node(&g_ctx, mb_row, TAG_MENUBAR, 0);
    egui_menubar_set_menus(&g_ctx, g_menubar, g_mb_menus, 3u, on_menubar_select);
    (void)egui_add_node(&g_ctx, mb_row, TAG_BOX, CLS_GROW);
    GuiIdx ver_top = egui_add_node(&g_ctx, mb_row, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, ver_top, "Ctrl+K 命令面板 · F2 切换主题 · 右键菜单 · 42 Widgets");

    /* Topbar */
    GuiIdx topbar = egui_add_node(&g_ctx, root, TAG_BOX, CLS_TOPBAR);
    GuiIdx logo = egui_add_node(&g_ctx, topbar, TAG_IMAGE, 0);
    egui_image_set(&g_ctx, logo, &g_pc_logo);
    GuiIdx brand = egui_add_node(&g_ctx, topbar, TAG_LABEL, CLS_BRAND);
    egui_set_text(&g_ctx, brand, "eGUI Desktop");

    g_search = egui_add_node(&g_ctx, topbar, TAG_INPUT, CLS_SEARCH);
    egui_input_bind(&g_ctx, g_search, g_filter, sizeof(g_filter), "搜索模块 / Filter...");
    egui_input_set_callbacks(&g_ctx, g_search, on_filter_change, NULL);

    g_popover_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_popover_btn, "Popover");
    egui_set_on_click(&g_ctx, g_popover_btn, on_open_popover_btn);
    egui_set_tooltip(&g_ctx, g_popover_btn, "锚定式 Popover 气泡浮层");

    g_drawer_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_drawer_btn, "Drawer");
    egui_set_on_click(&g_ctx, g_drawer_btn, on_open_drawer_btn);
    egui_set_tooltip(&g_ctx, g_drawer_btn, "右侧滑出 Drawer 抽屉面板");

    GuiIdx msgbox_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, msgbox_btn, "MsgBox");
    egui_set_on_click(&g_ctx, msgbox_btn, on_open_msgbox_btn);

    GuiIdx theme_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, theme_btn, "Theme");
    egui_set_on_click(&g_ctx, theme_btn, on_theme_click);
    egui_set_tooltip(&g_ctx, theme_btn, "切换 Light / Dark 主题 (F2)");

    GuiIdx modal_btn = egui_add_node(&g_ctx, topbar, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, modal_btn, "Modal");
    egui_set_on_click(&g_ctx, modal_btn, on_open_modal);
    egui_set_tooltip(&g_ctx, modal_btn, "打开居中 Modal 对话框");

    /* Workspace: sidebar + main_pane */
    GuiIdx workspace = egui_add_node(&g_ctx, root, TAG_BOX, CLS_WORKSPACE);
    GuiIdx sidebar = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_SIDEBAR);
    GuiIdx nav_hdr = egui_add_node(&g_ctx, sidebar, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, nav_hdr, "WORKBENCH 导航");

    static const char *nav_labels[NAV_COUNT] = {
        "Overview 概览", "Telemetry 图表", "Components 组件", "Overlays 浮层", "AI Worker 智能体"};
    for (int i = 0; i < (int)NAV_COUNT; i++) {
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

    g_multi_chk = egui_add_node(&g_ctx, sidebar, TAG_CHECKBOX, 0);
    egui_set_text(&g_ctx, g_multi_chk, "Multi-Select 多选");
    egui_set_on_click(&g_ctx, g_multi_chk, on_multi_toggle);

    (void)egui_add_node(&g_ctx, sidebar, TAG_DIVIDER, 0);
    GuiIdx led_row = egui_add_node(&g_ctx, sidebar, TAG_BOX, CLS_ROW);
    g_led_ok = egui_add_node(&g_ctx, led_row, TAG_LED, 0);
    egui_set_size(&g_ctx, g_led_ok, 14, 14);
    egui_led_configure(&g_ctx, g_led_ok, 0xFF22C55Eu, true, 255u);
    g_led_pulse = egui_add_node(&g_ctx, led_row, TAG_LED, 0);
    egui_set_size(&g_ctx, g_led_pulse, 14, 14);
    egui_led_configure(&g_ctx, g_led_pulse, 0xFF38BDF8u, true, 255u);
    egui_led_set_blink(&g_ctx, g_led_pulse, 650u);
    GuiIdx led_lbl = egui_add_node(&g_ctx, led_row, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, led_lbl, "HAL Live");
    (void)egui_add_node(&g_ctx, led_row, TAG_BOX, CLS_GROW);
    (void)egui_add_node(&g_ctx, led_row, TAG_SPINNER, 0);

    (void)egui_add_node(&g_ctx, sidebar, TAG_BOX, CLS_GROW);
    GuiIdx ver = egui_add_node(&g_ctx, sidebar, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, ver, "42 Widgets · ARGB8888");

    GuiIdx main_pane = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_MAIN_PANE);

    /* Top summary & control card */
    GuiIdx card = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_CARD);
    GuiIdx head_row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    g_status_dot = egui_add_node(&g_ctx, head_row, TAG_BOX, CLS_DOT_OFF);
    g_heading = egui_add_node(&g_ctx, head_row, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, g_heading, g_nav_titles[0]);
    g_breadcrumb = egui_add_node(&g_ctx, head_row, TAG_BREADCRUMB, 0);
    egui_breadcrumb_set_separator(&g_ctx, g_breadcrumb, "/");
    egui_breadcrumb_set_on_select(&g_ctx, g_breadcrumb, on_breadcrumb_select);
    (void)egui_add_node(&g_ctx, head_row, TAG_BOX, CLS_GROW);
    g_level_label = egui_add_node(&g_ctx, head_row, TAG_LABEL, CLS_MUTED);

    g_progress = egui_add_node(&g_ctx, card, TAG_PROGRESS, 0);
    egui_set_range(&g_ctx, g_progress, 0, 100, (int16_t)g_level, 1);

    g_slider = egui_add_node(&g_ctx, card, TAG_SLIDER, 0);
    egui_set_range(&g_ctx, g_slider, 0, 100, (int16_t)g_level, 5);
    egui_set_on_value_change(&g_ctx, g_slider, on_level_widget_change);

    GuiIdx ctrl_row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    static const char *radio_labels[3] = {"All 全部", "Ready 就绪", "MCU"};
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
    egui_set_on_value_change(&g_ctx, g_spinbox, on_level_widget_change);

    g_count_label = egui_add_node(&g_ctx, ctrl_row, TAG_LABEL, CLS_MUTED);
    g_select = egui_add_node(&g_ctx, ctrl_row, TAG_SELECT, 0);
    egui_select_set_options(&g_ctx, g_select, g_view_opts,
                            (uint16_t)(sizeof(g_view_opts) / sizeof(g_view_opts[0])), 0);
    egui_select_set_on_change(&g_ctx, g_select, on_select_change);

    /* Scrollable 7-tab bar */
    g_tabs = egui_add_node(&g_ctx, main_pane, TAG_TABS, 0);
    egui_tabs_set_items(&g_ctx, g_tabs, g_tab_labels, TAB_COUNT, 0);
    egui_tabs_set_flags(&g_ctx, g_tabs, EGUI_TABS_SCROLLABLE);
    egui_tabs_set_on_change(&g_ctx, g_tabs, on_tab_change);

    /* Tab 0: Virtualized Multi-Column Table (sort + resize + multi-select) */
    static const char *const vhdrs[3] = {"ID", "Module / Telemetry · 模块与通道", "Status"};
    static const uint16_t vcols[3] = {64u, 0u, 88u};
    g_vlist = egui_add_node(&g_ctx, main_pane, TAG_LIST, 0);
    egui_list_configure(&g_ctx, g_vlist, VLIST_TOTAL, 28, vlist_get_cell);
    egui_list_set_columns(&g_ctx, g_vlist, 3u, vhdrs, vcols, 30);
    egui_list_set_resizable(&g_ctx, g_vlist, true);
    egui_list_set_on_header_click(&g_ctx, g_vlist, on_vlist_header);
    egui_list_set_callbacks(&g_ctx, g_vlist, on_vlist_select, NULL);
    egui_set_tooltip(&g_ctx, g_vlist, "可排序/可调列宽虚拟 200 行表格");

    /* Tab 1: Charts, Gauge, Arc & Vector Canvas */
    g_panel_charts = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    GuiIdx ch_bar = egui_add_node(&g_ctx, g_panel_charts, TAG_BOX, CLS_WRAP_ROW);
    GuiIdx ch_title = egui_add_node(&g_ctx, ch_bar, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, ch_title, "Chart, Gauge, Arc & Canvas · 实时数据可视化");
    (void)egui_add_node(&g_ctx, ch_bar, TAG_BOX, CLS_GROW);
    g_chart_seg = egui_add_node(&g_ctx, ch_bar, TAG_SEGMENTED, 0);
    egui_segmented_set_options(&g_ctx, g_chart_seg, g_seg_modes, 4u, 0u);
    egui_segmented_set_on_change(&g_ctx, g_chart_seg, on_chart_seg_change);

    GuiIdx gauge_anim_btn = egui_add_node(&g_ctx, ch_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, gauge_anim_btn, "Animate Gauge");
    egui_set_on_click(&g_ctx, gauge_anim_btn, on_anim_gauge_btn);

    GuiIdx menu_btn = egui_add_node(&g_ctx, ch_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, menu_btn, "Menu · 菜单");
    egui_set_on_click(&g_ctx, menu_btn, on_open_menu_btn);

    GuiIdx viz_row = egui_add_node(&g_ctx, g_panel_charts, TAG_BOX, CLS_WRAP_ROW);
    g_chart = egui_add_node(&g_ctx, viz_row, TAG_CHART, 0);
    egui_set_size(&g_ctx, g_chart, 340, 152);
    egui_chart_configure(
        &g_ctx, g_chart, EGUI_CHART_LINE, 0, 100,
        (uint8_t)(EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_POINTS | EGUI_CHART_SHOW_AXES));
    egui_chart_set_grid(&g_ctx, g_chart, 4u, 5u);
    egui_chart_set_series(&g_ctx, g_chart, 0u, g_chart_primary, 12u, 0xFF2563EBu);
    egui_chart_set_series(&g_ctx, g_chart, 1u, g_chart_baseline, 12u, 0xFF16A34Au);
    egui_chart_set_on_select(&g_ctx, g_chart, on_chart_point_select);

    g_gauge = egui_add_node(&g_ctx, viz_row, TAG_GAUGE, 0);
    egui_set_size(&g_ctx, g_gauge, 148, 152);
    egui_gauge_configure(&g_ctx, g_gauge, 0, 100, (int16_t)g_level);
    egui_gauge_set_ticks(&g_ctx, g_gauge, 5u, 3u);
    egui_gauge_set_zone(&g_ctx, g_gauge, 0u, 0, 50, 0xFF16A34Au);
    egui_gauge_set_zone(&g_ctx, g_gauge, 1u, 50, 80, 0xFFF59E0Bu);
    egui_gauge_set_zone(&g_ctx, g_gauge, 2u, 80, 100, 0xFFDC2626u);
    egui_gauge_set_unit(&g_ctx, g_gauge, "%");
    egui_gauge_set_needle_color(&g_ctx, g_gauge, 0xFFEF4444u);
    egui_gauge_set_flags(&g_ctx, g_gauge, (uint8_t)(EGUI_GAUGE_SHOW_VALUE | EGUI_GAUGE_SHOW_TICKS));

    g_arc = egui_add_node(&g_ctx, viz_row, TAG_ARC, 0);
    egui_set_size(&g_ctx, g_arc, 126, 152);
    egui_arc_configure(&g_ctx, g_arc, 0, 100, (int16_t)g_level, 5);
    egui_arc_set_thickness(&g_ctx, g_arc, 10u);
    egui_arc_set_flags(&g_ctx, g_arc, EGUI_ARC_SHOW_VALUE);
    egui_arc_set_on_change(&g_ctx, g_arc, on_level_widget_change);

    g_canvas = egui_add_node(&g_ctx, g_panel_charts, TAG_CANVAS, 0);
    egui_canvas_set_draw(&g_ctx, g_canvas, draw_telemetry_canvas);

    /* Tab 2: IDE Workspace (Splitter + Tree + TextArea + Accordion) */
    g_panel_ide = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_PANE);
    g_splitter = egui_add_node(&g_ctx, g_panel_ide, TAG_SPLITTER, 0);
    egui_splitter_configure(&g_ctx, g_splitter, EGUI_SPLIT_HORIZONTAL, 320);
    egui_splitter_set_min_sizes(&g_ctx, g_splitter, 140, 200);

    g_tree = egui_add_node(&g_ctx, g_splitter, TAG_TREE, 0);
    egui_tree_set_items(&g_ctx, g_tree, g_tree_items, TREE_COUNT);
    egui_tree_set_row_height(&g_ctx, g_tree, 24);
    egui_tree_set_indent(&g_ctx, g_tree, 14);
    egui_tree_set_callbacks(&g_ctx, g_tree, on_tree_select, NULL, on_tree_activate);

    GuiIdx ide_right = egui_add_node(&g_ctx, g_splitter, TAG_BOX, CLS_COL);
    g_textarea = egui_add_node(&g_ctx, ide_right, TAG_TEXTAREA, 0);
    egui_set_size(&g_ctx, g_textarea, 320, 140);
    egui_textarea_bind(&g_ctx, g_textarea, g_notes_buf, (uint16_t)sizeof(g_notes_buf),
                       "Type multiline text here...");
    egui_textarea_set_flags(&g_ctx, g_textarea, EGUI_TEXTAREA_MONO);

    g_accordion = egui_add_node(&g_ctx, ide_right, TAG_ACCORDION, 0);
    egui_accordion_set_flags(&g_ctx, g_accordion, EGUI_ACCORDION_MULTI);
    egui_accordion_set_header_height(&g_ctx, g_accordion, 26);

    GuiIdx acc_p0 = egui_add_node(&g_ctx, g_accordion, TAG_BOX, CLS_COL);
    GuiIdx acc_t0 = egui_add_node(&g_ctx, acc_p0, TAG_LABEL, CLS_BODY);
    egui_set_text(&g_ctx, acc_t0, "Profile: EGUI_DESKTOP=1 (ARGB8888, 32 CSS classes)");

    GuiIdx acc_p1 = egui_add_node(&g_ctx, g_accordion, TAG_BOX, CLS_COL);
    GuiIdx acc_t1 = egui_add_node(&g_ctx, acc_p1, TAG_LABEL, CLS_BODY);
    egui_set_text(&g_ctx, acc_t1, "MCU Budget: GuiNode<=40B, CssComputed<=32B, 0 malloc");

    GuiIdx acc_p2 = egui_add_node(&g_ctx, g_accordion, TAG_BOX, CLS_COL);
    GuiIdx acc_t2 = egui_add_node(&g_ctx, acc_p2, TAG_LABEL, CLS_BODY);
    egui_set_text(&g_ctx, acc_t2, "Keys: Tab/Shift+Tab focus, Arrows navigate, F2 theme");

    static const char *const acc_titles[3] = {
        "Build Profile · 双端配置", "MCU Footprint · 内存预算", "Keyboard Shortcuts · 快捷键"};
    static GuiIdx acc_panels[3];
    acc_panels[0] = acc_p0;
    acc_panels[1] = acc_p1;
    acc_panels[2] = acc_p2;
    egui_accordion_set_sections(&g_ctx, g_accordion, acc_titles, acc_panels, 3u);
    egui_accordion_set_expanded(&g_ctx, g_accordion, 0u, true);

    /* Tab 3: Form Pickers (Combobox, Input variants, Dual Slider, DatePicker, ColorPicker) */
    g_panel_pickers = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    GuiIdx pk_hdr = egui_add_node(&g_ctx, g_panel_pickers, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, pk_hdr, "Form Pickers · 组合框、双滑块、日历与拾色器");

    GuiIdx pk_inputs = egui_add_node(&g_ctx, g_panel_pickers, TAG_BOX, CLS_WRAP_ROW);
    g_combobox = egui_add_node(&g_ctx, pk_inputs, TAG_COMBOBOX, 0);
    egui_set_size(&g_ctx, g_combobox, 172, 34);
    egui_combobox_bind(&g_ctx, g_combobox, g_combo_buf, (uint16_t)sizeof(g_combo_buf),
                       "Target MCU...");
    egui_combobox_set_items(&g_ctx, g_combobox, g_combo_items,
                            (uint16_t)(sizeof(g_combo_items) / sizeof(g_combo_items[0])));
    egui_combobox_set_flags(&g_ctx, g_combobox, EGUI_COMBO_OPEN_ON_TYPE);
    egui_combobox_set_selected(&g_ctx, g_combobox, 0);
    egui_combobox_set_callbacks(&g_ctx, g_combobox, on_combo_select, NULL);

    GuiIdx pass_in = egui_add_node(&g_ctx, pk_inputs, TAG_INPUT, CLS_SEARCH);
    egui_set_size(&g_ctx, pass_in, 140, 34);
    egui_input_bind(&g_ctx, pass_in, g_pass_buf, (uint16_t)sizeof(g_pass_buf), "Password");
    egui_input_set_flags(&g_ctx, pass_in, EGUI_INPUT_PASSWORD);

    GuiIdx num_in = egui_add_node(&g_ctx, pk_inputs, TAG_INPUT, CLS_SEARCH);
    egui_set_size(&g_ctx, num_in, 110, 34);
    egui_input_bind(&g_ctx, num_in, g_num_buf, (uint16_t)sizeof(g_num_buf), "Digits");
    egui_input_set_filter(&g_ctx, num_in, digit_only_filter);

    GuiIdx ro_in = egui_add_node(&g_ctx, pk_inputs, TAG_INPUT, CLS_SEARCH);
    egui_set_size(&g_ctx, ro_in, 160, 34);
    egui_input_bind(&g_ctx, ro_in, g_ro_buf, (uint16_t)sizeof(g_ro_buf), NULL);
    egui_input_set_flags(&g_ctx, ro_in, EGUI_INPUT_READONLY);

    GuiIdx rng_row = egui_add_node(&g_ctx, g_panel_pickers, TAG_BOX, CLS_ROW);
    g_range_label = egui_add_node(&g_ctx, rng_row, TAG_LABEL, CLS_BODY);
    egui_set_text(&g_ctx, g_range_label, "Range: 20% - 80%");
    g_range_slider = egui_add_node(&g_ctx, rng_row, TAG_SLIDER, 0);
    egui_set_size(&g_ctx, g_range_slider, 360, 24);
    egui_set_range(&g_ctx, g_range_slider, 0, 100, 20, 5);
    egui_slider_set_dual(&g_ctx, g_range_slider, 20, 80);
    egui_slider_set_on_range_change(&g_ctx, g_range_slider, on_dual_range_change);

    GuiIdx pk_cols = egui_add_node(&g_ctx, g_panel_pickers, TAG_BOX, CLS_WRAP_ROW);
    GuiIdx dp_col = egui_add_node(&g_ctx, pk_cols, TAG_BOX, CLS_COL);
    g_date_label = egui_add_node(&g_ctx, dp_col, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_date_label, "Date: 2026-12-13");
    g_datepicker = egui_add_node(&g_ctx, dp_col, TAG_DATEPICKER, 0);
    egui_set_size(&g_ctx, g_datepicker, 248, 212);
    egui_datepicker_configure(&g_ctx, g_datepicker, 2026, 12u, 13u);
    egui_datepicker_set_on_change(&g_ctx, g_datepicker, on_date_change);

    GuiIdx cp_col = egui_add_node(&g_ctx, pk_cols, TAG_BOX, CLS_COL);
    g_color_label = egui_add_node(&g_ctx, cp_col, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_color_label, "Color: #2563EB");
    g_colorpicker = egui_add_node(&g_ctx, cp_col, TAG_COLORPICKER, 0);
    egui_set_size(&g_ctx, g_colorpicker, 236, 212);
    egui_colorpicker_configure(
        &g_ctx, g_colorpicker, 0xFF2563EBu,
        (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW));
    egui_colorpicker_set_swatches(&g_ctx, g_colorpicker, g_cp_swatches, 8u);
    egui_colorpicker_set_on_change(&g_ctx, g_colorpicker, on_color_change);

    /* Tab 4: GridView, Chips & Pagination */
    g_panel_grid = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_PANE);
    GuiIdx chip_row = egui_add_node(&g_ctx, g_panel_grid, TAG_BOX, CLS_WRAP_ROW);
    static const char *const chip_txt[4] = {"Desktop", "MCU", "ARGB8888", "Zero-Malloc"};
    for (int i = 0; i < 4; i++) {
        g_chips[i] = egui_add_node(&g_ctx, chip_row, TAG_CHIP, 0);
        egui_set_text(&g_ctx, g_chips[i], chip_txt[i]);
        if (i < 2) {
            egui_chip_set_flags(&g_ctx, g_chips[i], EGUI_CHIP_CHECKABLE);
            egui_chip_set_checked(&g_ctx, g_chips[i], i == 0);
        } else {
            egui_chip_set_flags(&g_ctx, g_chips[i], EGUI_CHIP_CLOSABLE);
            egui_chip_set_on_close(&g_ctx, g_chips[i], on_chip_close);
        }
    }
    GuiIdx restore_btn = egui_add_node(&g_ctx, chip_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, restore_btn, "Restore Chips");
    egui_set_on_click(&g_ctx, restore_btn, on_restore_chips);

    g_gridview = egui_add_node(&g_ctx, g_panel_grid, TAG_GRIDVIEW, 0);
    egui_gridview_set_model(&g_ctx, g_gridview, 48u, grid_get_label);
    egui_gridview_set_cell_size(&g_ctx, g_gridview, 118, 72, 8);
    egui_gridview_set_draw_cell(&g_ctx, g_gridview, grid_draw_cell);
    egui_gridview_set_on_select(&g_ctx, g_gridview, on_grid_select);
    egui_gridview_set_on_activate(&g_ctx, g_gridview, on_grid_activate);

    GuiIdx pg_row = egui_add_node(&g_ctx, g_panel_grid, TAG_BOX, CLS_ROW);
    g_pagination = egui_add_node(&g_ctx, pg_row, TAG_PAGINATION, 0);
    egui_pagination_set_total(&g_ctx, g_pagination, 12u, 1u);
    egui_pagination_set_on_change(&g_ctx, g_pagination, on_pagination_change);
    (void)egui_add_node(&g_ctx, pg_row, TAG_BOX, CLS_GROW);
    g_page_label = egui_add_node(&g_ctx, pg_row, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_page_label, "Page 1 / 12");

    /* Tab 5: Embedded / Touch HMI (PageView, Roller, Virtual Keyboard) */
    g_panel_hmi = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    GuiIdx hmi_top = egui_add_node(&g_ctx, g_panel_hmi, TAG_BOX, CLS_WRAP_ROW);
    GuiIdx pv_col = egui_add_node(&g_ctx, hmi_top, TAG_BOX, CLS_COL);
    g_pageview = egui_add_node(&g_ctx, pv_col, TAG_PAGEVIEW, 0);
    egui_set_size(&g_ctx, g_pageview, 320, 130);
    egui_pageview_configure(&g_ctx, g_pageview, EGUI_PAGEVIEW_INDICATORS);

    static const char *const pv_titles[3] = {"Page 1 · Swipe Carousel", "Page 2 · MCU Telemetry",
                                             "Page 3 · Zero-Heap Core"};
    static const char *const pv_bodies[3] = {"支持手势左右滑动与惯性回弹，适用于工业 HMI "
                                             "与触摸面板切换。",
                                             "UART/DMA/SPI "
                                             "传感器实时采样页，可配合图表与虚拟滚轮使用。",
                                             "整套滑动分页零堆分配、纯整数动画驱动 "
                                             "(egui_pageview_scroll_to)。"};
    for (int i = 0; i < 3; i++) {
        GuiIdx pg = egui_add_node(&g_ctx, g_pageview, TAG_BOX, CLS_CARD);
        GuiIdx pt = egui_add_node(&g_ctx, pg, TAG_LABEL, CLS_HEADING);
        egui_set_text(&g_ctx, pt, pv_titles[i]);
        GuiIdx pb = egui_add_node(&g_ctx, pg, TAG_LABEL, CLS_WRAP);
        egui_set_text(&g_ctx, pb, pv_bodies[i]);
    }
    GuiIdx pv_btns = egui_add_node(&g_ctx, pv_col, TAG_BOX, CLS_ROW);
    GuiIdx prev_pg = egui_add_node(&g_ctx, pv_btns, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, prev_pg, "< Prev Page");
    egui_set_on_click(&g_ctx, prev_pg, on_pv_prev);
    GuiIdx next_pg = egui_add_node(&g_ctx, pv_btns, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, next_pg, "Next Page >");
    egui_set_on_click(&g_ctx, next_pg, on_pv_next);

    GuiIdx rl_col = egui_add_node(&g_ctx, hmi_top, TAG_BOX, CLS_COL);
    g_roller = egui_add_node(&g_ctx, rl_col, TAG_ROLLER, 0);
    egui_set_size(&g_ctx, g_roller, 150, 130);
    egui_roller_set_options(&g_ctx, g_roller, g_baud_opts, 6u, 4u);
    egui_roller_set_visible_rows(&g_ctx, g_roller, 5u);
    egui_roller_set_flags(&g_ctx, g_roller, EGUI_ROLLER_INFINITE);
    egui_roller_set_on_change(&g_ctx, g_roller, on_roller_change);
    g_roller_label = egui_add_node(&g_ctx, rl_col, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_roller_label, "UART: 115200 bps");

    g_kb_target = egui_add_node(&g_ctx, g_panel_hmi, TAG_INPUT, CLS_SEARCH);
    egui_set_size(&g_ctx, g_kb_target, 520, 34);
    egui_input_bind(&g_ctx, g_kb_target, g_kb_buf, (uint16_t)sizeof(g_kb_buf),
                    "Tap virtual keyboard below...");

    g_keyboard = egui_add_node(&g_ctx, g_panel_hmi, TAG_KEYBOARD, 0);
    egui_set_size(&g_ctx, g_keyboard, 520, 166);
    egui_keyboard_configure(&g_ctx, g_keyboard, EGUI_KB_LOWER, g_kb_target);
    egui_keyboard_set_callbacks(&g_ctx, g_keyboard, NULL, on_kb_submit);

    /* Tab 6: Overlays, RichText, File Dialog & Filtered Module List */
    g_list_card = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_LIST_CARD);
    GuiIdx wrap_title = egui_add_node(&g_ctx, g_list_card, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, wrap_title, "RichText, Overlays & Scrollable Module Inventory");
    g_richtext = egui_add_node(&g_ctx, g_list_card, TAG_RICHTEXT, 0);
    egui_set_size(&g_ctx, g_richtext, 600, 52);
    egui_richtext_set_spans(&g_ctx, g_richtext, g_rich_spans, 9u);
    egui_richtext_set_flags(&g_ctx, g_richtext, EGUI_RICHTEXT_SELECTABLE);
    egui_richtext_set_on_link(&g_ctx, g_richtext, on_richtext_link);

    GuiIdx play_row = egui_add_node(&g_ctx, g_list_card, TAG_BOX, CLS_WRAP_ROW);
    GuiIdx toast_btn = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, toast_btn, "Toast · 通知");
    egui_set_on_click(&g_ctx, toast_btn, on_toast_demo_btn);
    GuiIdx dlg_btn2 = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, dlg_btn2, "Modal · 弹窗");
    egui_set_on_click(&g_ctx, dlg_btn2, on_open_modal);
    GuiIdx pop_btn2 = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, pop_btn2, "Popover · 气泡");
    egui_set_on_click(&g_ctx, pop_btn2, on_open_popover_btn);
    GuiIdx drw_btn2 = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, drw_btn2, "Drawer · 抽屉");
    egui_set_on_click(&g_ctx, drw_btn2, on_open_drawer_btn);
    GuiIdx mb_btn2 = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, mb_btn2, "MessageBox");
    egui_set_on_click(&g_ctx, mb_btn2, on_open_msgbox_btn);
    GuiIdx fd_btn = egui_add_node(&g_ctx, play_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, fd_btn, "File Dialog...");
    egui_set_on_click(&g_ctx, fd_btn, on_file_dialog_btn);

    g_file_label = egui_add_node(&g_ctx, g_list_card, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_file_label, "File Dialog Hook: Ready");

    (void)egui_add_node(&g_ctx, g_list_card, TAG_DIVIDER, 0);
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

    /* Tab 7: Interactive AI Worker Workspace (DocView + Streaming Markdown + TextArea) */
    g_panel_ai = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_PANE);
    GuiIdx ai_bar = egui_add_node(&g_ctx, g_panel_ai, TAG_BOX, CLS_WRAP_ROW);
    GuiIdx ai_hdr = egui_add_node(&g_ctx, ai_bar, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, ai_hdr, "AI Worker");

    g_ai_attach_chip = egui_add_node(&g_ctx, ai_bar, TAG_CHIP, 0);
    egui_chip_set_flags(&g_ctx, g_ai_attach_chip, EGUI_CHIP_CLOSABLE);
    egui_chip_set_on_close(&g_ctx, g_ai_attach_chip, on_ai_attach_close);
    egui_set_visible(&g_ctx, g_ai_attach_chip, false);

    g_ai_mono_chip = egui_add_node(&g_ctx, ai_bar, TAG_CHIP, 0);
    egui_set_text(&g_ctx, g_ai_mono_chip, "Mono");
    egui_chip_set_flags(&g_ctx, g_ai_mono_chip, EGUI_CHIP_CHECKABLE);
    egui_set_on_click(&g_ctx, g_ai_mono_chip, on_ai_mono_toggle);

    (void)egui_add_node(&g_ctx, ai_bar, TAG_BOX, CLS_GROW);
    GuiIdx ai_cmd_btn = egui_add_node(&g_ctx, ai_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, ai_cmd_btn, "Ctrl+K");
    egui_set_on_click(&g_ctx, ai_cmd_btn, on_open_cmd_palette_btn);
    egui_set_tooltip(&g_ctx, ai_cmd_btn, "打开全局 Command Palette (Ctrl+K)");

    GuiIdx ai_demo_btn = egui_add_node(&g_ctx, ai_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, ai_demo_btn, "Demo Prompt");
    egui_set_on_click(&g_ctx, ai_demo_btn, on_ai_demo_prompt_click);

    GuiIdx ai_bot_btn = egui_add_node(&g_ctx, ai_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, ai_bot_btn, "Bottom");
    egui_set_on_click(&g_ctx, ai_bot_btn, on_ai_scroll_end_click);

    GuiIdx ai_clr_btn = egui_add_node(&g_ctx, ai_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, ai_clr_btn, "Clear");
    egui_set_on_click(&g_ctx, ai_clr_btn, on_ai_clear_click);

    g_ai_status_label = egui_add_node(&g_ctx, g_panel_ai, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_ai_status_label, g_ai_status_buf);

    g_ai_docview = egui_add_node(&g_ctx, g_panel_ai, TAG_DOCVIEW, CLS_GROW);
    egui_docview_set_flags(&g_ctx, g_ai_docview,
                           (uint8_t)(EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_FOLLOW_BOTTOM));
    egui_docview_set_on_copy_code(&g_ctx, g_ai_docview, on_ai_copy_code);
    egui_docview_set_on_toggle_block(&g_ctx, g_ai_docview, on_ai_toggle_block);
    egui_docview_set_on_link_click(&g_ctx, g_ai_docview, on_ai_link_click);
    egui_docview_set_on_block_action(&g_ctx, g_ai_docview, on_ai_block_action);

    GuiIdx ai_comp = egui_add_node(&g_ctx, g_panel_ai, TAG_BOX, CLS_ROW);
    g_ai_prompt = egui_add_node(&g_ctx, ai_comp, TAG_TEXTAREA, CLS_GROW);
    egui_textarea_bind(&g_ctx, g_ai_prompt, g_ai_prompt_buf, (uint16_t)sizeof(g_ai_prompt_buf),
                       "Ask AI Worker... (/ commands, @ files, Ctrl+K Palette, Enter=Send)");
    egui_textarea_set_flags(&g_ctx, g_ai_prompt, EGUI_TEXTAREA_ENTER_SUBMIT);
    egui_textarea_set_auto_grow(&g_ctx, g_ai_prompt, true, 2u, 5u);
    egui_textarea_set_on_change(&g_ctx, g_ai_prompt, on_ai_prompt_change);
    egui_textarea_set_on_submit(&g_ctx, g_ai_prompt, on_ai_prompt_submit);

    GuiIdx ai_btn_col = egui_add_node(&g_ctx, ai_comp, TAG_BOX, CLS_COL);
    g_ai_send_btn = egui_add_node(&g_ctx, ai_btn_col, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, g_ai_send_btn, "Send 发送");
    egui_set_on_click(&g_ctx, g_ai_send_btn, on_ai_send_click);
    g_ai_stop_btn = egui_add_node(&g_ctx, ai_btn_col, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_ai_stop_btn, "Stop 停止");
    egui_set_state(&g_ctx, g_ai_stop_btn, ST_DISABLED, true);
    egui_set_on_click(&g_ctx, g_ai_stop_btn, on_ai_stop_click);

    g_tab_panels[0] = g_vlist;
    g_tab_panels[1] = g_panel_charts;
    g_tab_panels[2] = g_panel_ide;
    g_tab_panels[3] = g_panel_pickers;
    g_tab_panels[4] = g_panel_grid;
    g_tab_panels[5] = g_panel_hmi;
    g_tab_panels[6] = g_list_card;
    g_tab_panels[7] = g_panel_ai;
    egui_tabs_set_panels(&g_ctx, g_tabs, g_tab_panels, TAB_COUNT);

    /* Root overlays: Modal, Popover, Drawer */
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

    g_popover = egui_add_node(&g_ctx, root, TAG_POPOVER, 0);
    egui_set_size(&g_ctx, g_popover, 236, 120);
    GuiIdx pop_t = egui_add_node(&g_ctx, g_popover, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, pop_t, "Anchored Popover");
    GuiIdx pop_d = egui_add_node(&g_ctx, g_popover, TAG_LABEL, CLS_WRAP);
    egui_set_text(&g_ctx, pop_d, "自动选择空闲方位并绘制指向锚点的箭头，按 Esc 关闭。");
    GuiIdx pop_row = egui_add_node(&g_ctx, g_popover, TAG_BOX, CLS_ROW);
    (void)egui_add_node(&g_ctx, pop_row, TAG_BOX, CLS_GROW);
    GuiIdx pop_ok = egui_add_node(&g_ctx, pop_row, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, pop_ok, "Close");
    egui_set_on_click(&g_ctx, pop_ok, on_close_popover_btn);

    g_drawer = egui_add_node(&g_ctx, root, TAG_DRAWER, 0);
    GuiIdx drw_t = egui_add_node(&g_ctx, g_drawer, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, drw_t, "Inspector Drawer · 抽屉");
    GuiIdx drw_d = egui_add_node(&g_ctx, g_drawer, TAG_LABEL, CLS_WRAP);
    egui_set_text(&g_ctx, drw_d, "支持四边滑入动画 (EGUI_EASE_OUT_QUAD)、半透明遮罩与焦点陷阱。");
    (void)egui_add_node(&g_ctx, g_drawer, TAG_DIVIDER, 0);
    GuiIdx drw_th = egui_add_node(&g_ctx, g_drawer, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, drw_th, "Toggle Theme · 切换主题");
    egui_set_on_click(&g_ctx, drw_th, on_theme_click);
    GuiIdx drw_msg = egui_add_node(&g_ctx, g_drawer, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, drw_msg, "Open MessageBox");
    egui_set_on_click(&g_ctx, drw_msg, on_open_msgbox_btn);
    (void)egui_add_node(&g_ctx, g_drawer, TAG_BOX, CLS_GROW);
    GuiIdx drw_close = egui_add_node(&g_ctx, g_drawer, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, drw_close, "Close Drawer");
    egui_set_on_click(&g_ctx, drw_close, on_close_drawer_btn);

    update_breadcrumb_for_tab(0u);
    sync_level_ui((int16_t)g_level);
    apply_filter();
    ai_seed_welcome();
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
            if (v >= 0) switch_tab((uint16_t)v);
        } else if (!strcmp(argv[i], "--chart-type") && i + 1 < argc) {
            v = atoi(argv[++i]);
            if (v >= 0 && v <= (int)EGUI_CHART_SCATTER) {
                egui_segmented_set_selected(&g_ctx, g_chart_seg, (uint16_t)v);
                egui_chart_set_type(&g_ctx, g_chart, (GuiChartType)v);
            }
        } else if (!strcmp(argv[i], "--list-row") && i + 1 < argc) {
            v = atoi(argv[++i]);
            if (v >= 0) {
                egui_list_set_selected(&g_ctx, g_vlist, (int32_t)v);
                egui_list_scroll_to_row(&g_ctx, g_vlist, (uint32_t)v);
            }
        } else if (!strcmp(argv[i], "--tick") && i + 1 < argc) {
            v = atoi(argv[++i]);
            if (v > 0) (void)egui_tick(&g_ctx, (uint32_t)v);
            if (g_ai_streaming || pc_worker_is_busy(&g_ai_worker)) SDL_Delay(8u);
            (void)ai_drain_worker_events();
        } else if (!strcmp(argv[i], "--wait-ai")) {
            for (int k = 0; k < 1500; k++) {
                while (ai_drain_worker_events()) {
                }
                if (!g_ai_streaming && !pc_worker_is_busy(&g_ai_worker)) {
                    while (ai_drain_worker_events()) {
                    }
                    break;
                }
                SDL_Delay(2u);
            }
        } else if (!strcmp(argv[i], "--stop-ai")) {
            on_ai_stop_click(EGUI_NULL_IDX, NULL);
        } else if (!strcmp(argv[i], "--menu")) {
            egui_menu_open(&g_ctx, 420, 260, g_ctx_menu_items, 6u, on_menu_pick);
        } else if (!strcmp(argv[i], "--modal")) {
            egui_modal_open(&g_ctx, g_modal, true, NULL);
        } else if (!strcmp(argv[i], "--popover")) {
            open_demo_popover();
        } else if (!strcmp(argv[i], "--drawer")) {
            egui_drawer_open(&g_ctx, g_drawer, EGUI_DRAWER_RIGHT, 260, true, NULL);
        } else if (!strcmp(argv[i], "--msgbox")) {
            open_demo_msgbox();
        } else if (!strcmp(argv[i], "--cmd-palette")) {
            open_command_palette();
        } else if (!strcmp(argv[i], "--focus-ai-prompt")) {
            switch_tab(7u);
            egui_render_frame(&g_ctx, pc_tile_bufs());
            const GuiNode *pn = &g_ctx.nodes[g_ai_prompt];
            egui_input_touch(&g_ctx, (int16_t)(pn->x + 8), (int16_t)(pn->y + 8), true);
            egui_render_frame(&g_ctx, pc_tile_bufs());
            egui_input_touch(&g_ctx, (int16_t)(pn->x + 8), (int16_t)(pn->y + 8), false);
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
        } else if (!strcmp(argv[i], "--drop") && i + 1 < argc) {
            on_pc_drop_file(argv[++i], NULL);
        } else if (!strcmp(argv[i], "--ai-prompt") && i + 1 < argc) {
            switch_tab(7u);
            ai_submit_prompt(argv[++i]);
        } else if (!strcmp(argv[i], "--wheel") && i + 1 < argc) {
            dy = atoi(argv[++i]);
            GuiIdx wt = egui_is_visible(&g_ctx, g_panel_ai)
                            ? g_ai_docview
                            : (egui_is_visible(&g_ctx, g_list_card) ? g_list_card : g_vlist);
            const GuiNode *ln = &g_ctx.nodes[wt];
            egui_input_wheel(&g_ctx, (int16_t)(ln->x + 20), (int16_t)(ln->y + 20), 0, (int16_t)dy);
        } else if ((!strcmp(argv[i], "--size") || !strcmp(argv[i], "--dump")) && i + 1 < argc) {
            i++;
            continue;
        } else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
            const char *k = argv[++i];
            if (!strcmp(k, "tab"))
                egui_input_key(&g_ctx, EGUI_KEY_TAB, true);
            else if (!strcmp(k, "shift-tab"))
                egui_input_key(&g_ctx, EGUI_KEY_SHIFT_TAB, true);
            else if (!strcmp(k, "enter"))
                egui_input_key(&g_ctx, EGUI_KEY_ENTER, true);
            else if (!strcmp(k, "up"))
                egui_input_key(&g_ctx, EGUI_KEY_UP, true);
            else if (!strcmp(k, "down"))
                egui_input_key(&g_ctx, EGUI_KEY_DOWN, true);
            else if (!strcmp(k, "escape"))
                egui_input_key(&g_ctx, EGUI_KEY_ESCAPE, true);
            else if (!strcmp(k, "backspace"))
                egui_input_key(&g_ctx, EGUI_KEY_BACKSPACE, true);
            else if (!strcmp(k, "select-all"))
                egui_input_key(&g_ctx, EGUI_KEY_SELECT_ALL, true);
            else if (!strcmp(k, "page-down"))
                egui_input_key(&g_ctx, EGUI_KEY_PAGE_DOWN, true);
            else if (!strcmp(k, "page-up"))
                egui_input_key(&g_ctx, EGUI_KEY_PAGE_UP, true);
            else if (!strcmp(k, "cmd-palette"))
                egui_input_key_mod(&g_ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
        }
        (void)ai_drain_worker_events();
        egui_render_frame(&g_ctx, pc_tile_bufs());
    }
    pc_dump_ppm(dump);
}

int main(int argc, char **argv)
{
    PcPortConfig cfg = {
        .title = "eGUI Desktop · 42-Widget 原生工作台",
        .width = 1080,
        .height = 720,
        .min_width = 600,
        .min_height = 440,
        .headless = 0,
        .on_toggle_theme = pc_toggle_theme_cb,
    };
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        int w = 0, h = 0;
        if (!strcmp(argv[i], "--headless"))
            cfg.headless = 1;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc &&
                 sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
            if (w < 1) w = 1;
            if (w > 32767) w = 32767;
            if (h < 1) h = 1;
            if (h > 32767) h = 32767;
            cfg.width = w;
            cfg.height = h;
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
            dump = argv[++i];
        }
    }
    if (cfg.headless && !dump) dump = "egui_pc_frame.ppm";
    if (pc_init(&cfg) != 0) return 1;
    if (!pc_worker_init(&g_ai_worker, on_worker_wake, NULL, cfg.headless ? 0u : 20u)) {
        pc_shutdown();
        return 1;
    }

    build_desktop_ui();

    if (cfg.headless) {
        run_headless_script(argc, argv, dump);
    } else {
        int redraw = 1;
        for (;;) {
            if (!pc_poll(&g_ctx, &redraw, 100)) break;
            if (ai_drain_worker_events()) redraw = 1;
            if (redraw || g_ctx.has_dirty) {
                egui_render_frame(&g_ctx, pc_tile_bufs());
                pc_present();
                redraw = 0;
            }
        }
    }

    pc_worker_shutdown(&g_ai_worker);
    if (g_ft) egui_ft_destroy(g_ft);
    pc_shutdown();
    return 0;
}
