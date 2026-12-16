/* demo_spinner.c - TAG_SPINNER animated loading indicators driven by egui_tick. */
#include "demo_common.h"

static GuiIdx g_sp_mid = EGUI_NULL_IDX;
static bool g_busy = true;

static void on_toggle_busy(GuiIdx n, void *u)
{
    (void)u;
    g_busy = !g_busy;
    egui_set_visible(&g_ctx, g_sp_mid, g_busy);
    egui_set_text(&g_ctx, n, g_busy ? "Stop Task" : "Start Task");
    demo_status("Worker: %s", g_busy ? "busy" : "idle");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Animated spinners via egui_tick():");

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW | CLS_CENTER);
    GuiIdx s1 = demo_node(row, TAG_SPINNER, 0);
    egui_set_size(&g_ctx, s1, 20, 20);

    g_sp_mid = demo_node(row, TAG_SPINNER, CLS_PRIMARY);
    egui_set_size(&g_ctx, g_sp_mid, 32, 32);

    GuiIdx s3 = demo_node(row, TAG_SPINNER, CLS_DANGER);
    egui_set_size(&g_ctx, s3, 44, 44);

    GuiIdx btn = demo_btn(card, CLS_PRIMARY, "Stop Task", on_toggle_busy);
    egui_set_size(&g_ctx, btn, 120, 28);
    demo_status("Worker: busy");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Spinner (TAG_SPINNER)", build_demo, NULL);
}
