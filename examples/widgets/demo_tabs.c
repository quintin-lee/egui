/* demo_tabs.c - TAG_TABS tab strip bound to 3 content panels. */
#include "demo_common.h"

static const char *const k_tab_labels[3] = {"Overview", "Sensors", "Logs"};

static void on_tab_change(GuiIdx n, uint16_t idx, void *u)
{
    (void)n;
    (void)u;
    demo_status("Active tab: %s (#%u)", k_tab_labels[idx], (unsigned)idx);
}

static void build_demo(GuiIdx body)
{
    GuiIdx tabs = demo_node(body, TAG_TABS, 0);
    egui_set_size(&g_ctx, tabs, 308, 28);
    egui_tabs_set_items(&g_ctx, tabs, k_tab_labels, 3, 0);
    egui_tabs_set_on_change(&g_ctx, tabs, on_tab_change);

    GuiIdx p0 = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(p0, 0, "System Overview");
    demo_label(p0, CLS_DIM, "MCU: Cortex-M4  168 MHz");
    demo_label(p0, CLS_DIM, "RAM used: static pool only");

    GuiIdx p1 = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(p1, 0, "Live Sensors");
    demo_label(p1, CLS_DIM, "Temp: 24.5 C   Humidity: 48%");
    demo_label(p1, CLS_DIM, "Bus Voltage: 3.31 V");

    GuiIdx p2 = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(p2, 0, "Event Logs");
    demo_label(p2, CLS_DIM, "[00:01] Boot OK");
    demo_label(p2, CLS_DIM, "[00:02] Display ready");

    static GuiIdx panels[3];
    panels[0] = p0;
    panels[1] = p1;
    panels[2] = p2;
    egui_tabs_set_panels(&g_ctx, tabs, panels, 3);
    demo_status("Active tab: Overview (#0)");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Tabs (TAG_TABS)", build_demo, NULL);
}
