/* demo_accordion.c - TAG_ACCORDION collapsible section panels. */
#include "demo_common.h"

static GuiIdx g_acc = EGUI_NULL_IDX;
static GuiIdx g_mode_btn = EGUI_NULL_IDX;
static const char *const k_sec_titles[3] = {"Network", "Display", "Power"};

static void on_acc_toggle(GuiIdx n, uint16_t idx, bool expanded, void *u)
{
    (void)n;
    (void)u;
    demo_status("%s: %s", k_sec_titles[idx], expanded ? "OPEN" : "CLOSED");
}

static void on_toggle_multi(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    uint8_t f = egui_accordion_get_flags(&g_ctx, g_acc);
    bool multi = (f & EGUI_ACCORDION_MULTI) != 0u;
    egui_accordion_set_flags(&g_ctx, g_acc, multi ? 0u : EGUI_ACCORDION_MULTI);
    egui_set_text(&g_ctx, g_mode_btn, multi ? "Mode: Single" : "Mode: Multi");
    demo_status("Accordion mode: %s", multi ? "Single" : "Multi");
}

static void build_demo(GuiIdx body)
{
    g_acc = demo_node(body, TAG_ACCORDION, CLS_GROW);

    GuiIdx p0 = demo_node(g_acc, TAG_BOX, CLS_COL);
    demo_label(p0, CLS_DIM, "IP: 192.168.1.42  RSSI: -54 dBm");

    GuiIdx p1 = demo_node(g_acc, TAG_BOX, CLS_COL);
    demo_label(p1, CLS_DIM, "320x240 RGB565, 24px tiles");

    GuiIdx p2 = demo_node(g_acc, TAG_BOX, CLS_COL);
    demo_label(p2, CLS_DIM, "Battery: 86%  3.95 V");

    static GuiIdx panels[3];
    panels[0] = p0;
    panels[1] = p1;
    panels[2] = p2;
    egui_accordion_set_sections(&g_ctx, g_acc, k_sec_titles, panels, 3);
    egui_accordion_set_header_height(&g_ctx, g_acc, 24);
    egui_accordion_set_on_toggle(&g_ctx, g_acc, on_acc_toggle);

    g_mode_btn = demo_btn(body, CLS_PRIMARY, "Mode: Single", on_toggle_multi);
    egui_set_size(&g_ctx, g_mode_btn, 130, 26);
    demo_status("Network: OPEN");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Accordion (TAG_ACCORDION)", build_demo, NULL);
}
