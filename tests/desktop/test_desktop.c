/* tests/test_desktop.c - unit & pixel tests for PC desktop mode (EGUI_DESKTOP=1). */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "egui/egui.h"
#include "egui/async.h"
#include "egui/ft.h"
#include "font_ui.h"
#include "pc_style_dark.h"
#include "pc_style_light.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int g_fail;
static int g_checks;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define MAX_CAP_W 1024
#define MAX_CAP_H 768
static GuiColor g_cap[MAX_CAP_W * MAX_CAP_H];
static GuiColor g_tiles[2][MAX_CAP_W * EGUI_TILE_H];
static GuiColor *g_tile_ptrs[2];
static int16_t g_cap_w = 640;
static int16_t g_cap_h = 480;

static void cap_flush(const GuiRect *area, const GuiColor *px)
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

static void cap_clear(GuiColor c)
{
    for (int32_t i = 0; i < (int32_t)g_cap_w * g_cap_h; i++) g_cap[i] = c;
}

static GuiColor px_at(int x, int y)
{
    return g_cap[(int32_t)y * g_cap_w + x];
}

static GuiHal make_hal(int16_t w, int16_t h)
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

static void test_desktop_types_and_32_classes(void)
{
    CHECK(sizeof(GuiColor) == 4);
    CHECK(sizeof(GuiClassMask) == 4);
    CHECK(EGUI_MAX_NODES == 1024);
    CHECK(EGUI_TILE_H == 64);

    /* CLS_HIDDEN / CLS_OVERLAY come from pc_light.css with > 16 total classes */
    CHECK(CLS_HIDDEN > 0xFFFFu);

    GuiCtx ctx;
    egui_init(&ctx, make_hal(960, 640), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx ov = egui_add_node(&ctx, root, TAG_BOX, CLS_OVERLAY);
    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[ov], &st);
    CHECK(st.display == 1);
    egui_add_class(&ctx, ov, CLS_SHOWN);
    egui_resolve_style(&ctx, &ctx.nodes[ov], &st);
    CHECK(st.display == 0);
    CHECK(st.bg_color == 0x7A0F172Au); /* rgba(15, 23, 42, 0.48) */
}

static void test_alpha_blend_and_aa_rounded(void)
{
    static const CssProp props[] = {
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 200} },

        { PROP_POSITION, UNIT_RAW, {.u16 = POS_ABSOLUTE} },
        { PROP_LEFT, UNIT_PX, {.i16 = 20} },
        { PROP_TOP, UNIT_PX, {.i16 = 20} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 80} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 80} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0x80000000u} }, /* 50% black */

        { PROP_POSITION, UNIT_RAW, {.u16 = POS_ABSOLUTE} },
        { PROP_LEFT, UNIT_PX, {.i16 = 110} },
        { PROP_TOP, UNIT_PX, {.i16 = 20} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 60} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 60} },
        { PROP_RADIUS, UNIT_PX, {.i16 = 12} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF0000FFu} }, /* solid blue */
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 6 },
        { 0x0102u, TAG_BOX, 0u, 0x00000004u, 9, 7 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(200, 200), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x1u);
    (void)egui_add_node(&ctx, root, TAG_BOX, 0x2u);
    (void)egui_add_node(&ctx, root, TAG_BOX, 0x4u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiColor bg = px_at(5, 5);
    CHECK(bg == 0xFFFFFFFFu);

    /* 0x80 (~50.2%) black over 0xFF white blends into ~0x7F mid-gray */
    GuiColor ov = px_at(50, 50);
    uint8_t r = (uint8_t)((ov >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((ov >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(ov & 0xFFu);
    CHECK(r >= 125 && r <= 129 && r == g && g == b);

    /* interior of rounded box is solid blue */
    CHECK(px_at(140, 50) == 0xFF0000FFu);
    /* top-left corner at (110,20) is outside circle -> white */
    CHECK(px_at(110, 20) == 0xFFFFFFFFu);
    /* pixel along AA corner arc has intermediate anti-aliased red/green coverage */
    bool found_aa = false;
    for (int dy = 0; dy < 12; dy++) {
        for (int dx = 0; dx < 12; dx++) {
            GuiColor p = px_at(110 + dx, 20 + dy);
            uint8_t pr = (uint8_t)((p >> 16) & 0xFFu);
            if (pr > 0 && pr < 255) found_aa = true;
        }
    }
    CHECK(found_aa);
}

static void test_resize_hover_and_cursor(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(960, 640), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx top = egui_add_node(&ctx, root, TAG_BOX, CLS_TOPBAR);
    GuiIdx inp = egui_add_node(&ctx, top, TAG_INPUT, CLS_SEARCH);
    GuiIdx btn = egui_add_node(&ctx, top, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "OK");
    egui_layout(&ctx);

    CHECK(ctx.nodes[root].w == 960 && ctx.nodes[root].h == 640);
    int16_t inp_w_960 = ctx.nodes[inp].w;
    int16_t btn_x_960 = ctx.nodes[btn].x;

    /* hover updates state, style & native cursor */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[btn].x + 5), (int16_t)(ctx.nodes[btn].y + 5));
    CHECK(ctx.hovered_node == btn && (ctx.nodes[btn].state & ST_HOVERED));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[inp].x + 5), (int16_t)(ctx.nodes[inp].y + 5));
    CHECK(ctx.hovered_node == inp && (ctx.nodes[inp].state & ST_HOVERED));
    CHECK((ctx.nodes[btn].state & ST_HOVERED) == 0);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);

    egui_input_pointer_leave(&ctx);
    CHECK(ctx.hovered_node == EGUI_NULL_IDX);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);

    /* dynamic resize triggers relayout and shrinks responsive nodes */
    egui_resize(&ctx, 640, 480);
    CHECK(ctx.relayout);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(ctx.nodes[root].w == 640 && ctx.nodes[root].h == 480);
    CHECK(ctx.nodes[inp].w < inp_w_960);
    CHECK(ctx.nodes[btn].x < btn_x_960);
}

static void test_scroll_container_and_wheel(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 120} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },
        { PROP_OVERFLOW, UNIT_RAW, {.u16 = OVERFLOW_AUTO} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFE2E8F0u} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 160} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 40} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF2563EBu} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 6 },
        { 0x0102u, TAG_BTN, 0u, 0x00000004u, 9, 3 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(300, 300), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x1u);
    GuiIdx sc = egui_add_node(&ctx, root, TAG_BOX, 0x2u);
    GuiIdx items[6];
    for (int i = 0; i < 6; i++) {
        items[i] = egui_add_node(&ctx, sc, TAG_BTN, 0x4u);
    }
    egui_layout(&ctx);

    /* 6 items * 40 + 5 * 4 gap = 260 > inner_h (112) */
    CHECK(ctx.nodes[sc].content_h == 260);
    CHECK(ctx.nodes[sc].scroll_y == 0);
    CHECK(egui_hit_test(&ctx, 20, 20) == items[0]);
    /* item[4] starts at y = 4 + 4*(40+4) = 180, outside sc [0..119] */
    CHECK(egui_hit_test(&ctx, 20, 190) == root);

    /* paint and ensure item[4] does not leak below scroll container */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(20, 190) == 0xFFFFFFFFu);

    /* wheel scroll down past max clamps cleanly at 260 - 112 = 148 */
    egui_input_wheel(&ctx, 20, 20, 0, 500);
    CHECK(ctx.nodes[sc].scroll_y == 148);
    /* now item[5] (y_orig = 224 -> y_scrolled = 76) is inside viewport */
    CHECK(egui_hit_test(&ctx, 20, 85) == items[5]);

    /* wheel up returns toward 0 */
    egui_input_wheel(&ctx, 20, 20, 0, -500);
    CHECK(ctx.nodes[sc].scroll_y == 0);
}

static int g_input_changes;
static int g_input_submits;
static char g_last_submit[64];

static void on_inp_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_input_changes++;
}

static void on_inp_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)user;
    g_input_submits++;
    snprintf(g_last_submit, sizeof(g_last_submit), "%s", text);
}

static void test_utf8_text_input_and_ime(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 200), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, CLS_SEARCH);
    char buf[64] = { 0 };
    CHECK(egui_input_bind(&ctx, inp, buf, sizeof(buf), "Search..."));
    egui_input_set_callbacks(&ctx, inp, on_inp_change, on_inp_submit);
    egui_layout(&ctx);

    g_input_changes = 0;
    g_input_submits = 0;
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == inp);

    /* insert ASCII + two 3-byte UTF-8 CJK runes ("你好") + 'c' */
    egui_input_text(&ctx, "ab\xE4\xBD\xA0\xE5\xA5\xBD" "c");
    CHECK(strcmp(buf, "ab\xE4\xBD\xA0\xE5\xA5\xBD" "c") == 0);
    CHECK(g_input_changes == 1);

    /* left moves before 'c' (byte 8), then before '好' (byte 5) */
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    /* backspace deletes entire 3-byte '你', never corrupting UTF-8 */
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(strcmp(buf, "ab\xE5\xA5\xBD" "c") == 0);

    /* home + delete drops 'a' */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    egui_input_key(&ctx, EGUI_KEY_DELETE, true);
    CHECK(strcmp(buf, "b\xE5\xA5\xBD" "c") == 0);

    /* select all, check selection range, replace with "世界" */
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t s = 0, e = 0;
    CHECK(egui_input_get_selection(&ctx, inp, &s, &e));
    CHECK(s == 0 && e == (uint16_t)strlen("b\xE5\xA5\xBD" "c"));
    egui_input_text(&ctx, "\xE4\xB8\x96\xE7\x95\x8C");
    CHECK(strcmp(buf, "\xE4\xB8\x96\xE7\x95\x8C") == 0);
    CHECK(!egui_input_get_selection(&ctx, inp, &s, &e));

    /* IME composition + rect + submit */
    egui_input_set_composition(&ctx, "shijie");
    GuiRect ime_r;
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    CHECK(ime_r.x1 >= ctx.nodes[inp].x && ime_r.y1 >= ctx.nodes[inp].y);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_input_submits == 1);
    CHECK(strcmp(g_last_submit, "\xE4\xB8\x96\xE7\x95\x8C") == 0);
}

#ifdef EGUI_USE_FREETYPE
static void test_freetype_utf8_and_multisize(void)
{
    EguiFtEngine *ft = egui_ft_create(NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);

    int16_t w14 = 0, h14 = 0, w24 = 0, h24 = 0;
    const char *sample = "Hello \xE4\xB8\xAD\xE6\x96\x87";
    fb->measure(fb->user, sample, 14, &w14, &h14);
    fb->measure(fb->user, sample, 24, &w24, &h24);
    CHECK(w14 > 20 && h14 >= 14);
    CHECK(w24 > w14 && h24 > h14);

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 240), &g_pc_light_sheet);
    egui_set_font_backend(&ctx, fb);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, CLS_BRAND);
    egui_set_text(&ctx, lbl, sample);
    egui_layout(&ctx);
    CHECK(ctx.nodes[lbl].w > 0 && ctx.nodes[lbl].h >= 18);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* verify text painted non-background pixels inside label box */
    GuiColor bg = px_at(ctx.nodes[lbl].x, ctx.nodes[lbl].y);
    bool painted = false;
    for (int y = ctx.nodes[lbl].y; y < ctx.nodes[lbl].y + ctx.nodes[lbl].h && !painted; y++) {
        for (int x = ctx.nodes[lbl].x; x < ctx.nodes[lbl].x + ctx.nodes[lbl].w; x++) {
            if (px_at(x, y) != bg) {
                painted = true;
                break;
            }
        }
    }
    CHECK(painted);

    egui_ft_destroy(ft);
}
#endif

static int16_t g_desk_slider_val;
static uint16_t g_desk_select_idx;

static void on_desk_slider(GuiIdx node, int16_t val, void *user)
{
    (void)node;
    (void)user;
    g_desk_slider_val = val;
}

static void on_desk_select(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_desk_select_idx = idx;
}

static void test_widgets_desktop(void)
{
    static const char *const choices[] = { "Alpha", "Beta", "Gamma" };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx chk = egui_add_node(&ctx, root, TAG_CHECKBOX, 0);
    egui_set_text(&ctx, chk, "Check");
    GuiIdx sw = egui_add_node(&ctx, root, TAG_SWITCH, 0);
    egui_set_text(&ctx, sw, "Toggle");
    GuiIdx row = egui_add_node(&ctx, root, TAG_BOX, CLS_ROW);
    GuiIdx r1 = egui_add_node(&ctx, row, TAG_RADIO, 0);
    GuiIdx r2 = egui_add_node(&ctx, row, TAG_RADIO, 0);
    egui_set_state(&ctx, r1, ST_CHECKED, true);
    GuiIdx div = egui_add_node(&ctx, root, TAG_DIVIDER, 0);
    GuiIdx prog = egui_add_node(&ctx, root, TAG_PROGRESS, 0);
    CHECK(egui_set_range(&ctx, prog, 0, 100, 50, 1));
    GuiIdx sld = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    CHECK(egui_set_range(&ctx, sld, 0, 100, 50, 10));
    egui_set_on_value_change(&ctx, sld, on_desk_slider);
    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, 0);
    CHECK(egui_select_set_options(&ctx, sel, choices, 3, 0));
    egui_select_set_on_change(&ctx, sel, on_desk_select);
    egui_layout(&ctx);

    CHECK(ctx.nodes[div].h == 1);
    CHECK(ctx.nodes[prog].w > 200);

    /* checkbox & radio mutual exclusion */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[chk].x + 6), (int16_t)(ctx.nodes[chk].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[chk].x + 6), (int16_t)(ctx.nodes[chk].y + 6), false);
    CHECK((ctx.nodes[chk].state & ST_CHECKED) != 0);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[r2].x + 6), (int16_t)(ctx.nodes[r2].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[r2].x + 6), (int16_t)(ctx.nodes[r2].y + 6), false);
    CHECK((ctx.nodes[r2].state & ST_CHECKED) != 0);
    CHECK((ctx.nodes[r1].state & ST_CHECKED) == 0);

    /* render switch OFF vs ON and verify knob white pixel shifts right */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    int16_t sw_y = (int16_t)(ctx.nodes[sw].y + ctx.nodes[sw].h / 2);
    CHECK(px_at(ctx.nodes[sw].x + 6, sw_y) == 0xFFFFFFFFu);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sw].x + 5), sw_y, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sw].x + 5), sw_y, false);
    CHECK((ctx.nodes[sw].state & ST_CHECKED) != 0);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(ctx.nodes[sw].x + 22, sw_y) == 0xFFFFFFFFu);

    /* slider drag continues tracking even if pointer drifts vertically */
    int16_t sld_x0 = (int16_t)(ctx.nodes[sld].x + 12);
    int16_t sld_y0 = (int16_t)(ctx.nodes[sld].y + ctx.nodes[sld].h / 2);
    egui_input_touch(&ctx, sld_x0, sld_y0, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sld].x + ctx.nodes[sld].w - 12),
                     (int16_t)(sld_y0 + 60), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sld].x + ctx.nodes[sld].w - 12),
                     (int16_t)(sld_y0 + 60), false);
    CHECK(egui_get_value(&ctx, sld) == 100 && g_desk_slider_val == 100);

    /* wheel over slider adjusts value */
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[sld].x + 20), sld_y0, 0, 36);
    CHECK(egui_get_value(&ctx, sld) == 90);

    /* select popup renders above siblings and selects option 2 via keyboard */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 8), (int16_t)(ctx.nodes[sel].y + 8), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 8), (int16_t)(ctx.nodes[sel].y + 8), false);
    CHECK(egui_has_open_popup(&ctx));
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_has_open_popup(&ctx));
    CHECK(egui_select_get_index(&ctx, sel) == 2 && g_desk_select_idx == 2);

    /* node removal cleanly releases range & select sidecar slots */
    egui_remove_node(&ctx, sld);
    egui_remove_node(&ctx, sel);
    CHECK(egui_get_value(&ctx, sld) == 0);
    CHECK(egui_select_get_index(&ctx, sel) == 0);
}

static void test_image_widget_desktop(void)
{
    static const uint32_t px8888[4] = { 0xFF2563EBu, 0x80FF0000u, 0x00000000u, 0xFF16A34Au };
    static const uint16_t px565[2] = { 0xF800u, 0x07E0u };
    static const uint8_t pxa8[2] = { 255u, 0u };
    const GuiImage im_argb = { 2u, 2u, EGUI_IMG_ARGB8888, 0u, px8888 };
    const GuiImage im_565 = { 2u, 1u, EGUI_IMG_RGB565, 0u, px565 };
    const GuiImage im_a8 = { 2u, 1u, EGUI_IMG_A8, 0u, pxa8 };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 240), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx n1 = egui_add_node(&ctx, root, TAG_IMAGE, 0);
    GuiIdx n2 = egui_add_node(&ctx, root, TAG_IMAGE, 0);
    GuiIdx n3 = egui_add_node(&ctx, root, TAG_IMAGE, 0);
    CHECK(egui_image_set(&ctx, n1, &im_argb));
    CHECK(egui_image_set(&ctx, n2, &im_565));
    CHECK(egui_image_set(&ctx, n3, &im_a8));

    egui_layout(&ctx);
    CHECK(ctx.nodes[n1].w == 2 && ctx.nodes[n1].h == 2);
    CHECK(ctx.nodes[n2].w == 2 && ctx.nodes[n2].h == 1);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(ctx.nodes[n1].x, ctx.nodes[n1].y) == 0xFF2563EBu);
    CHECK(px_at(ctx.nodes[n1].x + 1, ctx.nodes[n1].y + 1) == 0xFF16A34Au);
    /* semi-transparent red blended over light bg has stronger R channel than G/B */
    GuiColor half = px_at(ctx.nodes[n1].x + 1, ctx.nodes[n1].y);
    CHECK(((half >> 16) & 0xFFu) > ((half >> 8) & 0xFFu));

    /* RGB565 expands to full ARGB8888 */
    CHECK(px_at(ctx.nodes[n2].x, ctx.nodes[n2].y) == 0xFFFF0000u);
    CHECK(px_at(ctx.nodes[n2].x + 1, ctx.nodes[n2].y) == 0xFF00FF00u);

    /* A8 alpha 255 paints tint, alpha 0 leaves bg intact */
    CHECK(px_at(ctx.nodes[n3].x, ctx.nodes[n3].y) == 0xFFFFFFFFu);
    CHECK(px_at(ctx.nodes[n3].x + 1, ctx.nodes[n3].y) == px_at(0, 0));

    egui_remove_node(&ctx, n1);
    CHECK(egui_image_get(&ctx, n1) == NULL);
}

