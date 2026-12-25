/* demo_chart.c - TAG_CHART multi-series Line/Bar/Area chart with legend & X labels. */
#include "demo_common.h"

static GuiIdx g_chart = EGUI_NULL_IDX;
static const int16_t k_cpu[6] = {18, 42, 30, 68, 54, 74};
static const int16_t k_mem[6] = {24, 28, 34, 38, 42, 46};
static const char *const k_ticks[6] = {"0s", "2s", "4s", "6s", "8s", "10s"};

static void set_chart_mode(GuiChartType t, const char *name)
{
    egui_chart_set_type(&g_ctx, g_chart, t);
    demo_status("Chart mode: %s", name);
}

static void on_line(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    set_chart_mode(EGUI_CHART_LINE, "Line");
}
static void on_bar(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    set_chart_mode(EGUI_CHART_BAR, "Bar");
}
static void on_area(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    set_chart_mode(EGUI_CHART_AREA, "Area");
}

static void build_demo(GuiIdx body)
{
    g_chart = demo_node(body, TAG_CHART, CLS_GROW);
    egui_chart_configure(&g_ctx, g_chart, EGUI_CHART_LINE, 0, 80,
                         EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_SHOW_POINTS |
                             EGUI_CHART_SHOW_LEGEND);
    egui_chart_set_series(&g_ctx, g_chart, 0, k_cpu, 6, EGUI_COL_RGB(0x25, 0x63, 0xEB));
    egui_chart_set_series_name(&g_ctx, g_chart, 0, "CPU");
    egui_chart_set_series(&g_ctx, g_chart, 1, k_mem, 6, EGUI_COL_RGB(0x10, 0xB9, 0x81));
    egui_chart_set_series_name(&g_ctx, g_chart, 1, "RAM");
    egui_chart_set_x_labels(&g_ctx, g_chart, k_ticks, 6);

    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(row, CLS_PRIMARY | CLS_GROW, "Line", on_line);
    egui_set_size(&g_ctx, b1, 90, 26);
    GuiIdx b2 = demo_btn(row, CLS_GROW, "Bar", on_bar);
    egui_set_size(&g_ctx, b2, 90, 26);
    GuiIdx b3 = demo_btn(row, CLS_GROW, "Area", on_area);
    egui_set_size(&g_ctx, b3, 90, 26);
    demo_status("Chart mode: Line");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Chart (TAG_CHART)", build_demo, NULL);
}
