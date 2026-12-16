/* demo_divider.c - TAG_DIVIDER horizontal and vertical separators. */
#include "demo_common.h"

static void on_tool(GuiIdx n, void *u)
{
    (void)u;
    demo_status("Toolbar: %s", g_ctx.nodes[n].text ? g_ctx.nodes[n].text : "");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, 0, "Section One");
    demo_label(card, CLS_DIM, "Separated horizontally below");

    GuiIdx hdiv = demo_node(card, TAG_DIVIDER, 0);
    egui_set_size(&g_ctx, hdiv, 290, 1);

    demo_label(card, 0, "Toolbar with vertical dividers:");
    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW);
    egui_set_size(&g_ctx, row, 290, 32);

    GuiIdx b1 = demo_btn(row, CLS_GROW, "Cut", on_tool);
    egui_set_size(&g_ctx, b1, 70, 26);
    GuiIdx v1 = demo_node(row, TAG_DIVIDER, 0);
    egui_set_size(&g_ctx, v1, 1, 20);
    GuiIdx b2 = demo_btn(row, CLS_GROW, "Copy", on_tool);
    egui_set_size(&g_ctx, b2, 70, 26);
    GuiIdx v2 = demo_node(row, TAG_DIVIDER, 0);
    egui_set_size(&g_ctx, v2, 1, 20);
    GuiIdx b3 = demo_btn(row, CLS_GROW, "Paste", on_tool);
    egui_set_size(&g_ctx, b3, 70, 26);

    demo_status("Horizontal & vertical dividers");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Divider (TAG_DIVIDER)", build_demo, NULL);
}
