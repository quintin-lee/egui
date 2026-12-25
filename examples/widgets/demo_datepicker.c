/* demo_datepicker.c - TAG_DATEPICKER interactive calendar date selector. */
#include "demo_common.h"

static void on_date_change(GuiIdx n, int16_t year, uint8_t month, uint8_t day, void *u)
{
    (void)n;
    (void)u;
    demo_status("Picked date: %04d-%02u-%02u", (int)year, (unsigned)month, (unsigned)day);
}

static void build_demo(GuiIdx body)
{
    GuiIdx wrap = demo_node(body, TAG_BOX, CLS_CENTER | CLS_GROW);
    GuiIdx dp = demo_node(wrap, TAG_DATEPICKER, 0);
    egui_set_size(&g_ctx, dp, 210, 174);
    egui_datepicker_configure(&g_ctx, dp, 2026, 12, 16);
    egui_datepicker_set_on_change(&g_ctx, dp, on_date_change);
    demo_status("Picked date: 2026-12-16");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "DatePicker (TAG_DATEPICKER)", build_demo, NULL);
}
