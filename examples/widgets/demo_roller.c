/* demo_roller.c - TAG_ROLLER touch-friendly infinite wheel pickers. */
#include "demo_common.h"

static GuiIdx g_r_hr = EGUI_NULL_IDX;
static GuiIdx g_r_min = EGUI_NULL_IDX;

static const char *const k_hours[12] = {
    "00", "01", "02", "03", "04", "05", "06", "07", "08", "09", "10", "11",
};
static const char *const k_mins[12] = {
    "00", "05", "10", "15", "20", "25", "30", "35", "40", "45", "50", "55",
};

static void on_roller_change(GuiIdx n, uint16_t idx, void *u)
{
    (void)n;
    (void)idx;
    (void)u;
    uint16_t h = egui_roller_get_selected(&g_ctx, g_r_hr);
    uint16_t m = egui_roller_get_selected(&g_ctx, g_r_min);
    demo_status("Alarm time: %s:%s", k_hours[h % 12u], k_mins[m % 12u]);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Drag wheels or tap rows:");

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW | CLS_CENTER);
    g_r_hr = demo_node(row, TAG_ROLLER, 0);
    egui_set_size(&g_ctx, g_r_hr, 80, 110);
    egui_roller_set_options(&g_ctx, g_r_hr, k_hours, 12, 8);
    egui_roller_set_flags(&g_ctx, g_r_hr, EGUI_ROLLER_INFINITE);
    egui_roller_set_visible_rows(&g_ctx, g_r_hr, 5);
    egui_roller_set_on_change(&g_ctx, g_r_hr, on_roller_change);

    demo_label(row, 0, ":");

    g_r_min = demo_node(row, TAG_ROLLER, 0);
    egui_set_size(&g_ctx, g_r_min, 80, 110);
    egui_roller_set_options(&g_ctx, g_r_min, k_mins, 12, 6);
    egui_roller_set_flags(&g_ctx, g_r_min, EGUI_ROLLER_INFINITE);
    egui_roller_set_visible_rows(&g_ctx, g_r_min, 5);
    egui_roller_set_on_change(&g_ctx, g_r_min, on_roller_change);

    demo_status("Alarm time: 08:30");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Roller (TAG_ROLLER)", build_demo, NULL);
}
