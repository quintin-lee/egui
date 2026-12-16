/* demo_btn.c - TAG_BTN variants (default, primary, danger, disabled). */
#include "demo_common.h"

static int g_clicks = 0;

static void on_btn_click(GuiIdx n, void *u)
{
    (void)u;
    g_clicks++;
    const char *lbl = g_ctx.nodes[n].text ? g_ctx.nodes[n].text : "Btn";
    demo_status("Clicked '%s' (%d)", lbl, g_clicks);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Button variants & states:");

    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(r1, CLS_GROW, "Default", on_btn_click);
    egui_set_size(&g_ctx, b1, 130, 32);
    GuiIdx b2 = demo_btn(r1, CLS_PRIMARY | CLS_GROW, "Primary", on_btn_click);
    egui_set_size(&g_ctx, b2, 130, 32);

    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx b3 = demo_btn(r2, CLS_DANGER | CLS_GROW, "Danger", on_btn_click);
    egui_set_size(&g_ctx, b3, 130, 32);
    GuiIdx b4 = demo_btn(r2, CLS_GROW, "Disabled", on_btn_click);
    egui_set_size(&g_ctx, b4, 130, 32);
    egui_set_state(&g_ctx, b4, ST_DISABLED, true);

    GuiIdx b5 = demo_btn(card, CLS_PRIMARY | CLS_PILL, "Pill Action", on_btn_click);
    egui_set_size(&g_ctx, b5, 160, 30);
    demo_status("Tap any enabled button");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Button (TAG_BTN)", build_demo, NULL);
}