static void test_wrap_utf8_and_visible_desktop(void)
{
    static const CssProp wrap_props[] = {
        { PROP_WIDTH, 1, { .i16 = 100 } },
        { PROP_HEIGHT, 2, { .i16 = 0 } },
        { PROP_BG_COLOR, 3, { .u32 = 0xFFFFFFFFu } },
        { PROP_PAD, 0, { .i16 = 10 } },
        { PROP_WHITE_SPACE, 3, { .u16 = WHITE_SPACE_NORMAL } },
        { PROP_TEXT_COLOR, 3, { .u32 = 0xFF0F172Au } },
        { PROP_FONT_SIZE, 0, { .i16 = 14 } },
    };
    static const CssRule wrap_rules[] = {
        { (1u << 8) | 0u, TAG_BOX, 0, CLS_CARD, 0, 4 },
        { (1u << 8) | 1u, TAG_LABEL, 0, CLS_BODY, 0, 1 },
        { (1u << 8) | 2u, TAG_LABEL, 0, CLS_BODY, 4, 3 },
    };
    static const GuiStylesheet wrap_sheet = { wrap_rules, 3, wrap_props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(200, 300), &g_pc_light_sheet);
    egui_set_theme(&ctx, &wrap_sheet);
    egui_set_font(&ctx, &g_font_ui);
#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create(NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);
    egui_set_font_backend(&ctx, fb);
#endif

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0);
    GuiIdx card = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx lbl = egui_add_node(&ctx, card, TAG_LABEL, CLS_BODY);
    egui_set_text(&ctx, lbl,
                  "egui 支持中文自动折行以及 multi-word English wrapping inside cards.");

    egui_layout(&ctx);
    int16_t lh = egui_font_line_height(&ctx, 14);
    CHECK(ctx.nodes[lbl].w == 180);
    CHECK(ctx.nodes[lbl].h >= lh * 2 + 2);
    CHECK(ctx.nodes[card].h == ctx.nodes[lbl].h + 20);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    int line2_ink = 0;
    for (int y = ctx.nodes[lbl].y + lh + 2; y < ctx.nodes[lbl].y + ctx.nodes[lbl].h; y++) {
        for (int x = ctx.nodes[lbl].x; x < ctx.nodes[lbl].x + ctx.nodes[lbl].w; x++) {
            if (px_at(x, y) != 0xFFFFFFFFu && px_at(x, y) != 0u) line2_ink++;
        }
    }
    CHECK(line2_ink > 0);

    egui_set_visible(&ctx, card, false);
    egui_layout(&ctx);
    CHECK(ctx.nodes[card].h == 0 && ctx.nodes[lbl].h == 0);
    egui_set_visible(&ctx, card, true);
    egui_layout(&ctx);
    CHECK(ctx.nodes[card].h > lh * 2);

#ifdef EGUI_USE_FREETYPE
    egui_ft_destroy(ft);
#endif
}

static GuiIdx g_desk_closed_modal = EGUI_NULL_IDX;
static void on_desk_modal_close(GuiIdx m, void *user)
{
    (void)user;
    g_desk_closed_modal = m;
}

static void test_overlay_modal_tooltip_toast_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "Trigger");
    CHECK(egui_set_tooltip(&ctx, btn, "Helpful hint"));

    GuiIdx modal = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, modal, 240, 120);
    GuiIdx m_ok = egui_add_node(&ctx, modal, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, m_ok, "Confirm");

    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor base_bg = px_at(4, 4);

    /* hover -> tick 400ms -> tooltip paints non-bg pixels */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[btn].x + 8),
                            (int16_t)(ctx.nodes[btn].y + 8));
    (void)egui_tick(&ctx, EGUI_TOOLTIP_DELAY_MS);
    CHECK(ctx.tooltip_node == btn);
    GuiRect tip_r;
    CHECK(egui_tooltip_rect(&ctx, &tip_r));
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(tip_r.x1 + 8, tip_r.y1 + 6) != base_bg);

    /* open modal -> backdrop dims top-left pixel, focus inside modal */
    g_desk_closed_modal = EGUI_NULL_IDX;
    egui_modal_open(&ctx, modal, true, on_desk_modal_close);
    CHECK(egui_modal_is_open(&ctx));
    CHECK(ctx.nodes[modal].x == (480 - 240) / 2 && ctx.nodes[modal].y == (320 - 120) / 2);
    CHECK(ctx.tooltip_node == EGUI_NULL_IDX);
    CHECK(ctx.focused_node == m_ok);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(4, 4) != base_bg);

    /* click outside modal closes & restores focus */
    egui_input_touch(&ctx, 10, 10, true);
    egui_input_touch(&ctx, 10, 10, false);
    CHECK(!egui_modal_is_open(&ctx) && g_desk_closed_modal == modal);

    /* persistent toast (duration_ms=0) stays after tick, then hides explicitly */
    egui_toast_show(&ctx, "Notice message", EGUI_TOAST_INFO, 0u);
    CHECK(!egui_tick(&ctx, 5000u));
    CHECK(egui_toast_is_visible(&ctx));
    GuiRect tr;
    CHECK(egui_toast_rect(&ctx, &tr));
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(tr.x1 + 10, tr.y1 + 10) != base_bg);
    egui_toast_hide(&ctx);
    CHECK(!egui_toast_is_visible(&ctx));
}

static int16_t g_desk_spin_val;
static uint16_t g_desk_tab_idx;

static void on_desk_spin(GuiIdx node, int16_t v, void *user)
{
    (void)node;
    (void)user;
    g_desk_spin_val = v;
}

static void on_desk_tab(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_desk_tab_idx = idx;
}

static void test_tabs_and_spinbox_desktop(void)
{
    static const char *const labels[] = { "Overview", "Controls" };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    GuiIdx p0 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx p1 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx panels[2] = { p0, p1 };
    CHECK(egui_tabs_set_items(&ctx, tabs, labels, 2, 0));
    egui_tabs_set_panels(&ctx, tabs, panels, 2);
    egui_tabs_set_on_change(&ctx, tabs, on_desk_tab);

    GuiIdx spin = egui_add_node(&ctx, root, TAG_SPINBOX, 0);
    CHECK(egui_set_range(&ctx, spin, -10, 50, 15, 5));
    egui_set_text(&ctx, spin, "%");
    egui_set_on_value_change(&ctx, spin, on_desk_spin);

    egui_layout(&ctx);
    CHECK(ctx.nodes[tabs].w > 200 && ctx.nodes[tabs].h >= 34);
    CHECK(ctx.nodes[spin].w == 124 && ctx.nodes[spin].h == 32);

    /* hover second tab and click */
    int16_t t2_x = (int16_t)(ctx.nodes[tabs].x + ctx.nodes[tabs].w * 3 / 4);
    int16_t t2_y = (int16_t)(ctx.nodes[tabs].y + ctx.nodes[tabs].h / 2);
    egui_input_pointer_move(&ctx, t2_x, t2_y);
    CHECK(ctx.tabs[0].hover_tab == 1);
    egui_input_touch(&ctx, t2_x, t2_y, true);
    egui_input_touch(&ctx, t2_x, t2_y, false);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 1 && g_desk_tab_idx == 1);
    CHECK(!egui_is_visible(&ctx, p0) && egui_is_visible(&ctx, p1));

    /* spinbox '+' click, wheel up/down, and render pixels */
    g_desk_spin_val = 0;
    int16_t sx_plus = (int16_t)(ctx.nodes[spin].x + ctx.nodes[spin].w - 10);
    int16_t sy_mid = (int16_t)(ctx.nodes[spin].y + ctx.nodes[spin].h / 2);
    egui_input_pointer_move(&ctx, sx_plus, sy_mid);
    CHECK(ctx.spin_hover_part == 1);
    egui_input_touch(&ctx, sx_plus, sy_mid, true);
    egui_input_touch(&ctx, sx_plus, sy_mid, false);
    CHECK(egui_get_value(&ctx, spin) == 20 && g_desk_spin_val == 20);

    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[spin].x + 50), sy_mid, 0, -24);
    CHECK(egui_get_value(&ctx, spin) == 25);
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[spin].x + 50), sy_mid, 0, 24);
    CHECK(egui_get_value(&ctx, spin) == 20);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* active tab 1 bottom accent bar is primary blue #2563EB */
    CHECK(px_at(t2_x, ctx.nodes[tabs].y + ctx.nodes[tabs].h - 5) == 0xFF2563EBu);
}

static void desk_canvas_draw(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip, GuiRect bounds, void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    egui_draw_rrect(buf, stride, tile, clip, bounds, 8u, 0xFFF8FAFCu);
    egui_draw_rrect_border(buf, stride, tile, clip, bounds, 8u, 2u, 0xFF2563EBu);
    egui_draw_circle(buf, stride, tile, clip,
                     (int16_t)(bounds.x1 + 36), (int16_t)(bounds.y1 + 36), 14, 0xFF16A34Au, true);
    egui_draw_arc(buf, stride, tile, clip,
                  (int16_t)(bounds.x1 + 90), (int16_t)(bounds.y1 + 36), 18, 3u, -90, 180,
                  0xFFDC2626u);
}

static void test_canvas_and_spinner_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx cv = egui_add_node(&ctx, root, TAG_CANVAS, 0);
    egui_set_size(&ctx, cv, 180, 90);
    CHECK(egui_canvas_set_draw(&ctx, cv, desk_canvas_draw));
    GuiIdx sp = egui_add_node(&ctx, root, TAG_SPINNER, 0);

    egui_layout(&ctx);
    CHECK(ctx.nodes[sp].w == 28 && ctx.nodes[sp].h == 28);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CssComputed cv_st;
    egui_resolve_style(&ctx, &ctx.nodes[cv], &cv_st);
    int16_t cv_in = (int16_t)(cv_st.pad + cv_st.border_w);
    int16_t cx0 = (int16_t)(ctx.nodes[cv].x + cv_in);
    int16_t cy0 = (int16_t)(ctx.nodes[cv].y + cv_in);
    CHECK(px_at(cx0, cy0 + 20) == 0xFF2563EBu);
    CHECK(px_at(cx0 + 36, cy0 + 36) == 0xFF16A34Au);
    CHECK(px_at(cx0 + 90, cy0 + 36 - 18) == 0xFFDC2626u); /* -90 deg = top */
    CHECK(px_at(cx0 + 90 + 18, cy0 + 36) == 0xFFDC2626u); /* 0 deg = right */
    CHECK(px_at(cx0 + 90, cy0 + 36 + 18) == 0xFFDC2626u); /* 90 deg = bottom */

    GuiColor sp_top_before = px_at(ctx.nodes[sp].x + 14, ctx.nodes[sp].y + 2);
    CHECK(egui_tick(&ctx, 450u));
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor sp_top_after = px_at(ctx.nodes[sp].x + 14, ctx.nodes[sp].y + 2);
    CHECK(sp_top_before != sp_top_after || ctx.anim_ms == 450u);
}

static uint32_t g_desk_list_calls;
static uint32_t g_desk_list_sel;

static void desk_list_cell(GuiIdx node, uint32_t row, uint8_t col,
                           char *buf, uint16_t cap, void *user)
{
    (void)node;
    (void)user;
    g_desk_list_calls++;
    if (col == 0u) snprintf(buf, cap, "%04lu", (unsigned long)row);
    else if (col == 1u) snprintf(buf, cap, "Module_%lu", (unsigned long)row);
    else snprintf(buf, cap, (row % 2u == 0u) ? "OK" : "IDLE");
}

static void on_desk_list_sel(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    g_desk_list_sel = row;
}

static void test_virtual_list_desktop(void)
{
    static const char *const hdrs[3] = { "ID", "Name", "State" };
    static const uint16_t cols[3] = { 64u, 0u, 80u };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 380, 200);
    CHECK(egui_list_configure(&ctx, list, 5000u, 28, desk_list_cell));
    CHECK(egui_list_set_columns(&ctx, list, 3u, hdrs, cols, 30));
    egui_list_set_callbacks(&ctx, list, on_desk_list_sel, NULL);

    egui_layout(&ctx);
    GuiRect body;
    int32_t max_s = 0;
    CHECK(egui_list_viewport(&ctx, list, &body, &max_s));
    CHECK(max_s > 100000);

    g_desk_list_calls = 0u;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_desk_list_calls > 0u && g_desk_list_calls < 80u);

    /* wheel scrolls virtual list smoothly */
    egui_input_wheel(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 40), 0, 56);
    CHECK(egui_list_get_scroll(&ctx, list) == 56);

    /* hover & click row after scrolling */
    egui_input_pointer_move(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 10));
    CHECK(ctx.lists[0].hover_row == 2);
    g_desk_list_sel = 0u;
    egui_input_touch(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 10), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 10), false);
    CHECK(egui_list_get_selected(&ctx, list) == 2 && g_desk_list_sel == 2u);
}

static int g_desk_menu_sel;
static GuiIdx g_desk_ctx_hit;

static void on_desk_menu(uint16_t index, void *user)
{
    (void)user;
    g_desk_menu_sel = (int)index;
}

static void on_desk_ctx_menu(GuiIdx hit, int16_t x, int16_t y, void *user)
{
    (void)x;
    (void)y;
    (void)user;
    g_desk_ctx_hit = hit;
}

static void test_scrollbar_menu_and_drag_select_desktop(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 300} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 300} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 120} },
        { PROP_OVERFLOW, UNIT_RAW, {.u16 = OVERFLOW_AUTO} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_COL} },
        { PROP_PAD, UNIT_PX, {.u16 = 4} },
        { PROP_GAP, UNIT_PX, {.u16 = 4} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 160} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 40} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF2563EBu} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 6 },
        { 0x0102u, TAG_BTN, 0u, 0x00000004u, 9, 3 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x1u);
    GuiIdx sc = egui_add_node(&ctx, root, TAG_BOX, 0x2u);
    for (int i = 0; i < 6; i++) (void)egui_add_node(&ctx, sc, TAG_BTN, 0x4u);
    egui_layout(&ctx);

    GuiRect tr, th;
    int32_t ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, sc, &tr, &th, &ms));
    CHECK(ms == 148);
    int16_t sbx = (int16_t)((tr.x1 + tr.x2) / 2);
    egui_input_pointer_move(&ctx, sbx, (int16_t)(th.y1 + 2));
    CHECK(ctx.sb_hover_node == sc);
    egui_input_touch(&ctx, sbx, (int16_t)(th.y1 + 2), true);
    egui_input_pointer_move(&ctx, sbx, (int16_t)(th.y1 + 2 + (tr.y2 - th.y2)));
    egui_input_touch(&ctx, sbx, (int16_t)(th.y1 + 2 + (tr.y2 - th.y2)), false);
    CHECK(ctx.nodes[sc].scroll_y == 148);

    /* context menu open, clamp, pixel render, click select */
    static const GuiMenuItem mitems[3] = {
        { .label = "Refresh", .flags = 0u },
        { .label = "", .flags = EGUI_MENU_SEPARATOR },
        { .label = "Reset", .flags = 0u },
    };
    g_desk_ctx_hit = EGUI_NULL_IDX;
    egui_set_on_context_menu(&ctx, on_desk_ctx_menu);
    egui_input_context_menu(&ctx, 50, 50);
    CHECK(g_desk_ctx_hit != EGUI_NULL_IDX);

    g_desk_menu_sel = -1;
    egui_menu_open(&ctx, 470, 310, mitems, 3u, on_desk_menu);
    GuiRect mr;
    CHECK(egui_menu_rect(&ctx, &mr));
    CHECK(mr.x2 < 480 && mr.y2 < 320);
    egui_input_pointer_move(&ctx, (int16_t)(mr.x1 + 20), (int16_t)(mr.y1 + 12));
    CHECK(ctx.menu.hover_item == 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* menu top-left border is slate #CBD5E1 */
    CHECK(px_at(mr.x1, mr.y1 + 10) == 0xFFCBD5E1u);
    egui_input_touch(&ctx, (int16_t)(mr.x1 + 20), (int16_t)(mr.y1 + 12), true);
    egui_input_touch(&ctx, (int16_t)(mr.x1 + 20), (int16_t)(mr.y1 + 12), false);
    CHECK(!egui_menu_is_open(&ctx) && g_desk_menu_sel == 0);

    /* mouse drag text selection on TAG_INPUT */
    GuiCtx ictx;
    egui_init(&ictx, make_hal(480, 200), &g_pc_light_sheet);
    egui_set_font(&ictx, &g_font_ui);
    GuiIdx iroot = egui_add_node(&ictx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx inp = egui_add_node(&ictx, iroot, TAG_INPUT, CLS_SEARCH);
    char ibuf[32] = "HelloWorld";
    CHECK(egui_input_bind(&ictx, inp, ibuf, sizeof(ibuf), NULL));
    egui_layout(&ictx);
    int16_t iy = (int16_t)(ictx.nodes[inp].y + ictx.nodes[inp].h / 2);
    int16_t x_start = (int16_t)(ictx.nodes[inp].x + 10);
    int16_t x_end = (int16_t)(ictx.nodes[inp].x + 58);
    egui_input_touch(&ictx, x_start, iy, true);
    egui_input_touch(&ictx, x_end, iy, true);
    egui_input_touch(&ictx, x_end, iy, false);
    uint16_t sel_s = 0u, sel_e = 0u;
    CHECK(egui_input_get_selection(&ictx, inp, &sel_s, &sel_e));
    CHECK(sel_s == 0u && sel_e >= 4u && sel_e <= 10u);
}

static void noop_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
}

