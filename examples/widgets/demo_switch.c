/* demo_switch.c - TAG_SWITCH toggle rows with live state summary. */
#include "demo_common.h"

static GuiIdx g_sw[3];

static void update_sw_status(void)
{
    demo_status("Wi-Fi:%s  BT:%s  Audio:%s",
                (g_ctx.nodes[g_sw[0]].state & ST_CHECKED) ? "ON" : "OFF",
                (g_ctx.nodes[g_sw[1]].state & ST_CHECKED) ? "ON" : "OFF",
                (g_ctx.nodes[g_sw[2]].state & ST_CHECKED) ? "ON" : "OFF");
}

static void on_sw_click(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    update_sw_status();
}

static void build_demo(GuiIdx body)
{
    static const char *const k_names[3] = {"Wi-Fi Radio", "Bluetooth LE", "Buzzer Sound"};
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    for (int i = 0; i < 3; i++) {
        GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW);
        demo_label(row, CLS_GROW, k_names[i]);
        g_sw[i] = demo_node(row, TAG_SWITCH, 0);
        egui_set_on_click(&g_ctx, g_sw[i], on_sw_click);
    }
    egui_set_state(&g_ctx, g_sw[0], ST_CHECKED, true);
    egui_set_state(&g_ctx, g_sw[2], ST_CHECKED, true);
    update_sw_status();
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Switch (TAG_SWITCH)", build_demo, NULL);
}
