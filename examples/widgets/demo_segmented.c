/* demo_segmented.c - TAG_SEGMENTED mutually exclusive pill selector. */
#include "demo_common.h"

static GuiIdx g_sum_lbl = EGUI_NULL_IDX;
static const char *const k_periods[4] = {"Day", "Week", "Month", "Year"};
static const char *const k_summary[4] = {
    "Today: 428 events (avg 18/hr)",
    "This Week: 2,940 events (+12%)",
    "This Month: 12,480 events",
    "This Year: 148,200 events",
};

static void on_seg_change(GuiIdx n, uint16_t idx, void *u)
{
    (void)n;
    (void)u;
    if (idx < 4u) {
        egui_set_text(&g_ctx, g_sum_lbl, k_summary[idx]);
        demo_status("Range: %s", k_periods[idx]);
    }
}

static void build_demo(GuiIdx body)
{
    GuiIdx seg = demo_node(body, TAG_SEGMENTED, 0);
    egui_set_size(&g_ctx, seg, 308, 28);
    egui_segmented_set_options(&g_ctx, seg, k_periods, 4, 1);
    egui_segmented_set_on_change(&g_ctx, seg, on_seg_change);

    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Selected Summary");
    g_sum_lbl = demo_label(card, 0, k_summary[1]);
    demo_status("Range: Week");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Segmented (TAG_SEGMENTED)", build_demo, NULL);
}
