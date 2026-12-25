/*
 * test_port_fbdev.c - Unit tests for Linux fbdev/evdev port using memory backing.
 */
#include "fbdev_port.h"

#include <linux/input.h>
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static int g_checks = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static int g_clicks = 0;

static void on_fb_btn_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_clicks++;
}

int main(void)
{
    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x001Fu}}, /* RGB565 pure blue */
        {PROP_PAD, UNIT_PX, {.i16 = 10}},

        {PROP_WIDTH, UNIT_PX, {.i16 = 80}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 40}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xF800u}}, /* RGB565 pure red */
    };
    static const CssRule rules[] = {
        {(0u << 8) | 0u, TAG_BOX, 0u, 0u, 0u, 4u},
        {(1u << 8) | 1u, TAG_BTN, 0u, 0u, 4u, 3u},
    };
    static const GuiStylesheet sheet = {rules, 2u, props};

    /* 1. 16bpp RGB565 memory mock framebuffer + ABS touch calibration + click */
    uint8_t fb16[160 * 120 * 2];
    memset(fb16, 0, sizeof(fb16));
    EguiFbdevPort *p16 = egui_fbdev_create_memory_mock(160, 120, 16u, fb16, 160u * 2u);
    CHECK(p16 != NULL);
    CHECK(egui_fbdev_width(p16) == 160 && egui_fbdev_height(p16) == 120);
    egui_fbdev_set_abs_range(p16, 0, 1000, 0, 1000);

    GuiCtx ctx;
    egui_init(&ctx, egui_fbdev_hal(p16), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, 0u);
    egui_set_on_click(&ctx, btn, on_fb_btn_click);
    egui_layout(&ctx);

    egui_fbdev_render(p16, &ctx);

    uint16_t px_bg = 0u, px_btn = 0u;
    memcpy(&px_bg, &fb16[0], 2u);
    memcpy(&px_btn, &fb16[(20 * 160 + 20) * 2], 2u);
    CHECK(px_bg == 0x001Fu);
    CHECK(px_btn == 0xF800u);

    /* Feed raw EV_ABS touch near (200/1000 * 159 ~ 31, 200/1000 * 119 ~ 23) -> hits btn at
     * (10..89, 10..49). */
    int redraw = 0;
    egui_evdev_feed_raw(p16, &ctx, EV_ABS, ABS_X, 200, &redraw);
    egui_evdev_feed_raw(p16, &ctx, EV_ABS, ABS_Y, 200, &redraw);
    egui_evdev_feed_raw(p16, &ctx, EV_KEY, BTN_TOUCH, 1, &redraw);
    egui_evdev_feed_raw(p16, &ctx, EV_SYN, SYN_REPORT, 0, &redraw);
    CHECK(redraw == 1);
    CHECK(ctx.pressed_node == btn);

    egui_evdev_feed_raw(p16, &ctx, EV_KEY, BTN_TOUCH, 0, &redraw);
    egui_evdev_feed_raw(p16, &ctx, EV_SYN, SYN_REPORT, 0, &redraw);
    CHECK(g_clicks == 1);
    CHECK(ctx.focused_node == btn);

    /* EV_KEY -> GuiKey enter activation */
    egui_evdev_feed_raw(p16, &ctx, EV_KEY, KEY_ENTER, 1, &redraw);
    egui_evdev_feed_raw(p16, &ctx, EV_KEY, KEY_ENTER, 0, &redraw);
    CHECK(g_clicks == 2);

    bool valid = false;
    CHECK(egui_evdev_keycode_to_egui(KEY_TAB, EGUI_MOD_SHIFT, &valid) == EGUI_KEY_SHIFT_TAB &&
          valid);
    CHECK(egui_evdev_keycode_to_egui(KEY_Z, EGUI_MOD_CTRL, &valid) == EGUI_KEY_UNDO && valid);
    CHECK(egui_evdev_keycode_to_egui(KEY_UNKNOWN, 0u, &valid) == EGUI_KEY_ENTER && !valid);

    egui_fbdev_close(p16);

    /* 2. 32bpp XRGB8888 blit from 16bpp GuiColor + out-of-bounds clipping safety */
    uint8_t fb32[32 * 32 * 4];
    memset(fb32, 0, sizeof(fb32));
    GuiColor tile_px[4] = {0xF800u, 0x07E0u, 0x001Fu, 0xFFFFu};
    GuiRect clip_area = {-1, -1, 0, 0}; /* only bottom-right sample (0xFFFF) inside [0..31] */
    egui_fbdev_blit_tile(fb32, 32u * 4u, 32u, 32, 32, &clip_area, tile_px);
    uint32_t p32 = 0u;
    memcpy(&p32, &fb32[0], 4u);
    CHECK(p32 == 0xFFFFFFFFu);

    if (g_fail) {
        printf("test_port_fbdev: FAILED %d/%d checks\n", g_fail, g_checks);
        return 1;
    }
    printf("test_port_fbdev: ALL %d CHECKS PASSED\n", g_checks);
    return 0;
}
