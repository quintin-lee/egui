/* demo_list.c - TAG_LIST virtualized multi-column sortable table. */
#include "demo_common.h"

static const char *const k_headers[3] = { "ID", "Sensor", "Value" };
static const uint16_t k_widths[3] = { 50, 150, 100 };
static bool g_desc = false;

static void get_list_cell(GuiIdx node, uint32_t row, uint8_t col,
                          char *buf, uint16_t cap, void *u)
{
    (void)node; (void)u;
    static const char *const k_names[4] = { "Temp", "Humid", "Press", "Volt" };
    uint32_t r = g_desc ? (19u - row) : row;
    if (col == 0u) snprintf(buf, cap, "#%02u", (unsigned)(r + 1u));
    else if (col == 1u) snprintf(buf, cap, "%s_%u", k_names[r % 4u], (unsigned)(r / 4u + 1u));
    else snprintf(buf, cap, "%u.%u", (unsigned)(20u + (r * 3u) % 60u), (unsigned)(r % 10u));
}

static void on_row_sel(GuiIdx n, uint32_t row, void *u)
{
    (void)u;
    egui_list_set_selected(&g_ctx, n, (int32_t)row);
    demo_status("Selected row #%u", (unsigned)(row + 1u));
}

static void on_hdr_click(GuiIdx n, uint8_t col, void *u)
{
    (void)u;
    g_desc = !g_desc;
    egui_list_set_sort(&g_ctx, n, (int8_t)col, g_desc ? EGUI_SORT_DESC : EGUI_SORT_ASC);
    demo_status("Sorted col %u (%s)", (unsigned)col, g_desc ? "DESC" : "ASC");
}

static void build_demo(GuiIdx body)
{
    GuiIdx list = demo_node(body, TAG_LIST, CLS_GROW);
    egui_list_configure(&g_ctx, list, 20, 22, get_list_cell);
    egui_list_set_columns(&g_ctx, list, 3, k_headers, k_widths, 22);
    egui_list_set_callbacks(&g_ctx, list, on_row_sel, NULL);
    egui_list_set_on_header_click(&g_ctx, list, on_hdr_click);
    egui_list_set_selected(&g_ctx, list, 0);
    demo_status("20 virtual rows; click headers to sort");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "List (TAG_LIST)", build_demo, NULL);
}
