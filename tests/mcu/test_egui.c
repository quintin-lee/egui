/* tests/mcu/test_egui.c - MCU correctness suite runner & capture surface. */
#include "test_mcu_common.h"

int g_fail;
int g_checks;

GuiColor g_cap[CAP_W * CAP_H];
int g_tiles_flushed;
static GuiColor g_tiles[2][320 * EGUI_TILE_H];
GuiColor *g_tile_ptrs[2];

void cap_flush(const GuiRect *area, const GuiColor *px)
{
    g_tiles_flushed++;
    int16_t stride = (int16_t)(area->x2 - area->x1 + 1);
    for (int16_t y = area->y1; y <= area->y2; y++) {
        for (int16_t x = area->x1; x <= area->x2; x++) {
            int16_t lx = (int16_t)(x - area->x1);
            int16_t ly = (int16_t)(y - area->y1);
            if (x < 0 || x >= CAP_W || y < 0 || y >= CAP_H) continue;
            g_cap[y * CAP_W + x] = px[ly * stride + lx];
        }
    }
}

void cap_clear(GuiColor c)
{
    for (int i = 0; i < CAP_W * CAP_H; i++)
        g_cap[i] = c;
}

GuiColor px(int x, int y)
{
    return g_cap[y * CAP_W + x];
}

static void hw_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    egui_hal_fill_rect(buf, stride, *r, c);
}

GuiHal cap_hal(void)
{
    GuiHal h;
    h.screen_w = CAP_W;
    h.screen_h = CAP_H;
    h.flush_cb = cap_flush;
    h.fill_rect_cb = hw_fill;
    return h;
}

GuiRect R(int16_t x1, int16_t y1, int16_t x2, int16_t y2)
{
    GuiRect r = {x1, y1, x2, y2};
    return r;
}

int main(void)
{
    g_tile_ptrs[0] = g_tiles[0];
    g_tile_ptrs[1] = g_tiles[1];
    run_mcu_core_tests();
    run_mcu_widgets_tests();
    run_mcu_hmi_tests();
    run_mcu_ai_tests();
    run_mcu_coverage_tests();
    printf("%s: %d checks, %d failures\n", g_fail ? "FAILED" : "PASSED", g_checks, g_fail);
    return g_fail != 0;
}