static void test_extended_cursors_and_h_scrollbar(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 24} },
        { PROP_CURSOR, UNIT_RAW, {.u16 = EGUI_CURSOR_RESIZE_H} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 24} },
        { PROP_CURSOR, UNIT_RAW, {.u16 = EGUI_CURSOR_RESIZE_V} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 24} },
        { PROP_CURSOR, UNIT_RAW, {.u16 = EGUI_CURSOR_GRAB} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 24} },
        { PROP_CURSOR, UNIT_RAW, {.u16 = EGUI_CURSOR_NOT_ALLOWED} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 160} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 100} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_OVERFLOW, UNIT_RAW, {.u16 = OVERFLOW_AUTO} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFF1F5F9u} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 120} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 160} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF2563EBu} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 3 },
        { 0x0102u, TAG_BOX, 0u, 0x00000004u, 6, 3 },
        { 0x0103u, TAG_BOX, 0u, 0x00000008u, 9, 3 },
        { 0x0104u, TAG_BTN, 0u, 0x00000010u, 12, 3 },
        { 0x0105u, TAG_BOX, 0u, 0x00000020u, 15, 7 },
        { 0x0106u, TAG_BOX, 0u, 0x00000040u, 22, 3 },
    };
    static const GuiStylesheet sheet = { rules, 7, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 300), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    GuiIdx h = egui_add_node(&ctx, root, TAG_BOX, 0x02u);
    GuiIdx v = egui_add_node(&ctx, root, TAG_BOX, 0x04u);
    GuiIdx g = egui_add_node(&ctx, root, TAG_BOX, 0x08u);
    GuiIdx na = egui_add_node(&ctx, root, TAG_BTN, 0x10u);
    egui_set_state(&ctx, na, ST_DISABLED, true);

    GuiIdx sc = egui_add_node(&ctx, root, TAG_BOX, 0x20u);
    for (int i = 0; i < 3; i++) egui_add_node(&ctx, sc, TAG_BOX, 0x40u);
    egui_layout(&ctx);

    egui_set_on_click(&ctx, h, noop_click);
    egui_set_on_click(&ctx, v, noop_click);
    egui_set_on_click(&ctx, g, noop_click);

    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[h].x + 5), (int16_t)(ctx.nodes[h].y + 5));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[v].x + 5), (int16_t)(ctx.nodes[v].y + 5));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_V);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[g].x + 5), (int16_t)(ctx.nodes[g].y + 5));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_GRAB);
    ctx.hovered_node = na;
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_NOT_ALLOWED);
    egui_input_pointer_leave(&ctx);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);

    /* Both V and H scrollbars active -> tracks must not overlap at bottom-right corner */
    GuiRect vtr, vth, htr, hth;
    int32_t vms = 0, hms = 0;
    CHECK(egui_scrollbar_rects(&ctx, sc, &vtr, &vth, &vms));
    CHECK(egui_scrollbar_h_rects(&ctx, sc, &htr, &hth, &hms));
    CHECK(vms > 0 && hms > 0);
    CHECK(vtr.y2 < htr.y1);
    CHECK(htr.x2 < vtr.x1);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* horizontal thumb painted inside thumb rect (alpha-blended onto slate bg) */
    CHECK(px_at((hth.x1 + hth.x2) / 2, hth.y1 + 2) != 0xFFF1F5F9u);

    /* drag horizontal thumb to the right end */
    int16_t sby = (int16_t)((htr.y1 + htr.y2) / 2);
    int16_t start_x = (int16_t)(hth.x1 + 2);
    egui_input_touch(&ctx, start_x, sby, true);
    CHECK(ctx.sb_drag_node == sc && ctx.sb_drag_axis == 1u);
    egui_input_pointer_move(&ctx, (int16_t)(start_x + (htr.x2 - hth.x2)), sby);
    egui_input_touch(&ctx, (int16_t)(start_x + (htr.x2 - hth.x2)), sby, false);
    CHECK(ctx.sb_drag_node == EGUI_NULL_IDX);
    CHECK(ctx.nodes[sc].scroll_x == hms);

    /* click track near left end jumps scroll back left */
    egui_input_touch(&ctx, (int16_t)(htr.x1 + 1), sby, true);
    egui_input_touch(&ctx, (int16_t)(htr.x1 + 1), sby, false);
    CHECK(ctx.nodes[sc].scroll_x < hms / 2);
}

static void on_desk_anim_step(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)ctx;
    (void)node;
    int32_t *out = (int32_t *)user;
    if (out) *out = val;
}

static void test_anim_and_flex_wrap_desktop(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 120} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 70} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_FLEX_WRAP, UNIT_RAW, {.u16 = FLEX_WRAP} },
        { PROP_OVERFLOW, UNIT_RAW, {.u16 = OVERFLOW_AUTO} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 50} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 30} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF2563EBu} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 7 },
        { 0x0102u, TAG_BTN, 0u, 0x00000004u, 10, 3 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 240), &sheet);
    int32_t anim_val = 0;
    egui_set_user_data(&ctx, &anim_val);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    GuiIdx wrap = egui_add_node(&ctx, root, TAG_BOX, 0x02u);
    for (int i = 0; i < 6; i++) egui_add_node(&ctx, wrap, TAG_BTN, 0x04u);
    egui_layout(&ctx);

    /* inner_w = 112 -> 2 items/row (50+4+50=104), 3 rows -> content_h = 3*30 + 2*4 = 98 > inner_h (62) */
    CHECK(ctx.nodes[wrap].content_w == 104);
    CHECK(ctx.nodes[wrap].content_h == 98);
    GuiRect vtr, vth;
    int32_t vms = 0;
    CHECK(egui_scrollbar_rects(&ctx, wrap, &vtr, &vth, &vms));
    CHECK(vms == 36);
    egui_input_wheel(&ctx, 20, 20, 0, 100);
    CHECK(ctx.nodes[wrap].scroll_y == 36);

    CHECK(egui_anim_start(&ctx, wrap, 1u, 0, 36, 100u, EGUI_EASE_OUT_QUAD,
                          on_desk_anim_step, NULL));
    CHECK(egui_tick(&ctx, 50u));
    CHECK(anim_val > 18 && anim_val < 36);
    CHECK(!egui_tick(&ctx, 60u));
    CHECK(anim_val == 36);
}

static bool desk_digits_only(uint32_t cp, void *user)
{
    (void)user;
    return cp >= '0' && cp <= '9';
}

static void test_input_password_readonly_filter_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 200), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, CLS_SEARCH);
    char buf[32] = { 0 };
    CHECK(egui_input_bind(&ctx, inp, buf, sizeof(buf), "Code"));
    egui_input_set_flags(&ctx, inp, EGUI_INPUT_PASSWORD);
    egui_input_set_filter(&ctx, inp, desk_digits_only);
    egui_layout(&ctx);

    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == inp);
    egui_input_text(&ctx, "a1b2c3");
    CHECK(strcmp(buf, "123") == 0);

    /* capture masked framebuffer, then unmask and verify rendered glyphs change */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    int mid_y = ctx.nodes[inp].y + ctx.nodes[inp].h / 2;
    GuiColor masked_row[40];
    for (int i = 0; i < 40; i++) masked_row[i] = px_at(ctx.nodes[inp].x + 6 + i, mid_y);

    egui_input_set_flags(&ctx, inp, EGUI_INPUT_READONLY);
    egui_input_text(&ctx, "9");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(strcmp(buf, "123") == 0);

    egui_render_frame(&ctx, g_tile_ptrs);
    int diffs = 0;
    for (int i = 0; i < 40; i++) {
        if (px_at(ctx.nodes[inp].x + 6 + i, mid_y) != masked_row[i]) diffs++;
    }
    CHECK(diffs > 0);
}

static int g_desk_hdr_clicks;
static uint8_t g_desk_hdr_col;

static void on_desk_hdr_click(GuiIdx node, uint8_t col, void *user)
{
    (void)node;
    (void)user;
    g_desk_hdr_clicks++;
    g_desk_hdr_col = col;
}

static bool on_desk_draw_cell(const GuiCtx *ctx, GuiIdx node, uint32_t row, uint8_t col,
                              GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, GuiRect cell_rect, bool selected, void *user)
{
    (void)ctx;
    (void)node;
    (void)selected;
    (void)user;
    if (row == 1u && col == 1u) {
        egui_draw_rect(buf, stride, tile, clip, cell_rect, 0xFF10B981u);
        return true;
    }
    return false;
}

static void test_list_enhancements_desktop(void)
{
    static const char *const hdrs[3] = { "ColA", "ColB", "ColC" };
    static const uint16_t widths[3] = { 80u, 100u, 0u };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 260), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 320, 200);
    CHECK(egui_list_configure(&ctx, list, 10u, 24, desk_list_cell));
    CHECK(egui_list_set_columns(&ctx, list, 3u, hdrs, widths, 28));
    egui_list_set_on_header_click(&ctx, list, on_desk_hdr_click);
    egui_list_set_draw_cell(&ctx, list, on_desk_draw_cell);
    egui_layout(&ctx);

    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    int16_t div0_x = (int16_t)(cx[0] + cw[0]);
    int16_t hy = (int16_t)(ctx.nodes[list].y + 12);

    /* hovering divider yields EGUI_CURSOR_RESIZE_H */
    egui_input_pointer_move(&ctx, div0_x, hy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);

    /* drag divider right by +40 px -> col 0 widens to 120 */
    egui_input_touch(&ctx, div0_x, hy, true);
    egui_input_pointer_move(&ctx, (int16_t)(div0_x + 40), hy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);
    egui_input_touch(&ctx, (int16_t)(div0_x + 40), hy, false);
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cw[0] == 120);

    /* dragging far left clamps at 24px minimum */
    div0_x = (int16_t)(cx[0] + cw[0]);
    egui_input_touch(&ctx, div0_x, hy, true);
    egui_input_pointer_move(&ctx, (int16_t)(div0_x - 200), hy);
    egui_input_touch(&ctx, (int16_t)(div0_x - 200), hy, false);
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 3u);
    CHECK(cw[0] == 24);

    /* disable resizable -> no RESIZE_H cursor, clicking header fires on_header_click */
    egui_list_set_resizable(&ctx, list, false);
    egui_input_pointer_move(&ctx, (int16_t)(cx[0] + cw[0]), hy);
    CHECK(egui_get_cursor(&ctx) != EGUI_CURSOR_RESIZE_H);
    g_desk_hdr_clicks = 0;
    egui_input_touch(&ctx, (int16_t)(cx[1] + 15), hy, true);
    egui_input_touch(&ctx, (int16_t)(cx[1] + 15), hy, false);
    CHECK(g_desk_hdr_clicks == 1 && g_desk_hdr_col == 1u);

    egui_list_set_sort(&ctx, list, 1, EGUI_SORT_DESC);
    egui_list_set_multi_select(&ctx, list, true);
    egui_list_toggle_row_selected(&ctx, list, 1u);
    egui_list_toggle_row_selected(&ctx, list, 3u);
    CHECK(egui_list_get_selected_count(&ctx, list) == 2u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect body;
    CHECK(egui_list_viewport(&ctx, list, &body, NULL));
    CHECK(px_at((int)(cx[1] + 10), (int)(body.y1 + 24 + 5)) == 0xFF10B981u);
}

static int g_desk_tab_closes;
static uint16_t g_desk_tab_closed_idx;

static void on_desk_tab_close(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_desk_tab_closes++;
    g_desk_tab_closed_idx = index;
}

static void test_tabs_enhancements_desktop(void)
{
    static const char *const labels[6] = {
        "Home", "Metrics", "Network", "Storage", "Security", "Logs"
    };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 260), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    egui_set_size(&ctx, tabs, 220, 34);
    CHECK(egui_tabs_set_items(&ctx, tabs, labels, 6u, 0u));
    egui_tabs_set_flags(&ctx, tabs, EGUI_TABS_CLOSABLE | EGUI_TABS_SCROLLABLE);
    egui_tabs_set_on_close(&ctx, tabs, on_desk_tab_close);
    egui_layout(&ctx);

    GuiRect vp, prev_r, next_r, t0, c0;
    int16_t max_s = 0;
    CHECK(egui_tabs_scroll_info(&ctx, tabs, &vp, &prev_r, &next_r, &max_s));
    CHECK(max_s > 0);
    CHECK(egui_tabs_item_rect(&ctx, tabs, 0u, &t0, &c0));
    CHECK(c0.x1 <= c0.x2);

    /* hover close button -> hover_close updated, click triggers on_close */
    egui_input_pointer_move(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2));
    g_desk_tab_closes = 0;
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), false);
    CHECK(g_desk_tab_closes == 1 && g_desk_tab_closed_idx == 0u);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 0u);

    /* mouse wheel over scrollable tabs updates scroll_offset */
    egui_input_wheel(&ctx, (int16_t)((vp.x1 + vp.x2) / 2), (int16_t)((vp.y1 + vp.y2) / 2), 0, 50);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) == 50);

    /* programmatic set_active on last tab auto-scrolls it into view */
    egui_tabs_set_active(&ctx, tabs, 5u);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) > 50);

    /* vertical closable tabs render & hit-test cleanly */
    GuiIdx vtabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    egui_set_size(&ctx, vtabs, 140, 120);
    CHECK(egui_tabs_set_items(&ctx, vtabs, labels, 4u, 2u));
    egui_tabs_set_flags(&ctx, vtabs, EGUI_TABS_VERTICAL | EGUI_TABS_CLOSABLE);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect vt2, vc2;
    CHECK(egui_tabs_item_rect(&ctx, vtabs, 2u, &vt2, &vc2));
    CHECK(px_at((int)(vt2.x1 + 3), (int)((vt2.y1 + vt2.y2) / 2)) == 0xFF2563EBu);
}

static int g_desk_mb_picks;
static uint16_t g_desk_mb_menu;
static uint8_t g_desk_mb_depth;
static uint16_t g_desk_mb_path[EGUI_MENU_MAX_DEPTH];

static void on_desk_menubar_pick(GuiIdx node, uint16_t menu_idx,
                                 const uint16_t *path, uint8_t depth, void *user)
{
    (void)node;
    (void)user;
    g_desk_mb_picks++;
    g_desk_mb_menu = menu_idx;
    g_desk_mb_depth = depth;
    for (uint8_t i = 0u; i < depth && i < EGUI_MENU_MAX_DEPTH; i++) g_desk_mb_path[i] = path[i];
}

static void test_menubar_and_cascading_desktop(void)
{
    static const GuiMenuItem depth2[2] = {
        { .label = "UTF-8", .flags = EGUI_MENU_CHECKED, .shortcut = "U" },
        { .label = "ASCII", .flags = 0u },
    };
    static const GuiMenuItem depth1[2] = {
        { .label = "Encoding", .flags = 0u, .submenu = depth2, .submenu_count = 2u },
        { .label = "Close", .flags = 0u, .shortcut = "Ctrl+W" },
    };
    static const GuiMenuItem file_items[2] = {
        { .label = "Open", .flags = 0u, .shortcut = "Ctrl+O" },
        { .label = "Prefs", .flags = 0u, .submenu = depth1, .submenu_count = 2u },
    };
    static const GuiMenuItem edit_items[2] = {
        { .label = "Undo", .flags = 0u, .shortcut = "Ctrl+Z" },
        { .label = "Redo", .flags = EGUI_MENU_DISABLED, .shortcut = "Ctrl+Y" },
    };
    static const GuiMenubarMenu bar[2] = {
        { "File", file_items, 2u },
        { "Edit", edit_items, 2u },
    };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 280), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx mb = egui_add_node(&ctx, root, TAG_MENUBAR, 0);
    CHECK(egui_menubar_set_menus(&ctx, mb, bar, 2u, on_desk_menubar_pick));
    egui_layout(&ctx);

    GuiRect r0, r1;
    CHECK(egui_menubar_item_rect(&ctx, mb, 0u, &r0));
    CHECK(egui_menubar_item_rect(&ctx, mb, 1u, &r1));
    egui_input_touch(&ctx, (int16_t)((r0.x1 + r0.x2) / 2), (int16_t)((r0.y1 + r0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r0.x1 + r0.x2) / 2), (int16_t)((r0.y1 + r0.y2) / 2), false);
    CHECK(egui_menu_is_open(&ctx));

    /* hover over "Prefs" -> opens depth 1 submenu */
    GuiRect m0, m1, m2;
    CHECK(egui_menu_level_rect(&ctx, 0u, &m0));
    egui_input_pointer_move(&ctx, (int16_t)(m0.x1 + 20), (int16_t)(m0.y1 + 4 + 26 + 10));
    CHECK(egui_menu_depth(&ctx) == 2u);
    CHECK(egui_menu_level_rect(&ctx, 1u, &m1));

    /* hover over "Encoding" in depth 1 -> opens depth 2 submenu */
    egui_input_pointer_move(&ctx, (int16_t)(m1.x1 + 20), (int16_t)(m1.y1 + 14));
    CHECK(egui_menu_depth(&ctx) == 3u);
    CHECK(egui_menu_level_rect(&ctx, 2u, &m2));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* click "UTF-8" in level 2 -> closes menu & fires path [1, 0, 0] */
    g_desk_mb_picks = 0;
    egui_input_touch(&ctx, (int16_t)(m2.x1 + 20), (int16_t)(m2.y1 + 14), true);
    egui_input_touch(&ctx, (int16_t)(m2.x1 + 20), (int16_t)(m2.y1 + 14), false);
    CHECK(!egui_menu_is_open(&ctx));
    CHECK(g_desk_mb_picks == 1 && g_desk_mb_menu == 0u && g_desk_mb_depth == 3u);
    CHECK(g_desk_mb_path[0] == 1u && g_desk_mb_path[1] == 0u && g_desk_mb_path[2] == 0u);

    /* right-edge flip check for submenu opened near screen_w */
    egui_menu_open(&ctx, 460, 20, file_items, 2u, NULL);
    GuiRect rm0, rm1;
    CHECK(egui_menu_level_rect(&ctx, 0u, &rm0));
    egui_input_pointer_move(&ctx, (int16_t)(rm0.x1 + 20), (int16_t)(rm0.y1 + 4 + 26 + 10));
    CHECK(egui_menu_level_rect(&ctx, 1u, &rm1));
    CHECK(rm1.x2 <= rm0.x1 + 2);
    egui_menu_close(&ctx);
}

