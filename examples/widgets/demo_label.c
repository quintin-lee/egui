/* demo_label.c - TAG_LABEL alignment, wrapping, and dynamic text updates. */
#include "demo_common.h"

static GuiIdx g_dyn_lbl = EGUI_NULL_IDX;
static DemoText g_dyn_slot;
static int g_count = 0;

static void on_inc(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_count++;
    demo_set_text_fmt(g_dyn_lbl, &g_dyn_slot, "Dynamic count: %d", g_count);
    demo_status("Updated label (%d)", g_count);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, 0, "Left-aligned default label");
    demo_label(card, CLS_CENTER, "Centered label");
    demo_label(card, CLS_DIM, "Muted dim secondary label");

    GuiIdx wrap = demo_label(card, CLS_WRAP,
                             "Wrapped multi-line label text automatically flows across lines "
                             "inside a constrained MCU box.");
    egui_set_size(&g_ctx, wrap, 290, 44);

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW);
    g_dyn_lbl = demo_label(row, CLS_GROW, "Dynamic count: 0");
    GuiIdx btn = demo_btn(row, CLS_PRIMARY, "+1", on_inc);
    egui_set_size(&g_ctx, btn, 48, 26);
    demo_status("TAG_LABEL alignment & wrap");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Label (TAG_LABEL)", build_demo, NULL);
}
