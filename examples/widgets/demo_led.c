/* demo_led.c - TAG_LED solid, dimmed, and blinking status indicators. */
#include "demo_common.h"

static GuiIdx g_led_power = EGUI_NULL_IDX;
static GuiIdx g_led_warn = EGUI_NULL_IDX;
static GuiIdx g_led_err = EGUI_NULL_IDX;

static void on_toggle_power(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    bool on = !egui_led_is_on(&g_ctx, g_led_power);
    egui_led_set_on(&g_ctx, g_led_power, on);
    demo_status("Power LED: %s", on ? "ON" : "OFF");
}

static void on_toggle_blink(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    static bool fast = false;
    fast = !fast;
    egui_led_set_blink(&g_ctx, g_led_err, fast ? 250u : 600u);
    demo_status("Fault blink period: %ums", fast ? 250u : 600u);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);

    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW);
    g_led_power = demo_node(r1, TAG_LED, 0);
    egui_led_configure(&g_ctx, g_led_power, EGUI_COL_RGB(0x22, 0xC5, 0x5E), true, 255);
    demo_label(r1, CLS_GROW, "Power (solid green, 100%)");

    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW);
    g_led_warn = demo_node(r2, TAG_LED, 0);
    egui_led_configure(&g_ctx, g_led_warn, EGUI_COL_RGB(0xF5, 0x9E, 0x0B), true, 128);
    demo_label(r2, CLS_GROW, "Standby (amber, 50% dim)");

    GuiIdx r3 = demo_node(card, TAG_BOX, CLS_ROW);
    g_led_err = demo_node(r3, TAG_LED, 0);
    egui_led_configure(&g_ctx, g_led_err, EGUI_COL_RGB(0xEF, 0x44, 0x44), true, 255);
    egui_led_set_blink(&g_ctx, g_led_err, 600u);
    demo_label(r3, CLS_GROW, "Fault (blinking 600ms)");

    GuiIdx brow = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(brow, CLS_PRIMARY | CLS_GROW, "Toggle Power", on_toggle_power);
    egui_set_size(&g_ctx, b1, 130, 26);
    GuiIdx b2 = demo_btn(brow, CLS_GROW, "Blink Speed", on_toggle_blink);
    egui_set_size(&g_ctx, b2, 130, 26);
    demo_status("Power LED: ON");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "LED (TAG_LED)", build_demo, NULL);
}
