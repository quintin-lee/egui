/* demo_chip.c - TAG_CHIP checkable filter chips and closable tag chips. */
#include "demo_common.h"

static GuiIdx g_fchips[3];
static GuiIdx g_tchips[3];

static void on_filter_click(GuiIdx n, void *u)
{
    (void)u;
    demo_status("Filter '%s': %s",
                g_ctx.nodes[n].text ? g_ctx.nodes[n].text : "",
                egui_chip_is_checked(&g_ctx, n) ? "ON" : "OFF");
}

static void on_chip_close(GuiIdx n, void *u)
{
    (void)u;
    egui_set_visible(&g_ctx, n, false);
    demo_status("Closed tag '%s'", g_ctx.nodes[n].text ? g_ctx.nodes[n].text : "");
}

static void on_restore(GuiIdx n, void *u)
{
    (void)n; (void)u;
    for (int i = 0; i < 3; i++) egui_set_visible(&g_ctx, g_tchips[i], true);
    demo_status("Restored all tags");
}

static void build_demo(GuiIdx body)
{
    static const char *const k_filters[3] = { "SPI", "I2C", "DMA" };
    static const char *const k_tags[3] = { "v1.2", "C11", "RGB565" };

    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Checkable Filter Chips:");
    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW | CLS_WRAP);
    for (int i = 0; i < 3; i++) {
        g_fchips[i] = demo_node(r1, TAG_CHIP, 0);
        egui_set_text(&g_ctx, g_fchips[i], k_filters[i]);
        egui_chip_set_flags(&g_ctx, g_fchips[i], EGUI_CHIP_CHECKABLE);
        egui_set_on_click(&g_ctx, g_fchips[i], on_filter_click);
    }
    egui_chip_set_checked(&g_ctx, g_fchips[0], true);

    demo_label(card, CLS_DIM, "Closable Tag Chips:");
    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW | CLS_WRAP);
    for (int i = 0; i < 3; i++) {
        g_tchips[i] = demo_node(r2, TAG_CHIP, 0);
        egui_set_text(&g_ctx, g_tchips[i], k_tags[i]);
        egui_chip_set_flags(&g_ctx, g_tchips[i], EGUI_CHIP_CLOSABLE);
        egui_chip_set_on_close(&g_ctx, g_tchips[i], on_chip_close);
    }

    GuiIdx rb = demo_btn(card, CLS_PRIMARY, "Restore Tags", on_restore);
    egui_set_size(&g_ctx, rb, 120, 26);
    demo_status("Tap filter chips or close tags");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Chip (TAG_CHIP)", build_demo, NULL);
}
