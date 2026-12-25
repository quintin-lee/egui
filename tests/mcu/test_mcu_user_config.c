/*
 * test_mcu_user_config.c - verifies centralized EGUI_USER_CONFIG override hook.
 */
#include "egui/egui.h"
#include "font_ui.h"
#include "ui_style.h"

#include <stdio.h>
#include <string.h>

static GuiColor s_tiles[2][320 * EGUI_TILE_H];
static GuiColor *s_tile_ptrs[2] = {s_tiles[0], s_tiles[1]};
static int s_flushed;

static void uc_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
    s_flushed++;
}

#define UC_CHECK(cond)                                                      \
    do {                                                                    \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                       \
        }                                                                   \
    } while (0)

int main(void)
{
    EGUI_STATIC_ASSERT(EGUI_MAX_NODES == 64, "EGUI_USER_CONFIG did not set EGUI_MAX_NODES");
    EGUI_STATIC_ASSERT(EGUI_USE_DOCVIEW == 0, "EGUI_USER_CONFIG did not disable DOCVIEW");
    EGUI_STATIC_ASSERT(EGUI_USE_CHART == 0, "EGUI_USER_CONFIG did not disable CHART");
    EGUI_STATIC_ASSERT(sizeof(GuiCtx) < 14336u, "trimmed GuiCtx exceeded 14KB budget");

    GuiCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    GuiHal hal = {320, 240, uc_flush, NULL};
    UC_CHECK(EGUI_INIT_CHECKED(&ctx, hal, &g_ui_sheet));
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0);
    egui_set_text(&ctx, lbl, "UserCfg");
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "OK");
    UC_CHECK(root != EGUI_NULL_IDX && lbl != EGUI_NULL_IDX && btn != EGUI_NULL_IDX);

    egui_layout(&ctx);
    egui_render_frame(&ctx, s_tile_ptrs);
    UC_CHECK(s_flushed > 0);
    printf("UserConfig MCU sizeof(GuiCtx) = %zu bytes (max_nodes=%d)\n", sizeof(GuiCtx),
           EGUI_MAX_NODES);
    return 0;
}
