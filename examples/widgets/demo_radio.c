/* demo_radio.c - TAG_RADIO mutually exclusive radio group. */
#include "demo_common.h"

static void on_radio_click(GuiIdx n, void *u)
{
    (void)u;
    demo_status("Selected mode: %s", g_ctx.nodes[n].text ? g_ctx.nodes[n].text : "");
}

static void build_demo(GuiIdx body)
{
    static const char *const k_modes[4] = {
        "Low Power (16 MHz)",
        "Balanced (48 MHz)",
        "High Perf (120 MHz)",
        "Turbo (240 MHz)",
    };
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "CPU Clock Profile:");

    for (int i = 0; i < 4; i++) {
        GuiIdx r = demo_node(card, TAG_RADIO, 0);
        egui_set_text(&g_ctx, r, k_modes[i]);
        egui_set_on_click(&g_ctx, r, on_radio_click);
        if (i == 1) egui_set_state(&g_ctx, r, ST_CHECKED, true);
    }
    demo_status("Selected mode: Balanced (48 MHz)");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Radio (TAG_RADIO)", build_demo, NULL);
}
