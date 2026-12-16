/* demo_tooltip.c - Hover tooltip overlay registration (egui_set_tooltip). */
#include "demo_common.h"

static void on_tip_btn(GuiIdx n, void *u)
{
    (void)u;
    demo_status("Tooltip text: %s", egui_get_tooltip(&g_ctx, n));
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Hover pointer >=400ms to show tooltip:");

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW | CLS_CENTER);
    GuiIdx b1 = demo_btn(row, CLS_PRIMARY, "Build", on_tip_btn);
    egui_set_size(&g_ctx, b1, 82, 28);
    egui_set_tooltip(&g_ctx, b1, "Compile MCU target (Ctrl+B)");

    GuiIdx b2 = demo_btn(row, 0, "Flash", on_tip_btn);
    egui_set_size(&g_ctx, b2, 82, 28);
    egui_set_tooltip(&g_ctx, b2, "Upload ELF over SWD");

    GuiIdx b3 = demo_btn(row, CLS_DANGER, "Erase", on_tip_btn);
    egui_set_size(&g_ctx, b3, 82, 28);
    egui_set_tooltip(&g_ctx, b3, "Mass erase user flash");

    demo_status("Hover any button to trigger tooltip");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Tooltip Overlay", build_demo, NULL);
}
