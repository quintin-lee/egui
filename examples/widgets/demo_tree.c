/* demo_tree.c - TAG_TREE virtualized hierarchical tree with badges. */
#include "demo_common.h"

static GuiTreeItem g_items[8] = {
    { "MCU Board",   0, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, "OK",   EGUI_COL_RGB(0x16, 0xA3, 0x4A) },
    { "Core",        1, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, NULL,   0 },
    { "SysTick",     2, 0,                                           "1ms",  EGUI_COL_RGB(0x25, 0x63, 0xEB) },
    { "DMA2D",       2, 0,                                           "IDLE", EGUI_COL_RGB(0x64, 0x74, 0x8B) },
    { "Peripherals", 1, EGUI_TREE_HAS_CHILDREN,                      "3",    EGUI_COL_RGB(0x0E, 0xA5, 0xE9) },
    { "SPI1 Flash",  2, 0,                                           NULL,   0 },
    { "I2C1 Sensor", 2, 0,                                           NULL,   0 },
    { "UART1 Debug", 2, EGUI_TREE_DISABLED,                          "OFF",  EGUI_COL_RGB(0xDC, 0x26, 0x26) },
};

static void on_tree_sel(GuiIdx n, uint16_t idx, void *u)
{
    (void)n; (void)u;
    if (idx < 8u) demo_status("Selected: %s", g_items[idx].label);
}

static void on_tree_toggle(GuiIdx n, uint16_t idx, bool expanded, void *u)
{
    (void)n; (void)u;
    if (idx < 8u) demo_status("%s: %s", g_items[idx].label, expanded ? "expanded" : "collapsed");
}

static void build_demo(GuiIdx body)
{
    GuiIdx tree = demo_node(body, TAG_TREE, CLS_GROW);
    egui_tree_set_items(&g_ctx, tree, g_items, 8);
    egui_tree_set_row_height(&g_ctx, tree, 22);
    egui_tree_set_indent(&g_ctx, tree, 14);
    egui_tree_set_callbacks(&g_ctx, tree, on_tree_sel, on_tree_toggle, NULL);
    egui_tree_set_selected(&g_ctx, tree, 0);
    demo_status("Visible items: %u", (unsigned)egui_tree_visible_count(&g_ctx, tree));
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Tree (TAG_TREE)", build_demo, NULL);
}
