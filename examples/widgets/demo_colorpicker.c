/* demo_colorpicker.c - TAG_COLORPICKER HSV/RGB/swatch color picker. */
#include "demo_common.h"

static GuiIdx g_cp = EGUI_NULL_IDX;
static GuiIdx g_hsv_lbl = EGUI_NULL_IDX;
static DemoText g_hsv_slot;

static void update_color_info(void)
{
    uint16_t h = 0;
    uint8_t s = 0, v = 0;
    egui_colorpicker_get_hsv(&g_ctx, g_cp, &h, &s, &v);
    GuiColor c = egui_colorpicker_get_color(&g_ctx, g_cp);
    demo_set_text_fmt(g_hsv_lbl, &g_hsv_slot, "H:%u S:%u V:%u", (unsigned)h, (unsigned)s,
                      (unsigned)v);
    demo_status("RGB565: 0x%04X", (unsigned)c);
}

static void on_color_change(GuiIdx n, GuiColor c, void *u)
{
    (void)n;
    (void)c;
    (void)u;
    update_color_info();
}

static void build_demo(GuiIdx body)
{
    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW | CLS_GROW);
    g_cp = demo_node(row, TAG_COLORPICKER, 0);
    egui_set_size(&g_ctx, g_cp, 174, 168);
    egui_colorpicker_configure(&g_ctx, g_cp, EGUI_COL_RGB(0x25, 0x63, 0xEB),
                               EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    egui_colorpicker_set_on_change(&g_ctx, g_cp, on_color_change);

    GuiIdx info = demo_node(row, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(info, 0, "Selected Color");
    g_hsv_lbl = demo_label(info, CLS_DIM, "H:221 S:84 V:92");
    demo_label(info, CLS_DIM, "Drag SV / Hue");
    demo_label(info, CLS_DIM, "or tap swatch");
    update_color_info();
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "ColorPicker (TAG_COLORPICKER)", build_demo, NULL);
}