static int g_desk_split_changes;

static void on_desk_split_change(GuiIdx node, int16_t ratio, void *user)
{
    (void)node;
    (void)ratio;
    (void)user;
    g_desk_split_changes++;
}

static void test_splitter_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    /* Horizontal outer splitter (406 x 300) containing left pane and right vertical splitter */
    GuiIdx hsp = egui_add_node(&ctx, root, TAG_SPLITTER, 0);
    egui_set_size(&ctx, hsp, 406, 300);
    CHECK(egui_splitter_configure(&ctx, hsp, EGUI_SPLIT_HORIZONTAL, 500));
    egui_splitter_set_sash_size(&ctx, hsp, 6);
    egui_splitter_set_min_sizes(&ctx, hsp, 60, 60);

    GuiIdx left_pane = egui_add_node(&ctx, hsp, TAG_BOX, 0);
    GuiIdx vsp = egui_add_node(&ctx, hsp, TAG_SPLITTER, 0);
    CHECK(egui_splitter_configure(&ctx, vsp, EGUI_SPLIT_VERTICAL, 500));
    egui_splitter_set_sash_size(&ctx, vsp, 6);
    egui_splitter_set_min_sizes(&ctx, vsp, 40, 40);
    egui_splitter_set_on_change(&ctx, vsp, on_desk_split_change);

    GuiIdx top_pane = egui_add_node(&ctx, vsp, TAG_BOX, 0);
    GuiIdx bot_pane = egui_add_node(&ctx, vsp, TAG_BOX, 0);
    egui_layout(&ctx);

    CHECK(ctx.nodes[left_pane].w == 200);
    CHECK(ctx.nodes[vsp].w == 200 && ctx.nodes[vsp].h == 300);
    /* 300 - 6 = 294 -> 147 / 147 */
    CHECK(ctx.nodes[top_pane].h == 147 && ctx.nodes[bot_pane].h == 147);

    GuiRect hsash, vsash;
    CHECK(egui_splitter_sash_rect(&ctx, hsp, &hsash));
    CHECK(egui_splitter_sash_rect(&ctx, vsp, &vsash));

    /* Hovering horizontal sash yields EGUI_CURSOR_RESIZE_H */
    egui_input_pointer_move(&ctx, (int16_t)(hsash.x1 + 2), (int16_t)(hsash.y1 + 20));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_H);

    /* Hovering nested vertical sash yields EGUI_CURSOR_RESIZE_V */
    egui_input_pointer_move(&ctx, (int16_t)(vsash.x1 + 20), (int16_t)(vsash.y1 + 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_V);

    /* Drag vertical sash up by 50px -> top_pane shrinks */
    g_desk_split_changes = 0;
    int16_t vx = (int16_t)(vsash.x1 + 20);
    int16_t vy0 = (int16_t)(vsash.y1 + 2);
    egui_input_touch(&ctx, vx, vy0, true);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_RESIZE_V);
    egui_input_touch(&ctx, vx, (int16_t)(vy0 - 50), true);
    egui_input_touch(&ctx, vx, (int16_t)(vy0 - 50), false);
    CHECK(g_desk_split_changes >= 1);
    CHECK(ctx.nodes[top_pane].h == 97 && ctx.nodes[bot_pane].h == 197);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(vsash.x1 + 4, (int16_t)(ctx.nodes[top_pane].y + ctx.nodes[top_pane].h + 1)) != 0u);
}

static void test_accordion_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx acc = egui_add_node(&ctx, root, TAG_ACCORDION, 0);
    egui_accordion_set_header_height(&ctx, acc, 30);
    egui_accordion_set_flags(&ctx, acc, EGUI_ACCORDION_MULTI);

    GuiIdx p0 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p0, 240, 50);
    GuiIdx p1 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p1, 240, 60);
    GuiIdx btn = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn, "Inspect");
    egui_set_size(&ctx, btn, 80, 28);

    static const char *const titles[2] = { "Layer A", "Layer B" };
    GuiIdx panels[2] = { p0, p1 };
    CHECK(egui_accordion_set_sections(&ctx, acc, titles, panels, 2u));
    egui_accordion_set_expanded(&ctx, acc, 1u, true);
    egui_layout(&ctx);

    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(ctx.nodes[acc].h == 170);

    GuiRect h0, h1;
    CHECK(egui_accordion_header_rect(&ctx, acc, 0u, &h0));
    CHECK(egui_accordion_header_rect(&ctx, acc, 1u, &h1));
    CHECK(h1.y1 == h0.y1 + 30 + 50);

    /* Hovering header yields EGUI_CURSOR_POINTER; hovering empty panel yields EGUI_CURSOR_DEFAULT */
    egui_input_pointer_move(&ctx, (int16_t)(h0.x1 + 20), (int16_t)(h0.y1 + 15));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[p0].x + 200), (int16_t)(ctx.nodes[p0].y + 40));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);

    /* Hovering child button inside panel yields EGUI_CURSOR_POINTER */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[btn].x + 10), (int16_t)(ctx.nodes[btn].y + 10));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Clearing MULTI flag collapses extra sections down to lowest expanded bit (0) */
    egui_accordion_set_flags(&ctx, acc, 0u);
    egui_layout(&ctx);
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(ctx.nodes[acc].h == 110);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(h0.x1 + 4, h0.y1 + 15) == 0xFFE2E8F0u);
}

static void test_tree_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0);
    egui_set_size(&ctx, tr, 240, 110); /* 4 rows * 26 = 104 < body -> 8 items scrolls */

    GuiTreeItem items[8] = {
        { "Workspace", 0u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED },
        { "include", 1u, EGUI_TREE_EXPANDED },
        { "egui.h", 2u, 0u },
        { "locked", 2u, EGUI_TREE_DISABLED },
        { "src", 1u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED },
        { "core.c", 2u, 0u },
        { "tree.c", 2u, 0u },
        { "README.md", 0u, 0u }
    };
    CHECK(egui_tree_set_items(&ctx, tr, items, 8u));
    egui_tree_set_row_height(&ctx, tr, 26);
    egui_layout(&ctx);

    /* Disabled item (index 3) cannot be selected by click or keyboard */
    egui_tree_set_selected(&ctx, tr, 2);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    /* wait: let's focus via touch on row 2 first, then DOWN should skip disabled row 3 -> land on 4 */
    GuiRect r2, c2, r3, c3;
    CHECK(egui_tree_item_rect(&ctx, tr, 2u, &r2, &c2));
    egui_input_touch(&ctx, (int16_t)(c2.x2 + 12), (int16_t)((r2.y1 + r2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(c2.x2 + 12), (int16_t)((r2.y1 + r2.y2) / 2), false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 2);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 4);

    /* Touch on disabled row 3 leaves selection unchanged */
    CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    egui_input_touch(&ctx, (int16_t)(c3.x2 + 12), (int16_t)((r3.y1 + r3.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(c3.x2 + 12), (int16_t)((r3.y1 + r3.y2) / 2), false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 4);

    /* Wheel scroll down advances scroll_y by 40 */
    int32_t s_before = egui_tree_get_scroll(&ctx, tr);
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[tr].x + 20), (int16_t)(ctx.nodes[tr].y + 20), 0, 40);
    CHECK(egui_tree_get_scroll(&ctx, tr) == s_before + 40);

    /* Scrollbar drag sets scroll_y to max */
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, tr, &sb_tr, &sb_th, &sb_ms) && sb_ms > 0);
    egui_input_touch(&ctx, sb_th.x1, sb_th.y1, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, false);
    CHECK(egui_tree_get_scroll(&ctx, tr) == sb_ms);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect r4, c4;
    CHECK(egui_tree_item_rect(&ctx, tr, 4u, &r4, &c4));
    CHECK(px_at(r4.x1 + 3, (int16_t)((r4.y1 + r4.y2) / 2)) == 0xFFDBEAFEu);
}

static void test_textarea_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 240, 80);

    char buf[512] = "Row1\nRow2\nRow3\nRow4\nRow5\nRow6\nRow7";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), "Type..."));
    egui_layout(&ctx);

    GuiRect body;
    int32_t max_s = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &max_s) && max_s > 0);

    /* Hovering textarea body yields EGUI_CURSOR_TEXT */
    egui_input_pointer_move(&ctx, (int16_t)(body.x1 + 20), (int16_t)(body.y1 + 10));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);

    /* Click to focus & verify IME rect is inside body */
    egui_input_touch(&ctx, (int16_t)(body.x1 + 10), (int16_t)(body.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 10), (int16_t)(body.y1 + 6), false);
    GuiRect ime_r;
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    CHECK(ime_r.x1 >= body.x1 && ime_r.y1 >= body.y1);

    /* UTF-8 multi-byte insertion & backspace */
    egui_textarea_set_caret(&ctx, ta, 0u);
    egui_input_text(&ctx, "\xE4\xB8\xAD\xE6\x96\x87");
    CHECK(egui_textarea_get_caret(&ctx, ta) == 6u);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 3u);

    /* NOWRAP disables soft-wrapping for long single lines */
    egui_textarea_set_text(&ctx, ta,
        "this is a very long single line that would normally wrap across multiple rows in 240px width");
    int32_t wrap_ms = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &wrap_ms));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_NOWRAP);
    int32_t nowrap_ms = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &nowrap_ms));
    CHECK(nowrap_ms == 0 && wrap_ms >= nowrap_ms);

    /* Wheel scroll + scrollbar drag on multi-line content */
    egui_textarea_set_flags(&ctx, ta, 0u);
    egui_textarea_set_text(&ctx, ta, "1\n2\n3\n4\n5\n6\n7\n8\n9\n10");
    egui_textarea_set_scroll(&ctx, ta, 0);
    egui_input_wheel(&ctx, (int16_t)(body.x1 + 20), (int16_t)(body.y1 + 20), 0, 30);
    CHECK(egui_textarea_get_scroll(&ctx, ta) == 30);

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, ta, &sb_tr, &sb_th, &sb_ms) && sb_ms > 0);
    egui_input_pointer_move(&ctx, sb_th.x1, sb_th.y1);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_input_touch(&ctx, sb_th.x1, sb_th.y1, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, true);
    egui_input_touch(&ctx, sb_th.x1, sb_tr.y2, false);
    CHECK(egui_textarea_get_scroll(&ctx, ta) == sb_ms);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(body.x1 + 4, body.y1 + 4) != 0u);
}

static int g_dt_prompt_submits;
static uint8_t g_dt_prompt_mods;

static void on_dt_prompt_submit(GuiIdx node, const char *text, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    (void)node;
    (void)text;
    g_dt_prompt_submits++;
    g_dt_prompt_mods = egui_input_get_mods(ctx);
}

static void test_key_mods_and_prompt_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    ctx.user_data = &ctx;
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 240, 72);
    char buf[256] = "prompt";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), "Ask..."));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);
    egui_textarea_set_on_submit(&ctx, ta, on_dt_prompt_submit);
    egui_layout(&ctx);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    egui_input_key_mod(&ctx, EGUI_KEY_END, EGUI_MOD_NONE, true);
    g_dt_prompt_submits = 0;
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_NONE, true);
    CHECK(g_dt_prompt_submits == 1 && g_dt_prompt_mods == EGUI_MOD_NONE);
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_SHIFT, true);
    CHECK(g_dt_prompt_submits == 1 && strcmp(egui_textarea_get_text(&ctx, ta), "prompt\n") == 0);
    egui_input_text(&ctx, "line2");
    egui_input_key_mod(&ctx, EGUI_KEY_UP, EGUI_MOD_SHIFT, true);
    uint16_t s0 = 0u, s1 = 0u;
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s1 == 12u && s0 < s1);

    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    egui_textarea_set_text(&ctx, ta, "1\n2\n3\n4\n5");
    egui_textarea_scroll_to_bottom(&ctx, ta);
    int32_t before = egui_textarea_get_scroll(&ctx, ta);
    CHECK(egui_textarea_append(&ctx, ta, "\n6\n7\n8", true));
    CHECK(egui_textarea_get_scroll(&ctx, ta) > before);
    CHECK(egui_textarea_is_at_bottom(&ctx, ta));
}

static void test_textarea_undo_redo_and_mono_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 260, 80);
    char buf[256] = "";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), NULL));
    egui_layout(&ctx);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 8), (int16_t)(ctx.nodes[ta].y + 8), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 8), (int16_t)(ctx.nodes[ta].y + 8), false);
    egui_input_text(&ctx, "abc");
    egui_input_key_mod(&ctx, EGUI_KEY_UNDO, EGUI_MOD_CTRL, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "") == 0);
    egui_input_key_mod(&ctx, EGUI_KEY_REDO, EGUI_MOD_CTRL, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "abc") == 0);

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);
    if (egui_ft_has_mono(ft)) {
        int16_t mw_i = 0, mh_i = 0, mw_w = 0, mh_w = 0;
        fb->measure(fb->user, "iii", (uint8_t)(14u | EGUI_FONT_MONO), &mw_i, &mh_i);
        fb->measure(fb->user, "WWW", (uint8_t)(14u | EGUI_FONT_MONO), &mw_w, &mh_w);
        CHECK(mw_i > 0 && mw_i == mw_w && mh_i >= 14);
    }

    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);

    GuiIdx fta = egui_add_node(&fctx, froot, TAG_TEXTAREA, 0);
    egui_set_size(&fctx, fta, 240, 60);
    char fbuf[128] = "const int x = 42;";
    CHECK(egui_textarea_bind(&fctx, fta, fbuf, (uint16_t)sizeof(fbuf), NULL));
    egui_textarea_set_flags(&fctx, fta, EGUI_TEXTAREA_MONO);

    static const GuiRichSpan mono_spans[] = {
        { "Run ", 0u, 0u, 0u },
        { "cmake --build", EGUI_RICH_MONO, 0u, 0u },
    };
    GuiIdx frt = egui_add_node(&fctx, froot, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&fctx, frt, 240, 48);
    CHECK(egui_richtext_set_spans(&fctx, frt, mono_spans, 2u));

    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);

    GuiColor ta_bg = px_at(fctx.nodes[fta].x + 2, fctx.nodes[fta].y + 2);
    bool ta_painted = false;
    for (int y = fctx.nodes[fta].y + 4; y < fctx.nodes[fta].y + fctx.nodes[fta].h - 4 && !ta_painted; y++) {
        for (int x = fctx.nodes[fta].x + 4; x < fctx.nodes[fta].x + fctx.nodes[fta].w - 4; x++) {
            if (px_at(x, y) != ta_bg) {
                ta_painted = true;
                break;
            }
        }
    }
    CHECK(ta_painted);

    GuiColor rt_bg = px_at(fctx.nodes[frt].x + 2, fctx.nodes[frt].y + 2);
    bool rt_painted = false;
    for (int y = fctx.nodes[frt].y + 4; y < fctx.nodes[frt].y + fctx.nodes[frt].h - 4 && !rt_painted; y++) {
        for (int x = fctx.nodes[frt].x + 4; x < fctx.nodes[frt].x + fctx.nodes[frt].w - 4; x++) {
            if (px_at(x, y) != rt_bg) {
                rt_painted = true;
                break;
            }
        }
    }
    CHECK(rt_painted);

    egui_ft_destroy(ft);
#endif
}

static void dt_kb_tap(GuiCtx *ctx, GuiIdx kb, uint8_t row, uint8_t col)
{
    GuiRect kr;
    CHECK(egui_keyboard_key_rect(ctx, kb, row, col, &kr));
    int16_t cx = (int16_t)((kr.x1 + kr.x2) / 2);
    int16_t cy = (int16_t)((kr.y1 + kr.y2) / 2);
    egui_input_touch(ctx, cx, cy, true);
    egui_input_touch(ctx, cx, cy, false);
}

static void test_keyboard_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 280, 32);
    char in_buf[64] = "";
    CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "Search"));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 280, 64);
    char ta_buf[64] = "";
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "Body"));

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0);
    egui_set_size(&ctx, kb, 420, 180);
    CHECK(egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, inp));
    egui_layout(&ctx);

    GuiRect k0;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 0u, 0u, &k0));
    egui_input_pointer_move(&ctx, (int16_t)(k0.x1 + 4), (int16_t)(k0.y1 + 4));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Tab traversal skips virtual keyboard */
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == inp);
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == ta);
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == inp);

    /* Disable auto-lower so Shift stays uppercase */
    egui_keyboard_set_flags(&ctx, kb, 0u);
    dt_kb_tap(&ctx, kb, 2u, 0u); /* SH -> UPPER */
    dt_kb_tap(&ctx, kb, 0u, 0u); /* Q */
    dt_kb_tap(&ctx, kb, 0u, 1u); /* W */
    CHECK(strcmp(in_buf, "QW") == 0);
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_UPPER);

    /* Switch target to textarea and type digits from numpad */
    egui_keyboard_set_target(&ctx, kb, ta);
    egui_keyboard_set_mode(&ctx, kb, EGUI_KB_NUMPAD);
    dt_kb_tap(&ctx, kb, 2u, 0u); /* 1 */
    dt_kb_tap(&ctx, kb, 3u, 1u); /* 0 */
    CHECK(strcmp(ta_buf, "10") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(k0.x1 + 3, k0.y1 + 3) != 0u);
}

static void test_roller_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    static const char *const k_hours[] = { "00", "01", "02", "03", "04", "05" };
    GuiIdx rl = egui_add_node(&ctx, root, TAG_ROLLER, 0);
    CHECK(egui_roller_set_options(&ctx, rl, k_hours, 6u, 2u));
    egui_layout(&ctx);

    GuiRect rc;
    CHECK(egui_roller_row_rect(&ctx, rl, 0, &rc));
    int16_t mx = (int16_t)((rc.x1 + rc.x2) / 2);
    int16_t my = (int16_t)((rc.y1 + rc.y2) / 2);
    egui_input_pointer_move(&ctx, mx, my);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Mouse wheel forward & backward */
    egui_input_wheel(&ctx, mx, my, 0, 12);
    CHECK(egui_roller_get_selected(&ctx, rl) == 3u);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    CHECK(egui_roller_get_selected(&ctx, rl) == 1u);

    /* Infinite wrap + drag outside release finishes cleanly */
    egui_roller_set_flags(&ctx, rl, EGUI_ROLLER_INFINITE);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    egui_input_wheel(&ctx, mx, my, 0, -12);
    CHECK(egui_roller_get_selected(&ctx, rl) == 5u);

    int16_t rh = (int16_t)(rc.y2 - rc.y1 + 1);
    egui_input_touch(&ctx, mx, my, true);
    egui_input_touch(&ctx, mx, (int16_t)(my - rh - 2), true);
    egui_input_touch(&ctx, 1, 1, false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 0u);
    (void)egui_tick(&ctx, 200u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(rc.x1 + 6, rc.y1 + 4) == 0xFFEFF6FFu);
}

