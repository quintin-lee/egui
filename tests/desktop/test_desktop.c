/* tests/desktop/test_desktop.c - PC desktop test suite runner & capture surface. */
#include "test_desktop_common.h"

int g_fail;
int g_checks;

GuiColor g_cap[MAX_CAP_W * MAX_CAP_H];
static GuiColor g_tiles[2][MAX_CAP_W * EGUI_TILE_H];
GuiColor *g_tile_ptrs[2];
int16_t g_cap_w = 640;
int16_t g_cap_h = 480;

void cap_flush(const GuiRect *area, const GuiColor *px)
{
    int16_t stride = (int16_t)(area->x2 - area->x1 + 1);
    for (int16_t y = area->y1; y <= area->y2; y++) {
        for (int16_t x = area->x1; x <= area->x2; x++) {
            if (x < 0 || x >= g_cap_w || y < 0 || y >= g_cap_h) continue;
            g_cap[(int32_t)y * g_cap_w + x] =
                px[(int32_t)(y - area->y1) * stride + (x - area->x1)];
        }
    }
}

void cap_clear(GuiColor c)
{
    for (int32_t i = 0; i < (int32_t)g_cap_w * g_cap_h; i++) g_cap[i] = c;
}

GuiColor px_at(int x, int y)
{
    return g_cap[(int32_t)y * g_cap_w + x];
}

GuiHal make_hal(int16_t w, int16_t h)
{
    g_cap_w = w;
    g_cap_h = h;
    GuiHal hal;
    hal.screen_w = w;
    hal.screen_h = h;
    hal.flush_cb = cap_flush;
    hal.fill_rect_cb = NULL;
    return hal;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    g_tile_ptrs[0] = g_tiles[0];
    g_tile_ptrs[1] = g_tiles[1];

    run_desktop_core_tests();
    run_desktop_widgets_tests();
    run_desktop_hmi_tests();
    run_desktop_ai_tests();
    run_desktop_coverage_tests();

    if (g_fail == 0) {
        printf("PASSED: %d desktop checks, 0 failures\n", g_checks);
        return 0;
    }
    printf("FAILED: %d of %d desktop checks\n", g_fail, g_checks);
    return 1;
}
