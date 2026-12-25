/* demo_splitter.c - TAG_SPLITTER draggable two-pane splitter container. */
#include "demo_common.h"

static GuiIdx g_split = EGUI_NULL_IDX;

static void on_split_change(GuiIdx n, int16_t ratio, void *u)
{
    (void)n;
    (void)u;
    demo_status("Split ratio: %d.%d%%", (int)(ratio / 10), (int)(ratio % 10));
}

static void on_reset_split(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_splitter_reset(&g_ctx, g_split);
    demo_status("Reset split ratio to 50.0%%");
}

static void build_demo(GuiIdx body)
{
    g_split = demo_node(body, TAG_SPLITTER, CLS_GROW);
    egui_splitter_configure(&g_ctx, g_split, EGUI_SPLIT_HORIZONTAL, 450);
    egui_splitter_set_min_sizes(&g_ctx, g_split, 60, 60);
    egui_splitter_set_on_change(&g_ctx, g_split, on_split_change);

    GuiIdx left = demo_node(g_split, TAG_BOX, CLS_CARD | CLS_CENTER);
    demo_label(left, 0, "Pane A");
    demo_label(left, CLS_DIM, "Drag sash ->");

    GuiIdx right = demo_node(g_split, TAG_BOX, CLS_CARD | CLS_ACCENT | CLS_CENTER);
    demo_label(right, 0, "Pane B");
    demo_label(right, CLS_DIM, "<- Drag sash");

    GuiIdx btn = demo_btn(body, CLS_PRIMARY, "Reset 50/50", on_reset_split);
    egui_set_size(&g_ctx, btn, 120, 26);
    demo_status("Split ratio: 45.0%%");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Splitter (TAG_SPLITTER)", build_demo, NULL);
}
