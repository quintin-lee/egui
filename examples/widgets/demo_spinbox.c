/* demo_spinbox.c - TAG_SPINBOX stepped numeric +/- controls. */
#include "demo_common.h"

static GuiIdx g_sp1 = EGUI_NULL_IDX;
static GuiIdx g_sp2 = EGUI_NULL_IDX;

static void on_spin_change(GuiIdx n, int16_t val, void *u)
{
    (void)n; (void)u;
    (void)val;
    demo_status("Speed:%d  Temp:%dC",
                (int)egui_get_value(&g_ctx, g_sp1),
                (int)egui_get_value(&g_ctx, g_sp2));
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);

    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW);
    demo_label(r1, CLS_GROW, "PWM Duty (0..100):");
    g_sp1 = demo_node(r1, TAG_SPINBOX, 0);
    egui_set_size(&g_ctx, g_sp1, 116, 28);
    egui_set_range(&g_ctx, g_sp1, 0, 100, 50, 5);
    egui_set_on_value_change(&g_ctx, g_sp1, on_spin_change);

    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW);
    demo_label(r2, CLS_GROW, "Target Temp (-20..50):");
    g_sp2 = demo_node(r2, TAG_SPINBOX, 0);
    egui_set_size(&g_ctx, g_sp2, 116, 28);
    egui_set_range(&g_ctx, g_sp2, -20, 50, 24, 1);
    egui_set_on_value_change(&g_ctx, g_sp2, on_spin_change);

    demo_label(card, CLS_DIM, "Click - / + buttons or use Up/Down keys");
    demo_status("Speed:50  Temp:24C");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "SpinBox (TAG_SPINBOX)", build_demo, NULL);
}
