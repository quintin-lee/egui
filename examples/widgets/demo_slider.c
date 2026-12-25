/* demo_slider.c - TAG_SLIDER single-thumb and dual-thumb range sliders. */
#include "demo_common.h"

static GuiIdx g_s1_lbl = EGUI_NULL_IDX;
static GuiIdx g_s2_lbl = EGUI_NULL_IDX;
static DemoText g_t1, g_t2;

static void on_single_change(GuiIdx n, int16_t val, void *u)
{
    (void)n;
    (void)u;
    demo_set_text_fmt(g_s1_lbl, &g_t1, "Volume: %d%%", (int)val);
    demo_status("Single slider: %d%%", (int)val);
}

static void on_dual_change(GuiIdx n, int16_t low, int16_t high, void *u)
{
    (void)n;
    (void)u;
    demo_set_text_fmt(g_s2_lbl, &g_t2, "Range: %d .. %d", (int)low, (int)high);
    demo_status("Dual range: [%d, %d]", (int)low, (int)high);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);

    g_s1_lbl = demo_label(card, 0, "Volume: 60%");
    GuiIdx s1 = demo_node(card, TAG_SLIDER, 0);
    egui_set_size(&g_ctx, s1, 290, 24);
    egui_set_range(&g_ctx, s1, 0, 100, 60, 5);
    egui_set_on_value_change(&g_ctx, s1, on_single_change);

    g_s2_lbl = demo_label(card, 0, "Range: 25 .. 75");
    GuiIdx s2 = demo_node(card, TAG_SLIDER, 0);
    egui_set_size(&g_ctx, s2, 290, 24);
    egui_set_range(&g_ctx, s2, 0, 100, 25, 5);
    egui_slider_set_dual(&g_ctx, s2, 25, 75);
    egui_slider_set_on_range_change(&g_ctx, s2, on_dual_change);

    demo_label(card, CLS_DIM, "Drag thumbs or use Left/Right keys");
    demo_status("Single & dual-thumb sliders");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Slider (TAG_SLIDER)", build_demo, NULL);
}
