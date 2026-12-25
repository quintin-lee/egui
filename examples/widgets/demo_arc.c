/* demo_arc.c - TAG_ARC interactive circular dial knob. */
#include "demo_common.h"

static GuiIdx g_arc = EGUI_NULL_IDX;

static void on_arc_change(GuiIdx n, int16_t val, void *u)
{
    (void)n;
    (void)u;
    demo_status("Arc value: %d / 100", (int)val);
}

static void on_arc_dec(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    int16_t v = egui_arc_get_value(&g_ctx, g_arc);
    egui_arc_set_value(&g_ctx, g_arc, (int16_t)(v - 10));
    demo_status("Arc value: %d / 100", (int)egui_arc_get_value(&g_ctx, g_arc));
}

static void on_arc_inc(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    int16_t v = egui_arc_get_value(&g_ctx, g_arc);
    egui_arc_set_value(&g_ctx, g_arc, (int16_t)(v + 10));
    demo_status("Arc value: %d / 100", (int)egui_arc_get_value(&g_ctx, g_arc));
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);

    g_arc = demo_node(card, TAG_ARC, 0);
    egui_set_size(&g_ctx, g_arc, 96, 96);
    egui_arc_configure(&g_ctx, g_arc, 0, 100, 65, 5);
    egui_arc_set_flags(&g_ctx, g_arc, EGUI_ARC_SHOW_VALUE);
    egui_arc_set_on_change(&g_ctx, g_arc, on_arc_change);

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW | CLS_CENTER);
    GuiIdx bd = demo_btn(row, 0, "-10", on_arc_dec);
    egui_set_size(&g_ctx, bd, 70, 26);
    GuiIdx bi = demo_btn(row, CLS_PRIMARY, "+10", on_arc_inc);
    egui_set_size(&g_ctx, bi, 70, 26);
    demo_status("Arc value: 65 / 100");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Arc (TAG_ARC)", build_demo, NULL);
}
