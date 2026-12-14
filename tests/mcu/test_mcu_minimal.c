/*
 * test_mcu_minimal.c - verifies compile-time MCU feature trimming
 * (all EGUI_USE_* optional widget/overlay flags set to 0).
 */
#include "egui/egui.h"
#include "font_ui.h"
#include "ui_style.h"

#include <stdio.h>
#include <string.h>

#define MIN_W 320
#define MIN_H 240

static GuiColor s_tiles[2][MIN_W * EGUI_TILE_H];
static GuiColor *s_tile_ptrs[2] = { s_tiles[0], s_tiles[1] };
static int s_flushed;
static int s_clicks;

static void min_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
    s_flushed++;
}

static void on_btn_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    s_clicks++;
}

int main(void)
{
    EGUI_STATIC_ASSERT(sizeof(GuiCtx) <= 12288u, "minimal MCU GuiCtx exceeds 12KB budget");
    printf("Minimal MCU sizeof(GuiCtx) = %zu bytes\n", sizeof(GuiCtx));
    if (sizeof(GuiCtx) >= 12288u) {
        fprintf(stderr, "FAIL: minimal GuiCtx too large (%zu bytes)\n", sizeof(GuiCtx));
        return 1;
    }

    GuiCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    GuiHal hal = { MIN_W, MIN_H, min_flush, NULL };
    egui_init(&ctx, hal, &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0);
    egui_set_text(&ctx, lbl, "Minimal MCU");
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "OK");
    egui_set_on_click(&ctx, btn, on_btn_click);
    GuiIdx slider = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    egui_set_range(&ctx, slider, 0, 100, 40, 5);

    egui_layout(&ctx);
    egui_render_frame(&ctx, s_tile_ptrs);
    if (s_flushed <= 0) {
        fprintf(stderr, "FAIL: expected tile flushes\n");
        return 1;
    }

    int16_t cx = (int16_t)(ctx.nodes[btn].x + ctx.nodes[btn].w / 2);
    int16_t cy = (int16_t)(ctx.nodes[btn].y + ctx.nodes[btn].h / 2);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    if (s_clicks != 1) {
        fprintf(stderr, "FAIL: expected 1 button click, got %d\n", s_clicks);
        return 1;
    }
    if (egui_get_value(&ctx, slider) != 40) {
        fprintf(stderr, "FAIL: unexpected slider value\n");
        return 1;
    }

    printf("egui_mcu_minimal: OK (flushed=%d, sizeof(GuiCtx)=%zu)\n", s_flushed, sizeof(GuiCtx));
    return 0;
}
