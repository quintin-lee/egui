/* demo_gauge.c - TAG_GAUGE instrument dial with colored zones and animated needle. */
#include "demo_common.h"

static GuiIdx g_gauge = EGUI_NULL_IDX;

static void anim_to(int16_t val)
{
    egui_gauge_animate_to(&g_ctx, g_gauge, val, 320u, EGUI_EASE_OUT_QUAD);
    demo_status("Target speed: %d km/h", (int)val);
}

static void on_idle(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    anim_to(18);
}
static void on_cruise(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    anim_to(68);
}
static void on_max(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    anim_to(112);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    g_gauge = demo_node(card, TAG_GAUGE, 0);
    egui_set_size(&g_ctx, g_gauge, 130, 126);
    egui_gauge_configure(&g_ctx, g_gauge, 0, 120, 68);
    egui_gauge_set_unit(&g_ctx, g_gauge, "km/h");
    egui_gauge_set_zone(&g_ctx, g_gauge, 0, 0, 50, EGUI_COL_RGB(0x16, 0xA3, 0x4A));
    egui_gauge_set_zone(&g_ctx, g_gauge, 1, 50, 90, EGUI_COL_RGB(0xF5, 0x9E, 0x0B));
    egui_gauge_set_zone(&g_ctx, g_gauge, 2, 90, 120, EGUI_COL_RGB(0xEF, 0x44, 0x44));

    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(row, CLS_GROW, "Idle (18)", on_idle);
    egui_set_size(&g_ctx, b1, 90, 26);
    GuiIdx b2 = demo_btn(row, CLS_PRIMARY | CLS_GROW, "Cruise (68)", on_cruise);
    egui_set_size(&g_ctx, b2, 90, 26);
    GuiIdx b3 = demo_btn(row, CLS_DANGER | CLS_GROW, "Max (112)", on_max);
    egui_set_size(&g_ctx, b3, 90, 26);
    demo_status("Speed: 68 km/h");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Gauge (TAG_GAUGE)", build_demo, NULL);
}