static int g_dt_pv_btn;

static void on_dt_pv_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_dt_pv_btn++;
}

static void test_pageview_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx pv = egui_add_node(&ctx, root, TAG_PAGEVIEW, 0);
    egui_set_size(&ctx, pv, 300, 180);
    CHECK(egui_pageview_configure(&ctx, pv, EGUI_PAGEVIEW_INDICATORS));

    GuiIdx p0 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx b0 = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, b0, 120, 32);
    egui_set_text(&ctx, b0, "Next");
    g_dt_pv_btn = 0;
    egui_set_on_click(&ctx, b0, on_dt_pv_btn);

    GuiIdx p1 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx l1 = egui_add_node(&ctx, p1, TAG_LABEL, 0);
    egui_set_text(&ctx, l1, "Slide B");

    GuiIdx p2 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx l2 = egui_add_node(&ctx, p2, TAG_LABEL, 0);
    egui_set_text(&ctx, l2, "Slide C");

    egui_layout(&ctx);
    CHECK(egui_pageview_get_count(&ctx, pv) == 3u);

    /* Hovering indicator area yields pointer cursor */
    GuiRect d2;
    CHECK(egui_pageview_dot_rect(&ctx, pv, 2u, &d2));
    egui_input_pointer_move(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                            (int16_t)((d2.y1 + d2.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Tap button then swipe to page 1 */
    int16_t bx = (int16_t)(ctx.nodes[b0].x + 24);
    int16_t by = (int16_t)(ctx.nodes[b0].y + 12);
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, bx, by, false);
    CHECK(g_dt_pv_btn == 1);

    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 100), by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 100), by, false);
    CHECK(g_dt_pv_btn == 1);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);
    (void)egui_tick(&ctx, 200u);

    /* NO_SWIPE prevents swipe drag while dot click & keys still work */
    egui_pageview_set_flags(&ctx, pv, EGUI_PAGEVIEW_INDICATORS | EGUI_PAGEVIEW_NO_SWIPE);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[pv].x + 150), (int16_t)(ctx.nodes[pv].y + 60), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[pv].x + 20), (int16_t)(ctx.nodes[pv].y + 60), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[pv].x + 20), (int16_t)(ctx.nodes[pv].y + 60), false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);

    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                     (int16_t)((d2.y1 + d2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                     (int16_t)((d2.y1 + d2.y2) / 2), false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 2u);
    (void)egui_tick(&ctx, 200u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at((int16_t)((d2.x1 + d2.x2) / 2), (int16_t)((d2.y1 + d2.y2) / 2)) == 0xFF2563EBu);
}

static void test_arc_led_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);

    GuiIdx arc = egui_add_node(&ctx, root, TAG_ARC, 0);
    egui_set_size(&ctx, arc, 96, 96);
    CHECK(egui_arc_configure(&ctx, arc, 0, 100, 30, 5));

    GuiIdx led = egui_add_node(&ctx, root, TAG_LED, 0);
    egui_set_size(&ctx, led, 32, 14); /* pill aspect ratio */
    CHECK(egui_led_configure(&ctx, led, 0xFFEF4444u, true, 255u));

    egui_layout(&ctx);

    int16_t cx = 0, cy = 0, rad = 0;
    CHECK(egui_arc_geometry(&ctx, arc, &cx, &cy, &rad, (int16_t *)0, (int16_t *)0));
    egui_input_pointer_move(&ctx, cx, cy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Mouse wheel adjusts arc value by step */
    egui_input_wheel(&ctx, cx, cy, 0, -12);
    CHECK(egui_arc_get_value(&ctx, arc) == 35);
    egui_input_wheel(&ctx, cx, cy, 0, 12);
    CHECK(egui_arc_get_value(&ctx, arc) == 30);

    /* Readonly switches cursor back to default & ignores wheel */
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_READONLY | EGUI_ARC_SHOW_VALUE);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_input_wheel(&ctx, cx, cy, 0, -12);
    CHECK(egui_arc_get_value(&ctx, arc) == 30);

    /* Blinking pill LED renders and cycles across egui_tick */
    egui_led_set_blink(&ctx, led, 160u);
    CHECK(egui_tick(&ctx, 10u));
    int16_t lx = (int16_t)(ctx.nodes[led].x + ctx.nodes[led].w / 2);
    int16_t ly = (int16_t)(ctx.nodes[led].y + ctx.nodes[led].h / 2);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_lit = px_at(lx, ly);

    CHECK(egui_tick(&ctx, 80u));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_dark = px_at(lx, ly);
    CHECK(c_lit != c_dark);
}

static int g_desk_chart_sel;
static void on_desk_chart_sel(GuiIdx node, uint16_t pt, void *user)
{
    (void)node;
    (void)user;
    g_desk_chart_sel = (int)pt;
}

static void test_chart_desktop(void)
{
    static const int16_t s0[4] = { -20, 30, 10, 60 };
    static const int16_t s1[4] = { 15, 45, 25, 50 };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx ch = egui_add_node(&ctx, root, TAG_CHART, CLS_CARD);
    egui_set_size(&ctx, ch, 320, 180);
    CHECK(egui_chart_configure(&ctx, ch, EGUI_CHART_AREA, 0, 0,
                               EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_POINTS |
                               EGUI_CHART_SHOW_AXES | EGUI_CHART_AUTO_RANGE));
    CHECK(egui_chart_set_series(&ctx, ch, 0u, s0, 4u, 0xFF2563EBu));
    CHECK(egui_chart_set_series(&ctx, ch, 1u, s1, 4u, 0xFF16A34Au));
    g_desk_chart_sel = -1;
    egui_chart_set_on_select(&ctx, ch, on_desk_chart_sel);
    egui_layout(&ctx);

    GuiRect plot;
    int16_t emin = 0, emax = 0;
    CHECK(egui_chart_plot_rect(&ctx, ch, &plot, &emin, &emax));
    CHECK(emin == -20 && emax == 60);

    int16_t px2 = 0, py2 = 0;
    CHECK(egui_chart_point_pos(&ctx, ch, 0u, 2u, &px2, &py2));
    egui_input_pointer_move(&ctx, px2, py2);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_touch(&ctx, px2, py2, true);
    egui_input_touch(&ctx, px2, py2, false);
    CHECK(g_desk_chart_sel == 2 && egui_chart_get_selected(&ctx, ch) == 2);

    egui_chart_clear_series(&ctx, ch, 1u);
    egui_chart_set_type(&ctx, ch, EGUI_CHART_BAR);
    egui_chart_set_range(&ctx, ch, -30, 80);
    egui_chart_set_flags(&ctx, ch, EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES);
    CHECK(egui_chart_plot_rect(&ctx, ch, &plot, &emin, &emax));
    CHECK(emin == -30 && emax == 80);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static void test_gauge_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx g = egui_add_node(&ctx, root, TAG_GAUGE, CLS_CARD);
    egui_set_size(&ctx, g, 160, 160);
    CHECK(egui_gauge_configure(&ctx, g, 0, 120, 30));
    egui_gauge_set_angles(&ctx, g, 150, 240);
    egui_gauge_set_unit(&ctx, g, "km/h");
    egui_gauge_set_needle_color(&ctx, g, 0xFFDC2626u);
    CHECK(egui_gauge_set_zone(&ctx, g, 0u, 80, 120, 0xFFEF4444u));
    egui_layout(&ctx);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    int16_t cx = 0, cy = 0, rad = 0, tx = 0, ty = 0;
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx, &ty));
    CHECK(px_at(tx, ty) == 0xFFDC2626u);

    egui_gauge_clear_zones(&ctx, g);
    egui_gauge_set_flags(&ctx, g, EGUI_GAUGE_SHOW_TICKS);
    CHECK(egui_gauge_get_flags(&ctx, g) == EGUI_GAUGE_SHOW_TICKS);
    CHECK(egui_gauge_animate_to(&ctx, g, 90, 100u, EGUI_EASE_LINEAR));
    egui_tick(&ctx, 100u);
    CHECK(egui_gauge_get_value(&ctx, g) == 90);
    CHECK(!egui_tick(&ctx, 20u));
}

static void test_combobox_desktop(void)
{
    static const char *const langs[9] = {
        "C11", "C++20", "Rust", "Python", "Zig", "Go", "TypeScript", "Java", "Kotlin"
    };
    char buf[32] = "";

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, CLS_CARD);
    egui_set_size(&ctx, cb, 220, 32);
    CHECK(egui_combobox_bind(&ctx, cb, buf, (uint16_t)sizeof(buf), "Language..."));
    CHECK(egui_combobox_set_items(&ctx, cb, langs, 9u));
    egui_layout(&ctx);

    /* Cursor differs over text area vs arrow area */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[cb].x + 15),
                            (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[cb].x + ctx.nodes[cb].w - 8),
                            (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Focus, IME rect, open popup & scroll via wheel */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == cb);
    GuiRect ime_r;
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    egui_combobox_open(&ctx, cb);
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    CHECK(egui_combobox_popup_rect(&ctx, cb, &pr, &ih, &vis));
    CHECK(vis == 6u);
    egui_input_wheel(&ctx, (int16_t)((pr.x1 + pr.x2) / 2), (int16_t)((pr.y1 + pr.y2) / 2), 0, 2);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Keyboard filter + DOWN + ENTER selects matching item */
    egui_input_text(&ctx, "py");
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 1u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(egui_combobox_get_selected(&ctx, cb) == 3);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "Python") == 0);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* Strict mode snaps unknown text back on Enter */
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_STRICT | EGUI_COMBO_OPEN_ON_TYPE);
    egui_combobox_set_text(&ctx, cb, "zzzzz");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "Python") == 0);
}

static void test_pickers_desktop(void)
{
    static const GuiColor k_sw[4] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFFFFu };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx sl = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    egui_set_size(&ctx, sl, 240, 28);
    CHECK(egui_set_range(&ctx, sl, 0, 100, 10, 5));
    CHECK(egui_slider_set_dual(&ctx, sl, 30, 70));

    GuiIdx dp = egui_add_node(&ctx, root, TAG_DATEPICKER, CLS_CARD);
    egui_set_size(&ctx, dp, 240, 210);
    CHECK(egui_datepicker_configure(&ctx, dp, 2025, 12, 15));

    GuiIdx cp = egui_add_node(&ctx, root, TAG_COLORPICKER, CLS_CARD);
    egui_set_size(&ctx, cp, 220, 200);
    CHECK(egui_colorpicker_configure(&ctx, cp, 0xFF2563EBu,
                                     EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW));
    egui_colorpicker_set_swatches(&ctx, cp, k_sw, 4u);
    egui_layout(&ctx);

    /* Dual slider wheel adjusts active thumb */
    egui_input_wheel(&ctx, (int16_t)(ctx.nodes[sl].x + 20),
                     (int16_t)(ctx.nodes[sl].y + ctx.nodes[sl].h / 2), 0, -2);
    int16_t lo = 0, hi = 0;
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi) && lo == 35 && hi == 70);

    /* DatePicker hover + next month rollover Dec 2025 -> Jan 2026 */
    GuiRect nxt_r;
    CHECK(egui_datepicker_nav_rect(&ctx, dp, true, &nxt_r));
    int16_t nx = (int16_t)((nxt_r.x1 + nxt_r.x2) / 2);
    int16_t ny = (int16_t)((nxt_r.y1 + nxt_r.y2) / 2);
    egui_input_pointer_move(&ctx, nx, ny);
    egui_input_touch(&ctx, nx, ny, true);
    egui_input_touch(&ctx, nx, ny, false);
    int16_t vy = 0;
    uint8_t vm = 0u;
    CHECK(egui_datepicker_get_view(&ctx, dp, &vy, &vm) && vy == 2026 && vm == 1);

    /* ColorPicker focus + keyboard hue stepping + custom swatch render */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cp].x + 20), (int16_t)(ctx.nodes[cp].y + 20), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cp].x + 20), (int16_t)(ctx.nodes[cp].y + 20), false);
    uint16_t h0 = 0u;
    CHECK(egui_colorpicker_get_hsv(&ctx, cp, &h0, (uint8_t *)0, (uint8_t *)0));
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    uint16_t h1 = 0u;
    CHECK(egui_colorpicker_get_hsv(&ctx, cp, &h1, (uint8_t *)0, (uint8_t *)0));
    CHECK(h1 == (uint16_t)((h0 + 15u) % 360u));

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect sw2;
    CHECK(egui_colorpicker_swatch_rect(&ctx, cp, 1u, &sw2));
    CHECK(px_at((sw2.x1 + sw2.x2) / 2, (sw2.y1 + sw2.y2) / 2) == 0xFF00FF00u);
}

static int g_desk_pop_closes;
static int g_desk_drw_closes;

static void on_desk_pop_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_desk_pop_closes++;
}

static void on_desk_drw_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_desk_drw_closes++;
}

static void test_popover_drawer_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx anchor = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, anchor, "Trigger");
    egui_set_size(&ctx, anchor, 100, 32);

    GuiIdx pop = egui_add_node(&ctx, root, TAG_POPOVER, CLS_CARD);
    egui_set_size(&ctx, pop, 160, 72);
    GuiIdx lbl = egui_add_node(&ctx, pop, TAG_LABEL, 0);
    egui_set_text(&ctx, lbl, "Popover");

    GuiIdx drw = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    GuiIdx dbtn = egui_add_node(&ctx, drw, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, dbtn, "Close");
    egui_set_size(&ctx, dbtn, 90, 30);

    g_desk_pop_closes = 0;
    g_desk_drw_closes = 0;
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_RIGHT, 220, true, on_desk_drw_close);
    CHECK(egui_drawer_is_open(&ctx));
    GuiRect dr;
    CHECK(egui_drawer_rect(&ctx, &dr));
    CHECK(dr.x1 == 260 && dr.x2 == 479 && dr.y2 == 319);

    /* Open Popover on top of Drawer -> Escape closes Popover first, then Drawer */
    egui_popover_open(&ctx, pop, anchor, EGUI_POPOVER_RIGHT, on_desk_pop_close);
    egui_popover_set_arrow(&ctx, true);
    CHECK(egui_popover_is_open(&ctx));
    GuiRect pr;
    CHECK(egui_popover_rect(&ctx, &pr));
    CHECK(pr.x1 > ctx.nodes[anchor].x + ctx.nodes[anchor].w);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(dr.x1 + 10, 40) != 0u);
    CHECK(px_at(pr.x1 + 10, pr.y1 + 10) != 0u);

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(g_desk_pop_closes == 1);
    CHECK(egui_drawer_is_open(&ctx));

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(g_desk_drw_closes == 1);
}

static int g_desk_seg_cnt;
static uint16_t g_desk_seg_val;
static int g_desk_pg_cnt;
static uint16_t g_desk_pg_val;

static void on_desk_seg(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_desk_seg_cnt++;
    g_desk_seg_val = idx;
}

static void on_desk_pg(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    g_desk_pg_cnt++;
    g_desk_pg_val = page;
}

