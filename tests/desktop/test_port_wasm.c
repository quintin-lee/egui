/*
 * test_port_wasm.c - Unit tests for port/wasm/port_wasm.c (ARGB->RGBA conversion,
 * resize, pointer/key/text routing, and tick lifecycle).
 */
#include "wasm_port.h"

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

static int g_btn_clicks = 0;
static char g_input_buf[32];

static void on_wasm_btn_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_btn_clicks++;
}

int main(void)
{
    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},
        {PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF112233u}},
        {PROP_PAD, UNIT_PX, {.i16 = 8}},
        {PROP_GAP, UNIT_PX, {.i16 = 8}},

        {PROP_WIDTH, UNIT_PX, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 32}},
        {PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFAA5511u}},
    };
    static const CssRule rules[] = {
        {(0u << 8) | 0u, TAG_BOX, 0u, 0u, 0u, 5u},
        {(1u << 8) | 1u, TAG_BTN, 0u, 0u, 5u, 3u},
        {(1u << 8) | 2u, TAG_INPUT, 0u, 0u, 5u, 3u},
    };
    static const GuiStylesheet sheet = {rules, 3u, props};

    WasmPortConfig cfg = {320, 200};
    WasmPort *p = wasm_port_create(&cfg);
    CHECK(p != NULL);

    GuiCtx ctx;
    egui_init(&ctx, wasm_port_hal(p), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, 0u);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    CHECK(egui_input_bind(&ctx, inp, g_input_buf, sizeof(g_input_buf), "type"));
    egui_set_on_click(&ctx, btn, on_wasm_btn_click);
    egui_layout(&ctx);

    wasm_port_render(p, &ctx);

    int fb_w = 0, fb_h = 0;
    const uint32_t *fb = wasm_port_rgba_pixels(p, &fb_w, &fb_h);
    CHECK(fb != NULL && fb_w == 320 && fb_h == 200);

    /* Background ARGB 0xFF112233 -> little-endian RGBA uint32 0xFF332211 (bytes 11,22,33,FF). */
    const uint8_t *bg_px = (const uint8_t *)&fb[0];
    CHECK(bg_px[0] == 0x11u && bg_px[1] == 0x22u && bg_px[2] == 0x33u && bg_px[3] == 0xFFu);

    /* Button at (8, 8) has ARGB 0xFFAA5511 -> bytes AA, 55, 11, FF. */
    const uint8_t *btn_px = (const uint8_t *)&fb[12 * fb_w + 12];
    CHECK(btn_px[0] == 0xAAu && btn_px[1] == 0x55u && btn_px[2] == 0x11u && btn_px[3] == 0xFFu);

    /* Pointer move / click / keyboard / text routing */
    int16_t bx = (int16_t)(ctx.nodes[btn].x + 10);
    int16_t by = (int16_t)(ctx.nodes[btn].y + 10);
    wasm_port_on_pointer(p, &ctx, bx, by, EGUI_WASM_PTR_MOVE);
    CHECK(ctx.hovered_node == btn);
    wasm_port_on_pointer(p, &ctx, bx, by, EGUI_WASM_PTR_DOWN);
    wasm_port_on_pointer(p, &ctx, bx, by, EGUI_WASM_PTR_UP);
    CHECK(g_btn_clicks == 1);

    wasm_port_on_key(p, &ctx, 9u /* TAB */, 0u, true);
    CHECK(ctx.focused_node == inp);
    wasm_port_on_text(p, &ctx, "hi");
    CHECK(strcmp(g_input_buf, "hi") == 0);

    /* Resize & tick */
    CHECK(wasm_port_resize(p, &ctx, 400, 240) == 0);
    wasm_port_render(p, &ctx);
    fb = wasm_port_rgba_pixels(p, &fb_w, &fb_h);
    CHECK(fb_w == 400 && fb_h == 240);
    const uint8_t *bg_px2 = (const uint8_t *)&fb[230 * fb_w + 390];
    CHECK(bg_px2[0] == 0x11u && bg_px2[1] == 0x22u && bg_px2[2] == 0x33u && bg_px2[3] == 0xFFu);

    CHECK(!wasm_port_tick(p, &ctx, 16u));
    wasm_port_present(p, "egui-canvas");
    wasm_port_destroy(p);

    if (g_fail) {
        printf("test_port_wasm: FAILED %d/%d checks\n", g_fail, g_checks);
        return 1;
    }
    printf("test_port_wasm: ALL %d CHECKS PASSED\n", g_checks);
    return 0;
}
