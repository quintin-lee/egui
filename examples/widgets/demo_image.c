/* demo_image.c - TAG_IMAGE static RGB565 and A8 tinted bitmap rendering. */
#include "demo_common.h"

static uint16_t g_rgb565_buf[32 * 32];
static uint8_t  g_a8_buf[24 * 24];
static const GuiImage g_img_rgb = { 32, 32, EGUI_IMG_RGB565, 0, g_rgb565_buf };
static const GuiImage g_img_a8  = { 24, 24, EGUI_IMG_A8, 0, g_a8_buf };

static GuiIdx g_tinted_img = EGUI_NULL_IDX;
static int g_tint_idx = 0;

static void init_bitmaps(void)
{
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            int dx = x - 16, dy = y - 16;
            if (dx * dx + dy * dy <= 14 * 14) {
                uint8_t r = (uint8_t)(80 + x * 5);
                uint8_t g = (uint8_t)(120 + y * 4);
                g_rgb565_buf[y * 32 + x] = EGUI_COL_RGB(r, g, 240);
            } else {
                g_rgb565_buf[y * 32 + x] = EGUI_COL_RGB(0xE2, 0xE8, 0xF0);
            }
        }
    }
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 24; x++) {
            int dx = x - 12, dy = y - 12;
            int d2 = dx * dx + dy * dy;
            g_a8_buf[y * 24 + x] = (d2 <= 100) ? (uint8_t)(255 - d2 * 2) : 0u;
        }
    }
}

static void on_tint_cycle(GuiIdx n, void *u)
{
    (void)n; (void)u;
    static const GuiClassMask k_cls[3] = { 0, CLS_PRIMARY, CLS_DANGER };
    static const char *const k_names[3] = { "Dark", "Blue", "Red" };
    egui_remove_class(&g_ctx, g_tinted_img, CLS_PRIMARY | CLS_DANGER);
    g_tint_idx = (g_tint_idx + 1) % 3;
    if (k_cls[g_tint_idx]) egui_add_class(&g_ctx, g_tinted_img, k_cls[g_tint_idx]);
    demo_status("A8 bitmap tint: %s", k_names[g_tint_idx]);
}

static void build_demo(GuiIdx body)
{
    init_bitmaps();
    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW | CLS_GROW);

    GuiIdx c1 = demo_node(row, TAG_BOX, CLS_CARD | CLS_CENTER | CLS_GROW);
    demo_label(c1, CLS_DIM, "RGB565 (32x32)");
    GuiIdx im1 = demo_node(c1, TAG_IMAGE, 0);
    egui_image_set(&g_ctx, im1, &g_img_rgb);

    GuiIdx c2 = demo_node(row, TAG_BOX, CLS_CARD | CLS_CENTER | CLS_GROW);
    demo_label(c2, CLS_DIM, "A8 Mask (24x24)");
    g_tinted_img = demo_node(c2, TAG_IMAGE, 0);
    egui_image_set(&g_ctx, g_tinted_img, &g_img_a8);

    GuiIdx btn = demo_btn(body, CLS_PRIMARY, "Cycle A8 Tint", on_tint_cycle);
    egui_set_size(&g_ctx, btn, 140, 28);
    demo_status("TAG_IMAGE RGB565 & A8");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Image (TAG_IMAGE)", build_demo, NULL);
}