static void test_nav_widgets_desktop(void)
{
    static const char *const opts[3] = { "List", "Grid", "Kanban" };
    static const char *const crumbs[4] = { "Root", "Projects", "egui", "Widgets" };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    GuiIdx seg = egui_add_node(&ctx, root, TAG_SEGMENTED, 0);
    egui_set_size(&ctx, seg, 280, 34);
    CHECK(egui_segmented_set_options(&ctx, seg, opts, 3u, 1u));
    g_desk_seg_cnt = 0;
    egui_segmented_set_on_change(&ctx, seg, on_desk_seg);

    GuiIdx chip = egui_add_node(&ctx, root, TAG_CHIP, 0);
    egui_set_text(&ctx, chip, "C11");
    egui_set_size(&ctx, chip, 110, 30);
    egui_chip_set_flags(&ctx, chip, EGUI_CHIP_CHECKABLE | EGUI_CHIP_CLOSABLE);
    egui_chip_set_checked(&ctx, chip, true);

    GuiIdx bc = egui_add_node(&ctx, root, TAG_BREADCRUMB, 0);
    egui_set_size(&ctx, bc, 320, 28);
    CHECK(egui_breadcrumb_set_items(&ctx, bc, crumbs, 4u));

    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0);
    egui_set_size(&ctx, pg, 340, 34);
    CHECK(egui_pagination_set_total(&ctx, pg, 20u, 10u));
    g_desk_pg_cnt = 0;
    egui_pagination_set_on_change(&ctx, pg, on_desk_pg);

    egui_layout(&ctx);

    GuiRect sr0, pg_n;
    CHECK(egui_segmented_item_rect(&ctx, seg, 0u, &sr0));
    egui_input_pointer_move(&ctx, (int16_t)((sr0.x1 + sr0.x2) / 2),
                            (int16_t)((sr0.y1 + sr0.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    CHECK(egui_pagination_btn_rect(&ctx, pg, 10, &pg_n));
    CHECK(egui_pagination_btn_rect(&ctx, pg, 11, &pg_n));
    CHECK(!egui_pagination_btn_rect(&ctx, pg, 6, &pg_n));

    CHECK(egui_pagination_btn_rect(&ctx, pg, -2, &pg_n));
    egui_input_touch(&ctx, (int16_t)((pg_n.x1 + pg_n.x2) / 2), (int16_t)((pg_n.y1 + pg_n.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((pg_n.x1 + pg_n.x2) / 2), (int16_t)((pg_n.y1 + pg_n.y2) / 2),
                     false);
    CHECK(egui_pagination_get_page(&ctx, pg) == 11u && g_desk_pg_cnt == 1 && g_desk_pg_val == 11u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect sr1;
    CHECK(egui_segmented_item_rect(&ctx, seg, 1u, &sr1));
    CHECK(px_at(sr1.x1 + 4, sr1.y1 + 4) == 0xFF2563EBu);
}

static int g_desk_gv_sel_cnt;
static uint32_t g_desk_gv_sel_idx;
static int g_desk_gv_act_cnt;

static void on_desk_gv_sel(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)user;
    g_desk_gv_sel_cnt++;
    g_desk_gv_sel_idx = idx;
}

static void on_desk_gv_act(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)idx;
    (void)user;
    g_desk_gv_act_cnt++;
}

static bool on_desk_gv_draw(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                            const GuiRect *tile, const GuiRect *clip, GuiColor *buf,
                            int16_t stride, bool selected, bool hovered, void *user)
{
    (void)ctx;
    (void)node;
    (void)hovered;
    (void)user;
    if (item_idx != 1u) return false;
    GuiColor c = selected ? 0xFF10B981u : 0xFF38BDF8u;
    egui_draw_rrect(buf, stride, tile, clip, cell_rect, 6u, c);
    return true;
}

static void test_gridview_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx gv = egui_add_node(&ctx, root, TAG_GRIDVIEW, 0);
    egui_set_size(&ctx, gv, 320, 220);
    CHECK(egui_gridview_set_model(&ctx, gv, 120u, NULL));
    egui_gridview_set_cell_size(&ctx, gv, 80, 64, 8);
    egui_gridview_set_cols(&ctx, gv, 3u);
    egui_gridview_set_draw_cell(&ctx, gv, on_desk_gv_draw);
    g_desk_gv_sel_cnt = 0;
    g_desk_gv_act_cnt = 0;
    egui_gridview_set_on_select(&ctx, gv, on_desk_gv_sel);
    egui_gridview_set_on_activate(&ctx, gv, on_desk_gv_act);
    egui_layout(&ctx);

    CHECK(egui_gridview_effective_cols(&ctx, gv) == 3u);
    GuiRect r1, sb_tr, sb_th;
    CHECK(egui_gridview_item_rect(&ctx, gv, 1u, &r1));
    CHECK(egui_scrollbar_rects(&ctx, gv, &sb_tr, &sb_th, NULL));

    egui_input_pointer_move(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_wheel(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), 0, 80);
    CHECK(egui_gridview_get_scroll(&ctx, gv) == 80);
    egui_input_wheel(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), 0, -80);
    CHECK(egui_gridview_get_scroll(&ctx, gv) == 0);

    egui_input_touch(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r1.x1 + r1.x2) / 2), (int16_t)((r1.y1 + r1.y2) / 2), false);
    CHECK(g_desk_gv_sel_cnt == 1 && g_desk_gv_sel_idx == 1u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_gridview_item_rect(&ctx, gv, 1u, &r1));
    CHECK(px_at(r1.x1 + 6, r1.y1 + 6) == 0xFF10B981u);

    /* Scrollbar drag scrolls grid cleanly */
    int16_t sbx = (int16_t)((sb_th.x1 + sb_th.x2) / 2);
    int16_t sby = (int16_t)((sb_th.y1 + sb_th.y2) / 2);
    egui_input_touch(&ctx, sbx, sby, true);
    egui_input_touch(&ctx, sbx, (int16_t)(sby + 50), true);
    egui_input_touch(&ctx, sbx, (int16_t)(sby + 50), false);
    CHECK(egui_gridview_get_scroll(&ctx, gv) > 0);
}

static int g_desk_rt_links;
static uint16_t g_desk_rt_link_id;
static int g_desk_mb_cnt;
static uint8_t g_desk_mb_btn;

static void on_desk_rt_link(GuiIdx node, uint16_t link_id, void *user)
{
    (void)node;
    (void)user;
    g_desk_rt_links++;
    g_desk_rt_link_id = link_id;
}

static void on_desk_mb_res(uint8_t button, void *user)
{
    (void)user;
    g_desk_mb_cnt++;
    g_desk_mb_btn = button;
}

static bool mock_desk_fd(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap,
                         void *user)
{
    (void)user;
    if (!opts || opts->mode != EGUI_FILE_SAVE || out_cap < 16u) return false;
    static const char k_path[] = "/tmp/out.txt";
    for (uint16_t i = 0u; i < (uint16_t)sizeof(k_path); i++) out_path[i] = k_path[i];
    return true;
}

static void test_richtext_dialogs_desktop(void)
{
    static const GuiRichSpan k_spans[4] = {
        { "Open ", 0u, 0u, 0u },
        { "Guide", 0u, EGUI_RICH_LINK | EGUI_RICH_BOLD, 11u },
        { " or ", 0u, 0u, 0u },
        { "Changelog", 0xFFDC2626u, EGUI_RICH_LINK | EGUI_RICH_HAS_COLOR | EGUI_RICH_NEWLINE, 22u }
    };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 260, 80);
    CHECK(egui_richtext_set_spans(&ctx, rt, k_spans, 4u));
    g_desk_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_desk_rt_link);
    egui_layout(&ctx);

    /* Find plain coordinate and link 22 coordinate -> verify cursor switching & click */
    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 22) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[rt].x + 6), (int16_t)(ctx.nodes[rt].y + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);
    egui_input_pointer_move(&ctx, lx, ly);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_desk_rt_links == 1 && g_desk_rt_link_id == 22u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(lx, ly) != 0u);

    /* MessageBox hover + click + Escape + FileDialog hook */
    g_desk_mb_cnt = 0;
    egui_msgbox_open(&ctx, "Save", "Save changes?", EGUI_MSGBOX_YES | EGUI_MSGBOX_NO, on_desk_mb_res);
    CHECK(egui_msgbox_is_open(&ctx));
    GuiRect no_r;
    CHECK(egui_msgbox_button_rect(&ctx, EGUI_MSGBOX_NO, &no_r));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at((no_r.x1 + no_r.x2) / 2, (no_r.y1 + no_r.y2) / 2) != 0u);
    egui_input_pointer_move(&ctx, (int16_t)((no_r.x1 + no_r.x2) / 2), (int16_t)((no_r.y1 + no_r.y2) / 2));
    egui_input_touch(&ctx, (int16_t)((no_r.x1 + no_r.x2) / 2), (int16_t)((no_r.y1 + no_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((no_r.x1 + no_r.x2) / 2), (int16_t)((no_r.y1 + no_r.y2) / 2), false);
    CHECK(!egui_msgbox_is_open(&ctx) && g_desk_mb_cnt == 1 && g_desk_mb_btn == EGUI_MSGBOX_NO);

    GuiFileDialogOpts fdo = { EGUI_FILE_SAVE, "Save File", NULL, "*.txt" };
    char fbuf[64];
    CHECK(!egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    egui_set_file_dialog_handler(&ctx, mock_desk_fd, NULL);
    CHECK(egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    CHECK(strcmp(fbuf, "/tmp/out.txt") == 0);
}

static void test_richtext_code_selection_desktop(void)
{
    static const GuiRichSpan k_spans[4] = {
        { "Run ", 0u, 0u, 0u },
        { "echo ok", 0u, EGUI_RICH_CODE, 0u },
        { " now", 0u, EGUI_RICH_STRIKE, 0u },
        { "Docs", 0u, EGUI_RICH_LINK | EGUI_RICH_NEWLINE, 33u }
    };
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 280, 96);
    CHECK(egui_richtext_set_spans(&ctx, rt, k_spans, 4u));
    egui_richtext_set_flags(&ctx, rt, EGUI_RICHTEXT_SELECTABLE);
    g_desk_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_desk_rt_link);
    egui_layout(&ctx);

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[rt], &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t sx = (int16_t)(ctx.nodes[rt].x + inset);
    int16_t sy = (int16_t)(ctx.nodes[rt].y + inset);

    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 33) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);

    /* Cursor transitions: EGUI_CURSOR_TEXT on plain/code, EGUI_CURSOR_POINTER on link */
    egui_input_pointer_move(&ctx, (int16_t)(sx + 4), (int16_t)(sy + 4));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, lx, ly);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Render unselected code pill and capture card bg vs pill area */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor card_bg = px_at(ctx.nodes[rt].x + 2, ctx.nodes[rt].y + 2);
    GuiIdx tmp_run = egui_add_node(&ctx, root, TAG_RICHTEXT, 0);
    static const GuiRichSpan run_sp[1] = { { "Run ", 0u, 0u, 0u } };
    CHECK(egui_richtext_set_spans(&ctx, tmp_run, run_sp, 1u));
    int16_t run_w = 0, run_h = 0;
    egui_measure(&ctx, tmp_run, &run_w, &run_h);
    egui_remove_node(&ctx, tmp_run);
    /* Left pill cap at sx + run_w + 1 must have code pill tint */
    CHECK(px_at(sx + run_w + 1, sy + 2) != card_bg);

    /* Mouse drag selects first line, Ctrl+A selects all, Escape clears */
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + 200), (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + 200), (int16_t)(sy + 4), false);
    uint32_t sa = 0u, sb = 0u;
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(sa == 0u && sb == 15u);
    char out[64];
    CHECK(egui_richtext_copy_selection(&ctx, rt, out, (uint16_t)sizeof(out)) == 15u);
    CHECK(strcmp(out, "Run echo ok now") == 0);

    egui_input_key_mod(&ctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(egui_richtext_copy_selection(&ctx, rt, out, (uint16_t)sizeof(out)) == 20u);
    CHECK(strcmp(out, "Run echo ok now\nDocs") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(sx + 2, sy + 2) != card_bg);

    egui_input_key_mod(&ctx, EGUI_KEY_ESCAPE, EGUI_MOD_NONE, true);
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx frt_i = egui_add_node(&fctx, froot, TAG_RICHTEXT, 0);
    GuiIdx frt_w = egui_add_node(&fctx, froot, TAG_RICHTEXT, 0);
    static const GuiRichSpan code_i[1] = { { "iii", 0u, EGUI_RICH_CODE, 0u } };
    static const GuiRichSpan code_w[1] = { { "WWW", 0u, EGUI_RICH_CODE, 0u } };
    CHECK(egui_richtext_set_spans(&fctx, frt_i, code_i, 1u));
    CHECK(egui_richtext_set_spans(&fctx, frt_w, code_w, 1u));
    if (egui_ft_has_mono(ft)) {
        int16_t w1 = 0, h1 = 0, w2 = 0, h2 = 0;
        egui_measure(&fctx, frt_i, &w1, &h1);
        egui_measure(&fctx, frt_w, &w2, &h2);
        CHECK(w1 > 6 && w1 == w2);
    }
    GuiIdx frt = egui_add_node(&fctx, froot, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&fctx, frt, 280, 72);
    CHECK(egui_richtext_set_spans(&fctx, frt, k_spans, 4u));
    egui_richtext_set_flags(&fctx, frt, EGUI_RICHTEXT_SELECTABLE);
    egui_richtext_set_selection(&fctx, frt, 4u, 11u);
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fctx.nodes[frt].x + 2, fctx.nodes[frt].y + 2);
    bool f_painted = false;
    for (int y = fctx.nodes[frt].y + 4; y < fctx.nodes[frt].y + 24 && !f_painted; y++) {
        for (int x = fctx.nodes[frt].x + 4; x < fctx.nodes[frt].x + 180; x++) {
            if (px_at(x, y) != fbg) {
                f_painted = true;
                break;
            }
        }
    }
    CHECK(f_painted);
    egui_ft_destroy(ft);
#endif
}

static int g_desk_dv_copy_cnt = 0;
static char g_desk_dv_copy[64];

static void on_desk_dv_copy(GuiIdx node, uint32_t block_idx, const char *code,
                            uint32_t len, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    g_desk_dv_copy_cnt++;
    uint32_t n = (len < (uint32_t)(sizeof(g_desk_dv_copy) - 1u))
                     ? len
                     : (uint32_t)(sizeof(g_desk_dv_copy) - 1u);
    if (code && n > 0u) memcpy(g_desk_dv_copy, code, n);
    g_desk_dv_copy[n] = '\0';
}

static int g_desk_dv_link_cnt = 0;
static char g_desk_dv_link_url[128];
static char g_desk_dv_link_lbl[64];

static void on_desk_dv_link(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                            const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    g_desk_dv_link_cnt++;
    uint32_t un = (url_len < (uint32_t)(sizeof(g_desk_dv_link_url) - 1u))
                      ? url_len
                      : (uint32_t)(sizeof(g_desk_dv_link_url) - 1u);
    uint32_t ln = (label_len < (uint32_t)(sizeof(g_desk_dv_link_lbl) - 1u))
                      ? label_len
                      : (uint32_t)(sizeof(g_desk_dv_link_lbl) - 1u);
    if (url && un > 0u) memcpy(g_desk_dv_link_url, url, un);
    g_desk_dv_link_url[un] = '\0';
    if (label && ln > 0u) memcpy(g_desk_dv_link_lbl, label, ln);
    g_desk_dv_link_lbl[ln] = '\0';
}

static void test_docview_desktop(void)
{
    static const GuiDocBlock k_blocks[5] = {
        { EGUI_DOC_HEADING, 0u, 1u, (const char *)0, 0u, 0u, "AI Worker Stream", 16u, 1u },
        { EGUI_DOC_PARAGRAPH, 0u, EGUI_DOC_ROLE_USER, "User", 4u, 0u, "Inspect build logs", 18u, 2u },
        { EGUI_DOC_TOOL_CALL, 0u, EGUI_DOC_COLLAPSED | EGUI_DOC_STATUS_RUNNING, "run_checks", 10u, 0u,
          "5/5 checks passing", 18u, 3u },
        { EGUI_DOC_CODE, 0u, 0u, "bash", 4u, 0u, "ctest --test-dir build-sim", 26u, 4u },
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
          "Line 1\nLine 2\nLine 3\nLine 4\nLine 5\nLine 6\nLine 7\nLine 8\nLine 9\nLine 10\n"
          "Line 11\nLine 12\nLine 13\nLine 14\nLine 15\nLine 16\nLine 17\nLine 18", 132u, 5u }
    };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 420, 220);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 5u));
    g_desk_dv_copy_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_desk_dv_copy);
    egui_layout(&ctx);

    GuiRect body = { 0, 0, 0, 0 };
    int32_t max_s = 0, total_h = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_h));
    CHECK(max_s > 0 && egui_docview_is_at_bottom(&ctx, dv));

    /* Wheel scroll up pauses auto-follow, wheel down back resumes */
    egui_input_wheel(&ctx, (int16_t)(body.x1 + 30), (int16_t)(body.y1 + 30), 0, (int16_t)(-max_s));
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    CHECK(!egui_docview_is_at_bottom(&ctx, dv));

    /* Scrollbar rects visible & draggable */
    GuiRect tr = { 0, 0, 0, 0 }, th = { 0, 0, 0, 0 };
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, dv, &tr, &th, &sb_ms) && sb_ms == max_s);

    /* Hover cursor: TEXT on heading, POINTER on tool header and copy btn, DEFAULT on scrollbar */
    GuiRect r0 = { 0, 0, 0, 0 }, r2 = { 0, 0, 0, 0 }, rcopy = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r0));
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &r2));
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 3u, &rcopy));

    egui_input_pointer_move(&ctx, (int16_t)(r0.x1 + 8), (int16_t)(r0.y1 + 6));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(r2.x1 + 12), (int16_t)(r2.y1 + 6));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_pointer_move(&ctx, (int16_t)((rcopy.x1 + rcopy.x2) / 2),
                            (int16_t)((rcopy.y1 + rcopy.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_pointer_move(&ctx, tr.x1, (int16_t)((tr.y1 + tr.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);

    /* Click copy button fires callback */
    egui_input_touch(&ctx, (int16_t)((rcopy.x1 + rcopy.x2) / 2),
                     (int16_t)((rcopy.y1 + rcopy.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((rcopy.x1 + rcopy.x2) / 2),
                     (int16_t)((rcopy.y1 + rcopy.y2) / 2), false);
    CHECK(g_desk_dv_copy_cnt == 1 && strcmp(g_desk_dv_copy, "ctest --test-dir build-sim") == 0);

    /* Mouse drag selects inside heading + Ctrl+A selects all + Escape clears */
    egui_input_touch(&ctx, r0.x1, (int16_t)(r0.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(r0.x1 + 200), (int16_t)(r0.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(r0.x1 + 200), (int16_t)(r0.y1 + 6), false);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    char out[256];
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 0u);

    egui_input_key_mod(&ctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 30u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_key_mod(&ctx, EGUI_KEY_ESCAPE, EGUI_MOD_NONE, true);
    CHECK(!egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

    /* Scrollbar drag down to bottom */
    egui_input_touch(&ctx, th.x1, (int16_t)(th.y1 + 2), true);
    egui_input_touch(&ctx, th.x1, tr.y2, true);
    egui_input_touch(&ctx, th.x1, tr.y2, false);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx fdv = egui_add_node(&fctx, froot, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&fctx, fdv, 400, 200);
    CHECK(egui_docview_set_blocks(&fctx, fdv, k_blocks, 4u));
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fctx.nodes[fdv].x + 2, fctx.nodes[fdv].y + 2);
    bool dv_painted = false;
    for (int y = fctx.nodes[fdv].y + 8; y < fctx.nodes[fdv].y + 180 && !dv_painted; y += 2) {
        for (int x = fctx.nodes[fdv].x + 12; x < fctx.nodes[fdv].x + 360; x += 4) {
            if (px_at(x, y) != fbg) {
                dv_painted = true;
                break;
            }
        }
    }
    CHECK(dv_painted);
    egui_ft_destroy(ft);
#endif
}

static void test_docview_inline_md_desktop(void)
{
    static const GuiDocBlock k_md[2] = {
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
          "Plain *italic* `fn()` ~~old~~ [Docs](https://example.com/ref)", 0u, 1u },
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
          "Second line **bold** item", 0u, 2u }
    };
    static const GuiDocBlock k_ital[1] = {
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, "*italic*", 8u, 1u }
    };
    static const GuiDocBlock k_plain[1] = {
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, "italic", 6u, 1u }
    };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 520, 180);

    /* Confirm italic shear changes rendered pixels compared to upright text */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_plain, 1u));
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect rp = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &rp));
    uint32_t hash_plain = 2166136261u;
    for (int y = rp.y1; y <= rp.y2; y++) {
        for (int x = rp.x1; x <= rp.x1 + 120; x++) {
            hash_plain ^= (uint32_t)px_at(x, y);
            hash_plain *= 16777619u;
        }
    }

    CHECK(egui_docview_set_blocks(&ctx, dv, k_ital, 1u));
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    uint32_t hash_ital = 2166136261u;
    for (int y = rp.y1; y <= rp.y2; y++) {
        for (int x = rp.x1; x <= rp.x1 + 120; x++) {
            hash_ital ^= (uint32_t)px_at(x, y);
            hash_ital *= 16777619u;
        }
    }
    CHECK(hash_ital != hash_plain);

    /* Hover cursor -> POINTER over link, TEXT over plain prefix; click & drag semantics */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_md, 2u));
    g_desk_dv_link_cnt = 0;
    egui_docview_set_on_link_click(&ctx, dv, on_desk_dv_link);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect r0 = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r0));
    egui_input_pointer_move(&ctx, (int16_t)(r0.x1 + 4), (int16_t)(r0.y1 + 5));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);

    bool found_link = false;
    int16_t lx = 0, ly = (int16_t)(r0.y1 + 6);
    for (int16_t x = r0.x1; x <= r0.x2; x = (int16_t)(x + 4)) {
        egui_input_pointer_move(&ctx, x, ly);
        if (egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER) {
            found_link = true;
            lx = x;
            break;
        }
    }
    CHECK(found_link);

    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_desk_dv_link_cnt == 1);
    CHECK(strcmp(g_desk_dv_link_url, "https://example.com/ref") == 0);
    CHECK(strcmp(g_desk_dv_link_lbl, "Docs") == 0);

    g_desk_dv_link_cnt = 0;
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, false);
    CHECK(g_desk_dv_link_cnt == 0);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

