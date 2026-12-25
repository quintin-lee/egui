/* demo_canvas.c - TAG_CANVAS custom 2D integer vector drawing & animation. */
#include "demo_common.h"

static GuiIdx g_canvas = EGUI_NULL_IDX;
static uint16_t g_angle = 0;

static void draw_radar(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, GuiRect bounds, void *u)
{
    (void)ctx;
    (void)node;
    (void)u;
    egui_draw_rrect(buf, stride, tile, clip, bounds, 8, EGUI_COL_RGB(0x0F, 0x17, 0x2A));
    int16_t cx = (int16_t)((bounds.x1 + bounds.x2) / 2);
    int16_t cy = (int16_t)((bounds.y1 + bounds.y2) / 2);
    int16_t w = (int16_t)(bounds.x2 - bounds.x1 + 1);
    int16_t h = (int16_t)(bounds.y2 - bounds.y1 + 1);
    int16_t r = (int16_t)(((w < h ? w : h) / 2) - 8);
    if (r < 12) return;

    egui_draw_circle(buf, stride, tile, clip, cx, cy, r, EGUI_COL_RGB(0x1E, 0x3A, 0x5F), false);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, (int16_t)(r * 2 / 3),
                     EGUI_COL_RGB(0x1E, 0x3A, 0x5F), false);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, (int16_t)(r / 3),
                     EGUI_COL_RGB(0x1E, 0x3A, 0x5F), false);
    egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - r), cy, (int16_t)(cx + r), cy, 1,
                   EGUI_COL_RGB(0x1E, 0x29, 0x3B));
    egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(cy - r), cx, (int16_t)(cy + r), 1,
                   EGUI_COL_RGB(0x1E, 0x29, 0x3B));

    egui_draw_arc(buf, stride, tile, clip, cx, cy, (int16_t)(r - 4), 4, (int16_t)g_angle, 75,
                  EGUI_COL_RGB(0x22, 0xC5, 0x5E));
    egui_draw_arc(buf, stride, tile, clip, cx, cy, (int16_t)(r / 2), 3,
                  (int16_t)((360u - g_angle) % 360u), 110, EGUI_COL_RGB(0x3B, 0x82, 0xF6));
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 4, EGUI_COL_RGB(0x22, 0xC5, 0x5E), true);
}

static void on_tick(uint32_t dt_ms)
{
    (void)dt_ms;
    g_angle = (uint16_t)((g_angle + 6u) % 360u);
    egui_invalidate_node(&g_ctx, g_canvas);
}

static void build_demo(GuiIdx body)
{
    g_canvas = demo_node(body, TAG_CANVAS, CLS_GROW);
    egui_canvas_set_draw(&g_ctx, g_canvas, draw_radar);
    demo_status("2D integer primitives on TAG_CANVAS");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Canvas (TAG_CANVAS)", build_demo, on_tick);
}
