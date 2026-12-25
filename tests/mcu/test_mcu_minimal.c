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
static GuiColor *s_tile_ptrs[2] = {s_tiles[0], s_tiles[1]};
static int s_flushed;
static int s_clicks;
static int s_submits;
static int s_canvas_draws;
static const GuiColor *s_track_ptrs[4];
static int s_track_cnt;

static void min_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    if (s_track_cnt < 4) s_track_ptrs[s_track_cnt++] = pixels;
    s_flushed++;
}

static void on_btn_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    s_clicks++;
}

static void on_inp_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    s_submits++;
}

static void on_min_canvas_draw(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip, GuiRect bounds, void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    s_canvas_draws++;
    egui_draw_rect(buf, stride, tile, clip, bounds, EGUI_COL(20u, 120u, 220u));
}

#define MIN_CHECK(cond)                                                     \
    do {                                                                    \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                       \
        }                                                                   \
    } while (0)

int main(void)
{
    EGUI_STATIC_ASSERT(sizeof(GuiCtx) <= 12288u, "minimal MCU GuiCtx exceeds 12KB budget");
    printf("Minimal MCU sizeof(GuiCtx) = %zu bytes\n", sizeof(GuiCtx));
    MIN_CHECK(sizeof(GuiCtx) < 12288u);

    GuiCtx ctx;
    /* Poison stack GuiCtx to verify egui_init clears tile_buf_idx and all state */
    memset(&ctx, 0xA5, sizeof(ctx));
    GuiHal hal = {MIN_W, MIN_H, min_flush, NULL};
    egui_init(&ctx, hal, &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    MIN_CHECK(ctx.tile_buf_idx == 0u);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0);
    egui_set_text(&ctx, lbl, "Minimal MCU");
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "OK");
    egui_set_on_click(&ctx, btn, on_btn_click);
    MIN_CHECK(egui_set_tooltip(&ctx, btn, "Tip"));
    MIN_CHECK(strcmp(egui_get_tooltip(&ctx, btn), "Tip") == 0);

    GuiIdx cvs = egui_add_node(&ctx, root, TAG_CANVAS, 0);
    egui_set_size(&ctx, cvs, 60, 16);
    MIN_CHECK(egui_canvas_set_draw(&ctx, cvs, on_min_canvas_draw));

    GuiIdx cb = egui_add_node(&ctx, root, TAG_CHECKBOX, 0);
    egui_set_size(&ctx, cb, 80, 14);
    GuiIdx sw = egui_add_node(&ctx, root, TAG_SWITCH, 0);
    egui_set_size(&ctx, sw, 50, 14);
    GuiIdx rad = egui_add_node(&ctx, root, TAG_RADIO, 0);
    egui_set_size(&ctx, rad, 80, 14);
    GuiIdx prog = egui_add_node(&ctx, root, TAG_PROGRESS, 0);
    egui_set_size(&ctx, prog, 100, 8);
    egui_set_range(&ctx, prog, 0, 100, 50, 1);

    GuiIdx slider = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    egui_set_range(&ctx, slider, 0, 100, 40, 5);
    GuiIdx spin = egui_add_node(&ctx, root, TAG_SPINBOX, 0);
    egui_set_size(&ctx, spin, 100, 20);
    egui_set_range(&ctx, spin, 0, 50, 10, 2);

    char in_buf[32] = "";
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 120, 20);
    MIN_CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "ph"));
    egui_input_set_callbacks(&ctx, inp, NULL, on_inp_submit);

    static const char *const opts[] = {"A", "B", "C"};
    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, 0);
    egui_set_size(&ctx, sel, 90, 20);
    MIN_CHECK(egui_select_set_options(&ctx, sel, opts, 3u, 0u));
    egui_select_set_index(&ctx, sel, 2u);
    MIN_CHECK(egui_select_get_index(&ctx, sel) == 2u);

    GuiIdx div = egui_add_node(&ctx, root, TAG_DIVIDER, 0);
    egui_set_size(&ctx, div, 100, 2);
    GuiIdx spn = egui_add_node(&ctx, root, TAG_SPINNER, 0);
    egui_set_size(&ctx, spn, 20, 20);

    /* Node pool remove & reuse */
    GuiIdx tmp = egui_add_node(&ctx, root, TAG_LABEL, 0);
    MIN_CHECK(tmp != EGUI_NULL_IDX);
    egui_remove_node(&ctx, tmp);
    GuiIdx reused = egui_add_node(&ctx, root, TAG_LABEL, 0);
    MIN_CHECK(reused == tmp);
    egui_remove_node(&ctx, reused);

    egui_layout(&ctx);

    /* Ping-pong buffer verification on consecutive 1-tile renders */
    s_track_cnt = 0;
    GuiRect one_tile = {0, 0, 15, 7};
    egui_render_rect(&ctx, one_tile, s_tile_ptrs);
    egui_render_rect(&ctx, one_tile, s_tile_ptrs);
    MIN_CHECK(s_track_cnt == 2);
    MIN_CHECK(s_track_ptrs[0] == s_tile_ptrs[0] && s_track_ptrs[1] == s_tile_ptrs[1]);

    egui_invalidate(&ctx, (GuiRect){0, 0, MIN_W - 1, MIN_H - 1});
    egui_render_frame(&ctx, s_tile_ptrs);
    MIN_CHECK(s_flushed > 0);
    MIN_CHECK(s_canvas_draws > 0);

    int16_t cx = (int16_t)(ctx.nodes[btn].x + ctx.nodes[btn].w / 2);
    int16_t cy = (int16_t)(ctx.nodes[btn].y + ctx.nodes[btn].h / 2);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    MIN_CHECK(s_clicks == 1);
    MIN_CHECK(egui_get_value(&ctx, slider) == 40);

    /* Focus traversal & input editing */
    ctx.focused_node = inp;
    egui_set_state(&ctx, inp, ST_FOCUSED, true);
    egui_input_text(&ctx, "ab");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    MIN_CHECK(strcmp(in_buf, "a") == 0 && s_submits == 1);
    egui_input_focus_next(&ctx);
    egui_input_focus_prev(&ctx);
    MIN_CHECK(ctx.focused_node == inp);

    /* Core overlays: modal, msgbox, toast */
    GuiIdx mdl = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, mdl, 120, 80);
    egui_modal_open(&ctx, mdl, true, NULL);
    MIN_CHECK(egui_modal_is_open(&ctx));
    egui_modal_close(&ctx);
    MIN_CHECK(!egui_modal_is_open(&ctx));

    egui_msgbox_open(&ctx, "Title", "Body", EGUI_MSGBOX_OK, NULL);
    MIN_CHECK(egui_msgbox_is_open(&ctx));
    egui_msgbox_close(&ctx);
    MIN_CHECK(!egui_msgbox_is_open(&ctx));

    egui_toast_show(&ctx, "Saved", EGUI_TOAST_INFO, 300u);
    MIN_CHECK(egui_toast_is_visible(&ctx));
    egui_tick(&ctx, 500u);
    MIN_CHECK(!egui_toast_is_visible(&ctx));

    printf("egui_mcu_minimal: OK (flushed=%d, sizeof(GuiCtx)=%zu)\n", s_flushed, sizeof(GuiCtx));
    return 0;
}