#ifdef EGUI_USE_FREETYPE
    static const GuiDocBlock k_cjk[1] = {
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
          "\xE4\xBD\xBF\xE7\x94\xA8 **\xE7\xB2\x97\xE4\xBD\x93**\xE3\x80\x81"
          "*\xE6\x96\x9C\xE4\xBD\x93*\xE3\x80\x81`egui_init()`\xE3\x80\x81"
          "~~\xE6\x97\xA7\xE6\x8E\xA5\xE5\x8F\xA3~~ \xE5\x92\x8C "
          "[\xE6\x96\x87\xE6\xA1\xA3](https://egui.dev)", 0u, 1u }
    };
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx fdv = egui_add_node(&fctx, froot, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&fctx, fdv, 460, 140);
    CHECK(egui_docview_set_blocks(&fctx, fdv, k_cjk, 1u));
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fctx.nodes[fdv].x + 2, fctx.nodes[fdv].y + 2);
    bool cjk_painted = false;
    for (int y = fctx.nodes[fdv].y + 8; y < fctx.nodes[fdv].y + 80 && !cjk_painted; y += 2) {
        for (int x = fctx.nodes[fdv].x + 12; x < fctx.nodes[fdv].x + 420; x += 4) {
            if (px_at(x, y) != fbg) {
                cjk_painted = true;
                break;
            }
        }
    }
    CHECK(cjk_painted);
    egui_input_focus_next(&fctx);
    egui_input_key_mod(&fctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    char ft_out[256];
    CHECK(egui_docview_copy_selection(&fctx, fdv, ft_out, (uint32_t)sizeof(ft_out)) > 16u);
    CHECK(strstr(ft_out, "egui_init()") != NULL);
    egui_ft_destroy(ft);
#endif
}

static void test_docview_diff_and_table_desktop(void)
{
    static const GuiDocBlock k_blocks[2] = {
        { EGUI_DOC_TABLE, 0u, 0u, (const char *)0, 0u, 0u,
          "| Metric | Target | Result |\n"
          "| :--- | :---: | ---: |\n"
          "| Core | C11 | 0 malloc |\n"
          "| Theme | Dark | Ready |",
          0u, 1u },
        { EGUI_DOC_DIFF, 0u, 0u, "src/egui_docview.c", 18u, 0u,
          "@@ -10,2 +10,2 @@\n"
          "-int old_val = 1;\n"
          "+int new_val = 2;\n"
          " return new_val;",
          0u, 2u }
    };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 520, 320);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 2u));
    g_desk_dv_copy_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_desk_dv_copy);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect r_tbl = { 0, 0, 0, 0 }, r_diff = { 0, 0, 0, 0 }, r_copy = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r_tbl));
    CHECK(egui_docview_block_rect(&ctx, dv, 1u, &r_diff));
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 1u, &r_copy));

    /* Check diff block has both green-dominant (+) and red-dominant (-) pixels */
    bool has_green = false;
    bool has_red = false;
    for (int y = r_diff.y1 + 20; y <= r_diff.y2 - 2; y++) {
        for (int x = r_diff.x1 + 2; x <= r_diff.x2 - 2; x += 4) {
            uint32_t c = (uint32_t)px_at(x, y);
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t g = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            if (g > r + 15u && g > b + 5u) has_green = true;
            if (r > g + 15u && r > b + 5u) has_red = true;
        }
    }
    CHECK(has_green);
    CHECK(has_red);

    /* Hover cursor over diff [Copy] -> POINTER; click copies raw patch */
    int16_t cx = (int16_t)((r_copy.x1 + r_copy.x2) / 2);
    int16_t cy = (int16_t)((r_copy.y1 + r_copy.y2) / 2);
    egui_input_pointer_move(&ctx, cx, cy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(g_desk_dv_copy_cnt == 1);
    CHECK(strstr(g_desk_dv_copy, "+int new_val = 2;") != NULL);

    /* Hover over table body -> TEXT cursor; drag-select copies substring */
    egui_input_pointer_move(&ctx, (int16_t)(r_tbl.x1 + 10), (int16_t)(r_tbl.y1 + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_touch(&ctx, (int16_t)(r_tbl.x1 + 8), (int16_t)(r_tbl.y1 + 8), true);
    egui_input_touch(&ctx, (int16_t)(r_tbl.x1 + 90), (int16_t)(r_tbl.y1 + 8), true);
    egui_input_touch(&ctx, (int16_t)(r_tbl.x1 + 90), (int16_t)(r_tbl.y1 + 8), false);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    char sel_out[128];
    CHECK(egui_docview_copy_selection(&ctx, dv, sel_out, (uint32_t)sizeof(sel_out)) > 0u);

    /* Dark theme table rendering check */
    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r_tbl));
    GuiColor tbl_hdr = px_at(r_tbl.x1 + 4, r_tbl.y1 + 4);
    GuiColor tbl_row = px_at(r_tbl.x1 + 4, r_tbl.y2 - 6);
    CHECK(tbl_hdr != tbl_row);

#ifdef EGUI_USE_FREETYPE
    static const GuiDocBlock k_ft[2] = {
        { EGUI_DOC_TABLE, 0u, 0u, (const char *)0, 0u, 0u,
          "| \xE6\xA8\xA1\xE5\x9D\x97 | \xE7\x8A\xB6\xE6\x80\x81 |\n"
          "| :--- | ---: |\n"
          "| \xE5\xB7\xAE\xE5\xBC\x82\xE5\x9D\x97 | \xE9\x80\x9A\xE8\xBF\x87 |",
          0u, 1u },
        { EGUI_DOC_DIFF, 0u, 0u, "ft.diff", 7u, 0u,
          "@@ -1 +1 @@\n-\xE6\x97\xA7\xE6\x96\x87\xE6\x9C\xAC\n+\xE6\x96\xB0\xE6\x96\x87\xE6\x9C\xAC",
          0u, 2u }
    };
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx fdv = egui_add_node(&fctx, froot, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&fctx, fdv, 500, 260);
    CHECK(egui_docview_set_blocks(&fctx, fdv, k_ft, 2u));
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiRect fr0 = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&fctx, fdv, 0u, &fr0));
    GuiColor tbg = px_at(fr0.x1 + 2, fr0.y1 + 2);
    bool ft_painted = false;
    for (int y = fr0.y1 + 4; y < fr0.y2 - 2 && !ft_painted; y += 2) {
        for (int x = fr0.x1 + 4; x < fr0.x2 - 4; x += 4) {
            if (px_at(x, y) != tbg) {
                ft_painted = true;
                break;
            }
        }
    }
    CHECK(ft_painted);
    egui_input_focus_next(&fctx);
    egui_input_key_mod(&fctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    char ft_out[256];
    CHECK(egui_docview_copy_selection(&fctx, fdv, ft_out, (uint32_t)sizeof(ft_out)) > 20u);
    CHECK(strstr(ft_out, "\xE6\xA8\xA1\xE5\x9D\x97") != NULL);
    CHECK(strstr(ft_out, "\xE6\x96\xB0\xE6\x96\x87\xE6\x9C\xAC") != NULL);
    egui_ft_destroy(ft);
#endif
}

typedef struct {
    GuiCtx *ctx;
    GuiIdx ta;
    uint16_t tok_start;
    uint16_t tok_end;
    int cmd_count;
    uint32_t cmd_id;
    int ta_submit_count;
    bool ac_suppress;
} DeskPalState;

static const GuiCmdItem g_desk_cmds[10] = {
    { "Toggle Theme",       "Appearance", "Ctrl+D", 1u },
    { "Switch to AI Tab",   "Navigation", "Tab 8",  2u },
    { "Run Demo Prompt",    "AI Worker",  NULL,     3u },
    { "Clear Session",      "AI Worker",  "/clear", 4u },
    { "Open Modal Dialog",  "Overlays",   NULL,     5u },
    { "Open Drawer Panel",  "Overlays",   NULL,     6u },
    { "Inspect DocView",    "Workspace",  NULL,     7u },
    { "Verify Build",       "Build",      NULL,     8u },
    { "Format Codebase",    "Tools",      NULL,     9u },
    { "Export Logs",        "Tools",      NULL,     10u }
};

static const GuiAutoItem g_desk_slash[4] = {
    { "/help",  "Show commands",     "/help ",  1u },
    { "/diff",  "Preview diff card", "/diff ",  2u },
    { "/table", "Render table",      "/table ", 3u },
    { "/clear", "Reset chat",        "/clear",  4u }
};

static const GuiAutoItem g_desk_mentions[3] = {
    { "@src/egui_docview.c", "Streaming DocView", "@src/egui_docview.c ", 10u },
    { "@src/egui_palette.c", "Command Palette",   "@src/egui_palette.c ", 11u },
    { "@include/egui.h",     "Public API",        "@include/egui.h ",     12u }
};

static void on_desk_cmd_select(uint16_t idx, uint32_t id, void *user)
{
    (void)idx;
    DeskPalState *st = (DeskPalState *)user;
    if (!st) return;
    st->cmd_count++;
    st->cmd_id = id;
}

static bool on_desk_shortcut(GuiKey key, uint8_t mods, void *user)
{
    (void)mods;
    DeskPalState *st = (DeskPalState *)user;
    if (key == EGUI_KEY_CMD_PALETTE && st && st->ctx) {
        egui_cmdpalette_open(st->ctx, g_desk_cmds, 10u, "Type command...",
                             on_desk_cmd_select, NULL);
        return true;
    }
    return false;
}

static void on_desk_ac_pick(uint16_t idx, const GuiAutoItem *item, void *user)
{
    (void)idx;
    DeskPalState *st = (DeskPalState *)user;
    if (!st || !st->ctx || !item) return;
    const char *ins = item->insert ? item->insert : item->label;
    st->ac_suppress = true;
    (void)egui_textarea_replace_range(st->ctx, st->ta, st->tok_start, st->tok_end, ins);
    st->ac_suppress = false;
}

static void on_desk_ta_change(GuiIdx node, const char *text, void *user)
{
    DeskPalState *st = (DeskPalState *)user;
    if (!st || !st->ctx || st->ac_suppress || !text || node != st->ta) return;
    uint16_t caret = egui_textarea_get_caret(st->ctx, node);
    uint16_t ts = caret;
    while (ts > 0u && text[ts - 1u] != ' ' && text[ts - 1u] != '\n') ts--;
    if (ts < caret && (text[ts] == '/' || text[ts] == '@')) {
        GuiRect anchor;
        if (!egui_textarea_caret_rect(st->ctx, node, &anchor)) return;
        st->tok_start = ts;
        st->tok_end = caret;
        const char *flt = text + ts + 1u;
        if (text[ts] == '/') {
            egui_autocomplete_open(st->ctx, node, anchor, "Slash Commands", g_desk_slash, 4u,
                                   flt, on_desk_ac_pick, NULL);
        } else {
            egui_autocomplete_open(st->ctx, node, anchor, "Context Files", g_desk_mentions, 3u,
                                   flt, on_desk_ac_pick, NULL);
        }
    } else {
        egui_autocomplete_close(st->ctx);
    }
}

static void on_desk_ta_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    DeskPalState *st = (DeskPalState *)user;
    if (st) st->ta_submit_count++;
}

static void test_palette_and_autocomplete_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    (void)egui_add_node(&ctx, root, TAG_BOX, CLS_GROW);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, CLS_GROW);
    egui_set_size(&ctx, ta, 600, 72);

    static char prompt_buf[256];
    prompt_buf[0] = '\0';
    CHECK(egui_textarea_bind(&ctx, ta, prompt_buf, (uint16_t)sizeof(prompt_buf), "Prompt"));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);

    DeskPalState ds;
    memset(&ds, 0, sizeof(ds));
    ds.ctx = &ctx;
    ds.ta = ta;
    egui_set_user_data(&ctx, &ds);
    egui_set_on_shortcut(&ctx, on_desk_shortcut);
    egui_textarea_set_on_change(&ctx, ta, on_desk_ta_change);
    egui_textarea_set_on_submit(&ctx, ta, on_desk_ta_submit);
    egui_layout(&ctx);

    /* Open Command Palette in Light theme: cursor, IME rect, wheel scroll, light vs dark pixel */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    GuiRect cp_r = { 0, 0, 0, 0 }, cp_ir = { 0, 0, 0, 0 }, ime_r = { 0, 0, 0, 0 };
    CHECK(egui_cmdpalette_rect(&ctx, &cp_r));
    CHECK(egui_cmdpalette_item_rect(&ctx, 1u, &cp_ir));
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    CHECK(ime_r.x1 > cp_r.x1 && ime_r.y1 >= cp_r.y1 && ime_r.y2 < cp_ir.y1);

    egui_input_pointer_move(&ctx, (int16_t)(cp_r.x1 + 30), (int16_t)(cp_r.y1 + 16));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(cp_ir.x1 + 20), (int16_t)(cp_ir.y1 + 10));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor light_hdr = px_at(cp_r.x1 + 14, cp_r.y1 + 14);

    /* Wheel scroll advances visible rows on 10-item list */
    egui_input_wheel(&ctx, (int16_t)(cp_ir.x1 + 10), (int16_t)(cp_ir.y1 + 10), 0, 36);
    CHECK(ctx.cmdpalette.scroll_row > 0u);

    /* Switch to Dark theme and verify palette pixels change */
    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor dark_hdr = px_at(cp_r.x1 + 14, cp_r.y1 + 14);
    CHECK(dark_hdr != light_hdr);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(ds.cmd_count == 1);

    /* Bottom-positioned textarea prompt '/' & '@' autocomplete -> ABOVE-caret placement */
    egui_set_theme(&ctx, &g_pc_light_sheet);
    egui_layout(&ctx);
    const GuiNode *tan = &ctx.nodes[ta];
    egui_input_touch(&ctx, (int16_t)(tan->x + 10), (int16_t)(tan->y + 10), true);
    egui_input_touch(&ctx, (int16_t)(tan->x + 10), (int16_t)(tan->y + 10), false);
    CHECK(ctx.focused_node == ta);

    egui_input_text(&ctx, "/di");
    CHECK(egui_autocomplete_is_open(&ctx));
    GuiRect caret_r = { 0, 0, 0, 0 }, ac_r = { 0, 0, 0, 0 }, ac_ir = { 0, 0, 0, 0 };
    CHECK(egui_textarea_caret_rect(&ctx, ta, &caret_r));
    CHECK(egui_autocomplete_rect(&ctx, &ac_r));
    CHECK(egui_autocomplete_item_rect(&ctx, 0u, &ac_ir));
    CHECK(ac_r.y2 < caret_r.y1);

    egui_input_pointer_move(&ctx, (int16_t)(ac_ir.x1 + 10), (int16_t)(ac_ir.y1 + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(strcmp(prompt_buf, "/diff ") == 0);
    CHECK(ds.ta_submit_count == 0);

    /* Ctrl+Z undoes autocomplete replacement */
    egui_input_key_mod(&ctx, EGUI_KEY_UNDO, EGUI_MOD_CTRL, true);
    CHECK(strcmp(prompt_buf, "/di") == 0);

    /* Trigger @ mention completion and render in dark theme */
    egui_input_text(&ctx, " @doc");
    CHECK(egui_autocomplete_is_open(&ctx));
    CHECK(egui_autocomplete_match_count(&ctx) >= 1u);
    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(strcmp(prompt_buf, "/di @src/egui_docview.c ") == 0);

#ifdef EGUI_USE_FREETYPE
    static const GuiCmdItem k_ft_cmds[2] = {
        { "\xE5\x88\x87\xE6\x8D\xA2\xE4\xB8\xBB\xE9\xA2\x98", "\xE5\xA4\x96\xE8\xA7\x82", "Ctrl+D", 1u },
        { "\xE6\xB8\x85\xE7\xA9\xBA\xE5\xAF\xB9\xE8\xAF\x9D", "AI", "/clear", 2u }
    };
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, egui_ft_backend(ft));
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    egui_layout(&fctx);
    egui_cmdpalette_open(&fctx, k_ft_cmds, 2u, "\xE8\xBE\x93\xE5\x85\xA5\xE5\x91\xBD\xE4\xBB\xA4...",
                         NULL, NULL);
    CHECK(egui_cmdpalette_match_count(&fctx) == 2u);
    egui_input_text(&fctx, "\xE6\xB8\x85\xE7\xA9\xBA");
    CHECK(egui_cmdpalette_match_count(&fctx) == 1u);
    GuiRect fr = { 0, 0, 0, 0 };
    CHECK(egui_cmdpalette_rect(&fctx, &fr));
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fr.x1 + 12, fr.y1 + 12);
    bool ft_cp_drawn = false;
    for (int y = fr.y1 + 6; y < fr.y2 - 6 && !ft_cp_drawn; y += 2) {
        for (int x = fr.x1 + 6; x < fr.x2 - 6; x += 4) {
            if (px_at(x, y) != fbg) {
                ft_cp_drawn = true;
                break;
            }
        }
    }
    CHECK(ft_cp_drawn);
    egui_ft_destroy(ft);
