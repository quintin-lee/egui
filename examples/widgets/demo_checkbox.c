/* demo_checkbox.c - TAG_CHECKBOX interactive and disabled states. */
#include "demo_common.h"

static GuiIdx g_cbs[4];

static void update_cb_status(void)
{
    int cnt = 0;
    for (int i = 0; i < 4; i++) {
        if (g_ctx.nodes[g_cbs[i]].state & ST_CHECKED) cnt++;
    }
    demo_status("Checked: %d / 4", cnt);
}

static void on_cb_click(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    update_cb_status();
}

static void build_demo(GuiIdx body)
{
    static const char *const k_labels[4] = {
        "Enable UART log",
        "Auto-reconnect Wi-Fi",
        "Low-power sleep",
        "Locked option (disabled)",
    };
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Preferences:");

    for (int i = 0; i < 4; i++) {
        g_cbs[i] = demo_node(card, TAG_CHECKBOX, 0);
        egui_set_text(&g_ctx, g_cbs[i], k_labels[i]);
        egui_set_on_click(&g_ctx, g_cbs[i], on_cb_click);
    }
    egui_set_state(&g_ctx, g_cbs[0], ST_CHECKED, true);
    egui_set_state(&g_ctx, g_cbs[3], ST_CHECKED | ST_DISABLED, true);
    update_cb_status();
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Checkbox (TAG_CHECKBOX)", build_demo, NULL);
}