#endif
}

static void dt_sleep_us(long usec)
{
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = usec * 1000L;
    nanosleep(&ts, NULL);
}

typedef struct {
    GuiWorkerQueue *q;
    GuiCancelToken *cancel;
    const char *src_md;
    uint32_t src_len;
    uint32_t job_id;
    uint32_t pushed_events;
} DtStreamProdArgs;

static void dt_wake_inc_cb(void *user)
{
    egui_atomic_u32 *cnt = (egui_atomic_u32 *)user;
    if (cnt) atomic_fetch_add_explicit(cnt, 1u, memory_order_relaxed);
}

static void dt_push_wait(GuiWorkerQueue *q, const GuiWorkerEvent *ev, uint32_t *pushed)
{
    while (!egui_worker_queue_push(q, ev)) {
        dt_sleep_us(500L);
    }
    if (pushed) (*pushed)++;
}

static void *dt_stream_producer_thread(void *arg)
{
    DtStreamProdArgs *pa = (DtStreamProdArgs *)arg;
    GuiWorkerEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.job_id = pa->job_id;
    ev.kind = EGUI_WORKER_EV_TOOL_START;
    ev.flags = EGUI_DOC_STATUS_RUNNING;
    snprintf(ev.text, sizeof(ev.text), "inspect_worker(\"src/egui_async.c\")");
    ev.len = (uint16_t)strlen(ev.text);
    dt_push_wait(pa->q, &ev, &pa->pushed_events);
    dt_sleep_us(1000L);

    memset(&ev, 0, sizeof(ev));
    ev.job_id = pa->job_id;
    ev.kind = EGUI_WORKER_EV_TOOL_OUTPUT;
    ev.flags = EGUI_DOC_STATUS_OK;
    snprintf(ev.text, sizeof(ev.text), "Verified SPSC lock-free ring (0 malloc, UTF-8 safe).");
    ev.len = (uint16_t)strlen(ev.text);
    dt_push_wait(pa->q, &ev, &pa->pushed_events);

    /* Stream Markdown in 48-byte UTF-8-aligned slices so GUI thread interleaves cleanly */
    uint32_t off = 0u;
    while (off < pa->src_len) {
        uint32_t orig_end = off + 48u;
        if (orig_end > pa->src_len) orig_end = pa->src_len;
        uint32_t end = orig_end;
        if (end < pa->src_len) {
            uint32_t steps = 0u;
            while (end > off && (((uint8_t)pa->src_md[end] & 0xC0u) == 0x80u) && steps < 4u) {
                end--;
                steps++;
            }
            if (end == off || (((uint8_t)pa->src_md[end] & 0xC0u) == 0x80u)) end = orig_end;
        }
        uint16_t slice = (uint16_t)(end - off);
        memset(&ev, 0, sizeof(ev));
        ev.job_id = pa->job_id;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.len = slice;
        memcpy(ev.text, pa->src_md + off, slice);
        ev.text[slice] = '\0';
        dt_push_wait(pa->q, &ev, &pa->pushed_events);
        off = end;
        dt_sleep_us(500L);
    }

    memset(&ev, 0, sizeof(ev));
    ev.job_id = pa->job_id;
    ev.kind = EGUI_WORKER_EV_DONE;
    dt_push_wait(pa->q, &ev, &pa->pushed_events);
    return NULL;
}

typedef struct {
    uint32_t active_job_id;
    char tool_title[96];
    char tool_output[256];
    uint8_t tool_status;
    char md_buf[2048];
    uint32_t md_len;
    uint32_t ignored_stale;
    uint32_t delta_events;
    bool changed;
    bool done;
    bool cancelled;
} DtStreamConsState;

static void dt_stream_consume_cb(const GuiWorkerEvent *ev, void *user)
{
    DtStreamConsState *st = (DtStreamConsState *)user;
    if (!ev || !st) return;
    if (ev->job_id != st->active_job_id) {
        st->ignored_stale++;
        return;
    }
    switch (ev->kind) {
    case EGUI_WORKER_EV_TOOL_START:
        snprintf(st->tool_title, sizeof(st->tool_title), "%.*s", (int)ev->len, ev->text);
        st->tool_status = ev->flags;
        st->changed = true;
        break;
    case EGUI_WORKER_EV_TOOL_OUTPUT:
        snprintf(st->tool_output, sizeof(st->tool_output), "%.*s", (int)ev->len, ev->text);
        st->tool_status = ev->flags;
        st->changed = true;
        break;
    case EGUI_WORKER_EV_TEXT_DELTA: {
        st->delta_events++;
        uint32_t avail = (uint32_t)(sizeof(st->md_buf) - 1u - st->md_len);
        uint32_t copy = (ev->len < avail) ? (uint32_t)ev->len : avail;
        if (copy > 0u) {
            memcpy(st->md_buf + st->md_len, ev->text, copy);
            st->md_len += copy;
            st->md_buf[st->md_len] = '\0';
            st->changed = true;
        }
        break;
    }
    case EGUI_WORKER_EV_DONE:
        st->done = true;
        st->changed = true;
        break;
    case EGUI_WORKER_EV_CANCELLED:
        st->cancelled = true;
        break;
    default:
        break;
    }
}

typedef struct {
    GuiWorkerQueue *q;
    GuiCancelToken *cancel;
    uint32_t job_id;
    uint32_t sent_chunks;
} DtCancelProdArgs;

static void *dt_cancel_producer_thread(void *arg)
{
    DtCancelProdArgs *ca = (DtCancelProdArgs *)arg;
    GuiWorkerEvent ev;
    for (uint32_t i = 0u; i < 200u; i++) {
        if (egui_cancel_is_requested(ca->cancel)) {
            memset(&ev, 0, sizeof(ev));
            ev.job_id = ca->job_id;
            ev.kind = EGUI_WORKER_EV_CANCELLED;
            while (!egui_worker_queue_push(ca->q, &ev)) dt_sleep_us(200L);
            return NULL;
        }
        memset(&ev, 0, sizeof(ev));
        ev.job_id = ca->job_id;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = (int32_t)i;
        snprintf(ev.text, sizeof(ev.text), "delta-%03u ", (unsigned)i);
        ev.len = (uint16_t)strlen(ev.text);
        while (!egui_worker_queue_push(ca->q, &ev)) {
            if (egui_cancel_is_requested(ca->cancel)) break;
            dt_sleep_us(200L);
        }
        ca->sent_chunks++;
        dt_sleep_us(1500L);
    }
    memset(&ev, 0, sizeof(ev));
    ev.job_id = ca->job_id;
    ev.kind = EGUI_WORKER_EV_DONE;
    (void)egui_worker_queue_push(ca->q, &ev);
    return NULL;
}

typedef struct {
    GuiWorkerQueue *q;
    uint32_t total;
} DtStressProdArgs;

static void *dt_stress_producer_thread(void *arg)
{
    DtStressProdArgs *sa = (DtStressProdArgs *)arg;
    for (uint32_t i = 0u; i < sa->total; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 42u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = (int32_t)i;
        while (egui_worker_queue_is_full(sa->q)) dt_sleep_us(10L);
        while (!egui_worker_queue_push(sa->q, &ev)) dt_sleep_us(10L);
    }
    return NULL;
}

static void test_async_worker_stream_desktop(void)
{
    static const char *const k_stream_md =
        "# Async Worker Report · 异步线程流式报告\n"
        "Lock-free SPSC stream with **bold**, *italic*, `code()`, and [docs](egui://async).\n\n"
        "| Layer | Sync Primitive | Allocation |\n"
        "| :--- | :---: | ---: |\n"
        "| Core Ring | C11 Acquire/Release | zero-malloc |\n"
        "| Desktop Port | SDL Thread + `pc_wake()` | static pool |\n\n"
        "```diff src/egui_async.c\n"
        "@@ -1,2 +1,3 @@\n"
        " egui_worker_queue_push(q, &ev);\n"
        "+if (q->wake_cb) q->wake_cb(q->wake_user);\n"
        "```";

    /* Subtest A: Real pthread producer -> GuiWorkerQueue -> DocView render */
    GuiWorkerEvent slots[32];
    GuiWorkerQueue q;
    egui_atomic_u32 wakes;
    atomic_init(&wakes, 0u);
    CHECK(egui_worker_queue_init(&q, slots, 32u, dt_wake_inc_cb, &wakes));

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 620, 460);

    GuiDocBlock blocks[32];
    uint32_t block_cap = 0u;
    bool bound = false;

    DtStreamConsState st;
    memset(&st, 0, sizeof(st));
    st.active_job_id = 1u;

    DtStreamProdArgs pa;
    pa.q = &q;
    pa.cancel = NULL;
    pa.src_md = k_stream_md;
    pa.src_len = (uint32_t)strlen(k_stream_md);
    pa.job_id = 1u;
    pa.pushed_events = 0u;

    pthread_t prod_thr;
    CHECK(pthread_create(&prod_thr, NULL, dt_stream_producer_thread, &pa) == 0);

    for (int iter = 0; iter < 4000 && !st.done; iter++) {
        st.changed = false;
        (void)egui_worker_queue_poll(&q, 8u, dt_stream_consume_cb, &st);
        if (st.changed) {
            uint32_t n = 0u;
            if (st.tool_title[0]) {
                memset(&blocks[n], 0, sizeof(blocks[n]));
                blocks[n].kind = EGUI_DOC_TOOL_CALL;
                blocks[n].flags = st.tool_status;
                blocks[n].title = st.tool_title;
                blocks[n].title_len = (uint16_t)strlen(st.tool_title);
                blocks[n].text = st.tool_output;
                blocks[n].text_len = (uint32_t)strlen(st.tool_output);
                n++;
            }
            if (st.md_len > 0u && n < 32u) {
                n += egui_md_parse_blocks(st.md_buf, st.md_len, &blocks[n], 32u - n);
            }
            if (!bound || n != block_cap) {
                block_cap = n;
                bound = true;
                egui_docview_set_blocks(&ctx, dv, blocks, block_cap);
            } else {
                egui_docview_notify_changed(&ctx, dv, true);
            }
            egui_render_frame(&ctx, g_tile_ptrs);
        } else {
            dt_sleep_us(500L);
        }
    }
    CHECK(pthread_join(prod_thr, NULL) == 0);

    CHECK(st.done);
    CHECK(egui_worker_queue_dropped(&q) == 0u);
    CHECK(atomic_load_explicit(&wakes, memory_order_acquire) == pa.pushed_events);
    CHECK(st.md_len == pa.src_len);
    CHECK(memcmp(st.md_buf, k_stream_md, pa.src_len) == 0);
    CHECK(strcmp(st.tool_title, "inspect_worker(\"src/egui_async.c\")") == 0);
    CHECK(st.tool_status == EGUI_DOC_STATUS_OK);

    bool saw_heading = false, saw_table = false, saw_diff = false;
    for (uint32_t i = 0u; i < block_cap; i++) {
        if (blocks[i].kind == EGUI_DOC_HEADING) saw_heading = true;
        if (blocks[i].kind == EGUI_DOC_TABLE) saw_table = true;
        if (blocks[i].kind == EGUI_DOC_DIFF) saw_diff = true;
    }
    CHECK(saw_heading && saw_table && saw_diff);

    /* Render Light + Dark frames and verify visible pixels */
    cap_clear(0x00000000u);
    egui_invalidate(&ctx, (GuiRect){ 0, 0, 639, 479 });
    egui_render_frame(&ctx, g_tile_ptrs);
    bool light_diff = false;
    GuiColor base_light = px_at(620, 10);
    for (int y = 20; y < 380 && !light_diff; y += 8) {
        for (int x = 20; x < 500; x += 8) {
            if (px_at(x, y) != base_light) { light_diff = true; break; }
        }
    }
    CHECK(light_diff);

    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_render_frame(&ctx, g_tile_ptrs);
    bool dark_diff = false;
    GuiColor base_dark = px_at(620, 10);
    for (int y = 20; y < 380 && !dark_diff; y += 8) {
        for (int x = 20; x < 500; x += 8) {
            if (px_at(x, y) != base_dark) { dark_diff = true; break; }
        }
    }
    CHECK(dark_diff);
    CHECK(base_dark != base_light);

    /* Subtest B: Mid-stream cancellation + stale job_id filtering */
    egui_worker_queue_reset(&q);
    GuiCancelToken cancel;
    egui_cancel_init(&cancel);

    GuiWorkerEvent stale_ev;
    memset(&stale_ev, 0, sizeof(stale_ev));
    stale_ev.job_id = 1u;
    stale_ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
    snprintf(stale_ev.text, sizeof(stale_ev.text), "STALE");
    stale_ev.len = 5u;
    CHECK(egui_worker_queue_push(&q, &stale_ev));

    DtStreamConsState cst;
    memset(&cst, 0, sizeof(cst));
    cst.active_job_id = 2u;

    DtCancelProdArgs ca;
    ca.q = &q;
    ca.cancel = &cancel;
    ca.job_id = 2u;
    ca.sent_chunks = 0u;

    pthread_t cthr;
    CHECK(pthread_create(&cthr, NULL, dt_cancel_producer_thread, &ca) == 0);
    for (int iter = 0; iter < 4000 && !cst.cancelled && !cst.done; iter++) {
        (void)egui_worker_queue_poll(&q, 16u, dt_stream_consume_cb, &cst);
        if (cst.delta_events >= 3u && !egui_cancel_is_requested(&cancel)) {
            egui_cancel_request(&cancel);
        }
        dt_sleep_us(500L);
    }
    CHECK(pthread_join(cthr, NULL) == 0);
    CHECK(cst.ignored_stale == 1u);
    CHECK(cst.cancelled);
    CHECK(!cst.done);
    CHECK(ca.sent_chunks >= 3u && ca.sent_chunks < 200u);
    CHECK(strncmp(cst.md_buf, "delta-000", 9) == 0);

    /* Subtest C: 10,000-event lock-free concurrent SPSC stress test */
    GuiWorkerEvent stress_slots[16];
    GuiWorkerQueue sq;
    CHECK(egui_worker_queue_init(&sq, stress_slots, 16u, NULL, NULL));

    DtStressProdArgs sa;
    sa.q = &sq;
    sa.total = 10000u;
    pthread_t sthr;
    CHECK(pthread_create(&sthr, NULL, dt_stress_producer_thread, &sa) == 0);

    uint32_t recvd = 0u;
    int32_t expected_code = 0;
    bool seq_ok = true;
    for (int spin = 0; spin < 2000000 && recvd < sa.total; spin++) {
        GuiWorkerEvent ev;
        if (egui_worker_queue_pop(&sq, &ev)) {
            if (ev.code != expected_code || ev.job_id != 42u) seq_ok = false;
            expected_code++;
            recvd++;
        } else {
            dt_sleep_us(5L);
        }
    }
    CHECK(pthread_join(sthr, NULL) == 0);
    CHECK(recvd == 10000u);
    CHECK(seq_ok);
    CHECK(egui_worker_queue_dropped(&sq) == 0u);
}

int main(void)
{
    g_tile_ptrs[0] = g_tiles[0];
    g_tile_ptrs[1] = g_tiles[1];

    test_desktop_types_and_32_classes();
    test_alpha_blend_and_aa_rounded();
    test_resize_hover_and_cursor();
    test_scroll_container_and_wheel();
    test_utf8_text_input_and_ime();
#ifdef EGUI_USE_FREETYPE
    test_freetype_utf8_and_multisize();
#endif
    test_widgets_desktop();
    test_image_widget_desktop();
    test_wrap_utf8_and_visible_desktop();
    test_overlay_modal_tooltip_toast_desktop();
    test_tabs_and_spinbox_desktop();
    test_canvas_and_spinner_desktop();
    test_virtual_list_desktop();
    test_scrollbar_menu_and_drag_select_desktop();
    test_extended_cursors_and_h_scrollbar();
    test_anim_and_flex_wrap_desktop();
    test_input_password_readonly_filter_desktop();
    test_list_enhancements_desktop();
    test_tabs_enhancements_desktop();
    test_menubar_and_cascading_desktop();
    test_splitter_desktop();
    test_accordion_desktop();
    test_tree_desktop();
    test_textarea_desktop();
    test_keyboard_desktop();
    test_roller_desktop();
    test_pageview_desktop();
    test_arc_led_desktop();
    test_chart_desktop();
    test_gauge_desktop();
    test_combobox_desktop();
    test_pickers_desktop();
    test_popover_drawer_desktop();
    test_nav_widgets_desktop();
    test_gridview_desktop();
    test_richtext_dialogs_desktop();
    test_key_mods_and_prompt_desktop();
    test_textarea_undo_redo_and_mono_desktop();
    test_richtext_code_selection_desktop();
    test_docview_desktop();
    test_docview_inline_md_desktop();
    test_docview_diff_and_table_desktop();
    test_palette_and_autocomplete_desktop();
    test_async_worker_stream_desktop();

    if (g_fail == 0) {
        printf("PASSED: %d desktop checks, 0 failures\n", g_checks);
        return 0;
    }
    printf("FAILED: %d of %d desktop checks\n", g_fail, g_checks);
    return 1;
}
