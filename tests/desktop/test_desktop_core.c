#include "test_desktop_common.h"
#include "font_ui.h"
#include "pc_style_light.h"
#include <stdlib.h>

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

    if (fb) {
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

        /* Bold Latin + CJK fallback (including FT_GlyphSlot_Embolden when CJK lacks bold) */
        static GuiColor reg_buf[480 * 64];
        static GuiColor bold_buf[480 * 64];
        for (size_t i = 0; i < 480u * 64u; i++) {
            reg_buf[i] = 0xFFFFFFFFu;
            bold_buf[i] = 0xFFFFFFFFu;
        }
        GuiRect tr = { 0, 0, 479, 63 };
        fb->paint(fb->user, reg_buf, 480, &tr, &tr, 8, 8, sample, 15u, 0xFF0F172Au);
        fb->paint(fb->user, bold_buf, 480, &tr, &tr, 8, 8, sample,
                  (uint8_t)(15u | EGUI_FONT_BOLD), 0xFF0F172Au);
        size_t bold_diff = 0u;
        for (size_t i = 0; i < 480u * 64u; i++) {
            if (reg_buf[i] != bold_buf[i]) bold_diff++;
        }
        CHECK(bold_diff > 10u);
    }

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

void desk_list_cell(GuiIdx node, uint32_t row, uint8_t col,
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
    CHECK(egui_tick(&ctx, 60u)); /* scrollbar auto-hide timer (1200ms) is still active */
    CHECK(anim_val == 36);
    CHECK(!egui_tick(&ctx, 1200u));
    CHECK(ctx.sb_active_node == EGUI_NULL_IDX);
}

static void test_css_opacity_and_debug_hud(void)
{
    static const CssProp props[] = {
        /* 0: root white 240x160 */
        { PROP_WIDTH, UNIT_PX, {.i16 = 240} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 160} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },
        /* 3: translucent child 40x40 blue @ 50% opacity (alpha ~128) */
        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 40} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF0000FFu} },
        { PROP_OPACITY, UNIT_PX, {.i16 = 128} },
        /* 7: nested opaque green inside 50% parent inherits opacity */
        { PROP_WIDTH, UNIT_PX, {.i16 = 20} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF00FF00u} },
        /* 10: invisible child opacity=0 */
        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 40} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFF0000u} },
        { PROP_OPACITY, UNIT_PX, {.i16 = 0} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 4 },
        { 0x0102u, TAG_BOX, 0u, 0x00000004u, 7, 3 },
        { 0x0103u, TAG_BOX, 0u, 0x00000008u, 10, 4 },
    };
    static const GuiStylesheet sheet = { rules, 4, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(240, 160), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x1u);
    GuiIdx half = egui_add_node(&ctx, root, TAG_BOX, 0x2u);
    (void)egui_add_node(&ctx, half, TAG_BOX, 0x4u);
    (void)egui_add_node(&ctx, root, TAG_BOX, 0x8u);
    egui_layout(&ctx);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* (25, 25) is only in half-blue box (inside 40x40, outside 20x20 green child):
     * blended half blue over white -> R~127, G~127, B=255 */
    uint32_t p_half = px_at(25, 25);
    uint8_t r_half = (uint8_t)((p_half >> 16) & 0xFFu);
    uint8_t b_half = (uint8_t)(p_half & 0xFFu);
    CHECK(r_half > 100u && r_half < 155u);
    CHECK(b_half == 255u);

    /* (5, 5) is inside the 20x20 child inheriting 50% opacity: green over ~white/blue mix */
    uint32_t p_child = px_at(5, 5);
    uint8_t g_child = (uint8_t)((p_child >> 8) & 0xFFu);
    CHECK(g_child > 160u && ((p_child >> 16) & 0xFFu) > 32u);

    /* opacity: 0 red box below (y=45) must leave white background untouched */
    CHECK(px_at(10, 50) == 0xFFFFFFFFu);

    /* Debug HUD + bounds + dirty toggle */
    CHECK(egui_get_debug_flags(&ctx) == EGUI_DEBUG_NONE);
    uint32_t before_hud = px_at(200, 12);
    egui_set_debug_flags(&ctx, (uint8_t)(EGUI_DEBUG_BOUNDS | EGUI_DEBUG_DIRTY | EGUI_DEBUG_HUD));
    CHECK(egui_get_debug_flags(&ctx) == (uint8_t)(EGUI_DEBUG_BOUNDS | EGUI_DEBUG_DIRTY | EGUI_DEBUG_HUD));
    egui_render_frame(&ctx, g_tile_ptrs);
    /* Top-right HUD pill renders dark translucent backdrop over white root */
    CHECK(px_at(200, 12) != before_hud);
    /* Dirty border at screen top-left edge (0,0) changed */
    CHECK(px_at(0, 0) != 0xFFFFFFFFu);
}

static size_t count_diff_pixels(const GuiColor *a, const GuiColor *b, int16_t w, int16_t h)
{
    size_t diff = 0u;
    size_t total = (size_t)w * (size_t)h;
    for (size_t i = 0u; i < total; i++) {
        if (a[i] != b[i]) diff++;
    }
    return diff;
}

static void test_ime_combobox_and_palette(void)
{
    static const char *items[] = { "alpha", "beta", "gamma" };
    static const GuiCmdItem cmds[] = {
        { "Open File", "File", "Ctrl+O", 1u },
        { "Toggle Theme", "View", "F2", 2u },
    };
    static GuiColor snap[640 * 320];

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 320);
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, CLS_CARD);
    char cbuf[64] = { 0 };
    CHECK(egui_combobox_bind(&ctx, cb, cbuf, (uint16_t)sizeof(cbuf), "Search..."));
    CHECK(egui_combobox_set_items(&ctx, cb, items, 3u));
    egui_set_size(&ctx, cb, 220, 34);
    egui_layout(&ctx);

    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == cb);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    memcpy(snap, g_cap, sizeof(snap));

    GuiRect r0 = { 0, 0, 0, 0 }, r1 = { 0, 0, 0, 0 };
    CHECK(egui_input_get_ime_rect(&ctx, &r0));
    egui_input_set_composition(&ctx, "pinyin");
    CHECK(ctx.has_dirty);
    CHECK(egui_input_get_ime_rect(&ctx, &r1));
    CHECK(r1.x2 > r0.x2);

    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(count_diff_pixels(snap, g_cap, 640, 320) > 10u);
    egui_input_set_composition(&ctx, NULL);

    /* Command palette composition invalidates box, widens IME rect, and paints preedit */
    egui_cmdpalette_open(&ctx, cmds, 2u, "Type command...", NULL, NULL);
    CHECK(egui_cmdpalette_is_open(&ctx));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    memcpy(snap, g_cap, sizeof(snap));

    CHECK(egui_input_get_ime_rect(&ctx, &r0));
    egui_input_set_composition(&ctx, "nihao");
    CHECK(ctx.has_dirty);
    CHECK(egui_input_get_ime_rect(&ctx, &r1));
    CHECK(r1.x2 > r0.x2);

    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(count_diff_pixels(snap, g_cap, 640, 320) > 10u);

    /* Sub-composition cursor & target clause highlight (UTF-8 codepoint -> byte offsets) */
    memcpy(snap, g_cap, sizeof(snap));
    egui_input_set_composition_ex(&ctx, "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C", 1, 2);
    CHECK(ctx.ime_cursor == 3u);
    CHECK(ctx.ime_sel_len == 6u);
    egui_render_frame(&ctx, g_tile_ptrs);
    memcpy(snap, g_cap, sizeof(snap));

    egui_input_set_composition_ex(&ctx, "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C", 1, 0);
    CHECK(ctx.ime_cursor == 3u);
    CHECK(ctx.ime_sel_len == 0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(count_diff_pixels(snap, g_cap, 640, 320) > 0u);

    egui_input_set_composition_ex(&ctx, "ab", 999, 999);
    CHECK(ctx.ime_cursor == 2u);
    CHECK(ctx.ime_sel_len == 0u);
    egui_input_set_composition_ex(&ctx, "ab", -1, -3);
    CHECK(ctx.ime_cursor == 2u);
    CHECK(ctx.ime_sel_len == 0u);
    egui_input_set_composition(&ctx, NULL);
    CHECK(ctx.ime_comp[0] == '\0' && ctx.ime_cursor == 0u && ctx.ime_sel_len == 0u);
    egui_cmdpalette_close(&ctx);
}

static void test_clear_size_restores_css_layout(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 400} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 300} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 180} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x00000001u, 0, 3 },
        { 0x0101u, TAG_BOX, 0u, 0x00000002u, 3, 2 },
    };
    static const GuiStylesheet sheet = { rules, 2, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 300), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x1u);
    GuiIdx side = egui_add_node(&ctx, root, TAG_BOX, 0x2u);
    egui_layout(&ctx);
    CHECK(ctx.nodes[side].w == 180 && ctx.nodes[side].h == 300);

    /* Pin to zero height (simulating collapse), hide, then reopen and clear pinned size */
    egui_set_size(&ctx, side, 0, 0);
    egui_set_visible(&ctx, side, false);
    egui_layout(&ctx);
    CHECK(ctx.nodes[side].w == 0 && ctx.nodes[side].h == 0);

    egui_clear_size(&ctx, side);
    egui_set_visible(&ctx, side, true);
    egui_layout(&ctx);
    CHECK((ctx.nodes[side].reserved & EGUI_SIZE_PINNED) == 0u);
    CHECK(ctx.nodes[side].w == 180 && ctx.nodes[side].h == 300);
}

static uint16_t g_desk_scroll_sel_idx;
static uint16_t g_desk_scroll_menu_idx;
static int g_desk_scroll_menu_picks;

static void on_desk_scroll_sel(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_desk_scroll_sel_idx = index;
}

static void on_desk_scroll_menu_pick(uint16_t index, void *user)
{
    (void)user;
    g_desk_scroll_menu_picks++;
    g_desk_scroll_menu_idx = index;
}

static void test_scrollable_popups_and_toast_queue_desktop(void)
{
    static const char *const opts[20] = {
        "Item00", "Item01", "Item02", "Item03", "Item04",
        "Item05", "Item06", "Item07", "Item08", "Item09",
        "Item10", "Item11", "Item12", "Item13", "Item14",
        "Item15", "Item16", "Item17", "Item18", "Item19"
    };
    static GuiMenuItem m_items[30];
    static const char *const m_names[30] = {
        "M00", "M01", "M02", "M03", "M04", "M05", "M06", "M07", "M08", "M09",
        "M10", "M11", "M12", "M13", "M14", "M15", "M16", "M17", "M18", "M19",
        "M20", "M21", "M22", "M23", "M24", "M25", "M26", "M27", "M28", "M29"
    };
    for (int i = 0; i < 30; i++) {
        m_items[i].label = m_names[i];
        m_items[i].flags = 0u;
        m_items[i].shortcut = NULL;
        m_items[i].submenu = NULL;
        m_items[i].submenu_count = 0u;
    }

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, CLS_CARD);
    egui_set_size(&ctx, sel, 180, 32);
    CHECK(egui_select_set_options(&ctx, sel, opts, 20u, 0u));
    egui_select_set_on_change(&ctx, sel, on_desk_scroll_sel);
    egui_layout(&ctx);

    /* Open SELECT popup -> capped height, wheel scrolls, click picks scrolled row */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 20),
                     (int16_t)(ctx.nodes[sel].y + 16), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 20),
                     (int16_t)(ctx.nodes[sel].y + 16), false);
    CHECK(ctx.open_select == sel);
    GuiRect pr;
    int16_t ih = 0;
    CHECK(egui_select_popup_rect(&ctx, sel, &pr, &ih));
    CHECK((pr.y2 - pr.y1 + 1) <= (int16_t)EGUI_SELECT_MAX_VISIBLE * ih + 8);
    CHECK(ctx.select_scroll == 0u);

    int16_t px_m = (int16_t)((pr.x1 + pr.x2) / 2);
    int16_t py_top = (int16_t)(pr.y1 + 6);
    egui_input_wheel(&ctx, px_m, (int16_t)((pr.y1 + pr.y2) / 2), 0, 24);
    egui_input_wheel(&ctx, px_m, (int16_t)((pr.y1 + pr.y2) / 2), 0, 24);
    CHECK(ctx.select_scroll == 2u);

    g_desk_scroll_sel_idx = 0u;
    egui_input_touch(&ctx, px_m, py_top, true);
    egui_input_touch(&ctx, px_m, py_top, false);
    CHECK(ctx.open_select == EGUI_NULL_IDX);
    CHECK(egui_select_get_index(&ctx, sel) == 2u && g_desk_scroll_sel_idx == 2u);

    /* Open SELECT again and press END -> scrolls to last option and commits on ENTER */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 20),
                     (int16_t)(ctx.nodes[sel].y + 16), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 20),
                     (int16_t)(ctx.nodes[sel].y + 16), false);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(ctx.select_scroll > 0u);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(egui_select_get_index(&ctx, sel) == 19u);

    /* Long Menu: wheel scrolls and picks scrolled item */
    g_desk_scroll_menu_picks = 0;
    g_desk_scroll_menu_idx = 999u;
    egui_menu_open(&ctx, 20, 20, m_items, 30u, on_desk_scroll_menu_pick);
    GuiRect mr;
    CHECK(egui_menu_rect(&ctx, &mr));
    CHECK(mr.y2 < 320);
    egui_input_wheel(&ctx, (int16_t)((mr.x1 + mr.x2) / 2),
                     (int16_t)((mr.y1 + mr.y2) / 2), 0, 24);
    egui_input_wheel(&ctx, (int16_t)((mr.x1 + mr.x2) / 2),
                     (int16_t)((mr.y1 + mr.y2) / 2), 0, 24);
    CHECK(ctx.menu.scroll_item == 2u);
    int16_t m_top_x = (int16_t)(mr.x1 + 20);
    int16_t m_top_y = (int16_t)(mr.y1 + 6);
    egui_input_touch(&ctx, m_top_x, m_top_y, true);
    egui_input_touch(&ctx, m_top_x, m_top_y, false);
    CHECK(g_desk_scroll_menu_picks == 1 && g_desk_scroll_menu_idx == 2u);

    /* Stacked Toast Queue (EGUI_TOAST_MAX == 4) */
    egui_toast_show(&ctx, "First notice", EGUI_TOAST_INFO, 400u);
    egui_toast_show(&ctx, "Second notice", EGUI_TOAST_SUCCESS, 900u);
    egui_toast_show(&ctx, "Third notice", EGUI_TOAST_WARN, 1500u);
    CHECK(egui_toast_count(&ctx) == 3u);
    GuiRect r0, r1, r2;
    CHECK(egui_toast_rect_at(&ctx, 0u, &r0));
    CHECK(egui_toast_rect_at(&ctx, 1u, &r1));
    CHECK(egui_toast_rect_at(&ctx, 2u, &r2));
    CHECK(r0.y2 < r1.y1 && r1.y2 < r2.y1);

    /* Push 4th and 5th -> capped at 4, oldest evicted */
    egui_toast_show(&ctx, "Fourth notice", EGUI_TOAST_ERROR, 2000u);
    egui_toast_show(&ctx, "Fifth notice", EGUI_TOAST_INFO, 2500u);
    CHECK(egui_toast_count(&ctx) == 4u);
    CHECK(strcmp(ctx.toasts[0].text, "Second notice") == 0);
    CHECK(strcmp(ctx.toasts[3].text, "Fifth notice") == 0);

    /* Staggered expiry compacts queue cleanly */
    (void)egui_tick(&ctx, 1000u);
    CHECK(egui_toast_count(&ctx) == 3u);
    CHECK(strcmp(ctx.toasts[0].text, "Third notice") == 0);
    egui_toast_hide(&ctx);
    CHECK(egui_toast_count(&ctx) == 0u && !egui_toast_is_visible(&ctx));
}

static int g_desk_nested_modal_closes;
static GuiIdx g_desk_nested_modal_last;

static void on_desk_nested_modal_close(GuiIdx modal_node, void *user)
{
    (void)user;
    g_desk_nested_modal_closes++;
    g_desk_nested_modal_last = modal_node;
}

static void test_nested_modal_stack_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx main_btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, main_btn, "Main");
    egui_set_size(&ctx, main_btn, 100, 32);

    GuiIdx mod_a = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, mod_a, 320, 220);
    GuiIdx btn_a1 = egui_add_node(&ctx, mod_a, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn_a1, "A1");
    egui_set_size(&ctx, btn_a1, 80, 32);
    GuiIdx btn_a2 = egui_add_node(&ctx, mod_a, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn_a2, "A2");
    egui_set_size(&ctx, btn_a2, 80, 32);

    GuiIdx mod_b = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, mod_b, 200, 120);
    GuiIdx btn_b1 = egui_add_node(&ctx, mod_b, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, btn_b1, "B1");
    egui_set_size(&ctx, btn_b1, 80, 32);

    egui_layout(&ctx);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == main_btn);
    CHECK(egui_modal_depth(&ctx) == 0u && egui_modal_top(&ctx) == EGUI_NULL_IDX);

    g_desk_nested_modal_closes = 0;
    g_desk_nested_modal_last = EGUI_NULL_IDX;

    /* Push modal A */
    egui_modal_open(&ctx, mod_a, false, on_desk_nested_modal_close);
    CHECK(egui_modal_depth(&ctx) == 1u && egui_modal_top(&ctx) == mod_a);
    CHECK(ctx.focused_node == btn_a1);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn_a2);

    /* Push nested modal B */
    egui_modal_open(&ctx, mod_b, true, on_desk_nested_modal_close);
    CHECK(egui_modal_depth(&ctx) == 2u && egui_modal_top(&ctx) == mod_b);
    CHECK(ctx.focused_node == btn_b1);
    /* Focus cannot escape modal B via Tab */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn_b1);
    /* Hit test inside mod_a but outside mod_b does not hit btn_a1 */
    GuiIdx hit_out = egui_hit_test(&ctx, (int16_t)(ctx.nodes[btn_a1].x + 4),
                                   (int16_t)(ctx.nodes[btn_a1].y + 4));
    CHECK(hit_out != btn_a1);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Tap outside modal B -> dismiss_backdrop closes only B and restores focus to btn_a2 */
    egui_input_touch(&ctx, 5, 5, true);
    egui_input_touch(&ctx, 5, 5, false);
    CHECK(g_desk_nested_modal_closes == 1 && g_desk_nested_modal_last == mod_b);
    CHECK(egui_modal_depth(&ctx) == 1u && egui_modal_top(&ctx) == mod_a);
    CHECK(ctx.focused_node == btn_a2);

    /* Re-open modal B then close via Escape */
    egui_modal_open(&ctx, mod_b, true, on_desk_nested_modal_close);
    CHECK(egui_modal_depth(&ctx) == 2u && egui_modal_top(&ctx) == mod_b);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(g_desk_nested_modal_closes == 2 && g_desk_nested_modal_last == mod_b);
    CHECK(egui_modal_depth(&ctx) == 1u && egui_modal_top(&ctx) == mod_a);

    /* Close modal A via Escape -> restores main_btn */
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(g_desk_nested_modal_closes == 3 && g_desk_nested_modal_last == mod_a);
    CHECK(egui_modal_depth(&ctx) == 0u && egui_modal_top(&ctx) == EGUI_NULL_IDX);
    CHECK(ctx.focused_node == main_btn);

    /* Stack cleanup on node delete */
    egui_modal_open(&ctx, mod_a, false, NULL);
    egui_modal_open(&ctx, mod_b, true, NULL);
    CHECK(egui_modal_depth(&ctx) == 2u);
    egui_remove_node(&ctx, mod_b);
    CHECK(egui_modal_depth(&ctx) == 1u && egui_modal_top(&ctx) == mod_a);
    egui_modal_close(&ctx);
    CHECK(egui_modal_depth(&ctx) == 0u);
}

static struct {
    int clicks;
    int starts;
    int moves;
    int drops;
    int cancels;
    GuiIdx allow_target;
    GuiIdx last_src;
    GuiIdx last_tgt;
    uint32_t last_pid;
    void *last_pptr;
} g_desk_dnd;

static void on_desk_dnd_src_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_desk_dnd.clicks++;
}

static bool on_desk_dnd_event(GuiIdx source, GuiIdx target, GuiDndEvent ev,
                              int16_t x, int16_t y, uint32_t payload_id,
                              void *payload_ptr, void *user)
{
    (void)x;
    (void)y;
    (void)user;
    g_desk_dnd.last_src = source;
    g_desk_dnd.last_tgt = target;
    g_desk_dnd.last_pid = payload_id;
    g_desk_dnd.last_pptr = payload_ptr;
    if (ev == EGUI_DND_START) g_desk_dnd.starts++;
    else if (ev == EGUI_DND_MOVE) g_desk_dnd.moves++;
    else if (ev == EGUI_DND_DROP) g_desk_dnd.drops++;
    else if (ev == EGUI_DND_CANCEL) g_desk_dnd.cancels++;
    return target == g_desk_dnd.allow_target;
}

static void test_drag_and_drop_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx src = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, src, "DragMe");
    egui_set_size(&ctx, src, 100, 32);
    egui_set_on_click(&ctx, src, on_desk_dnd_src_click);

    GuiIdx drop_ok = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, drop_ok, 140, 60);
    GuiIdx drop_bad = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, drop_bad, 140, 60);
    egui_layout(&ctx);

    static int payload_tag = 42;
    memset(&g_desk_dnd, 0, sizeof(g_desk_dnd));
    g_desk_dnd.allow_target = drop_ok;
    egui_dnd_set_handler(&ctx, on_desk_dnd_event);

    int16_t sx = (int16_t)(ctx.nodes[src].x + 20);
    int16_t sy = (int16_t)(ctx.nodes[src].y + 16);

    /* 1. Sub-threshold release does NOT activate DnD and triggers normal click */
    CHECK(egui_dnd_begin(&ctx, src, 77u, &payload_tag, "task.md", false));
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_touch(&ctx, (int16_t)(sx + 2), sy, true);
    egui_input_touch(&ctx, (int16_t)(sx + 2), sy, false);
    CHECK(!egui_dnd_is_active(&ctx));
    CHECK(g_desk_dnd.starts == 0 && g_desk_dnd.clicks == 1);

    /* 2. Drag past threshold, hover ok/bad targets, verify ghost + drop border, then drop */
    CHECK(egui_dnd_begin(&ctx, src, 99u, &payload_tag, "agent_plan.md", false));
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_touch(&ctx, (int16_t)(sx + EGUI_DND_THRESHOLD + 4), sy, true);
    CHECK(egui_dnd_is_active(&ctx) && g_desk_dnd.starts == 1);
    CHECK(egui_dnd_source(&ctx) == src && egui_dnd_payload_id(&ctx) == 99u);
    CHECK(egui_dnd_payload_ptr(&ctx) == &payload_tag);

    int16_t ok_x = (int16_t)(ctx.nodes[drop_ok].x + 20);
    int16_t ok_y = (int16_t)(ctx.nodes[drop_ok].y + 20);
    int16_t bad_x = (int16_t)(ctx.nodes[drop_bad].x + 20);
    int16_t bad_y = (int16_t)(ctx.nodes[drop_bad].y + 20);

    egui_input_touch(&ctx, bad_x, bad_y, true);
    CHECK(egui_dnd_target(&ctx) == drop_bad);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_NOT_ALLOWED);

    egui_input_touch(&ctx, ok_x, ok_y, true);
    CHECK(egui_dnd_target(&ctx) == drop_ok);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* Verify drop border on drop_ok top edge */
    CHECK(px_at(ctx.nodes[drop_ok].x + 10, ctx.nodes[drop_ok].y) == EGUI_COL(0x25, 0x63, 0xEB));

    egui_input_touch(&ctx, ok_x, ok_y, false);
    CHECK(!egui_dnd_is_active(&ctx));
    CHECK(g_desk_dnd.drops == 1 && g_desk_dnd.clicks == 1);
    CHECK(g_desk_dnd.last_src == src && g_desk_dnd.last_tgt == drop_ok);
    CHECK(g_desk_dnd.last_pid == 99u && g_desk_dnd.last_pptr == &payload_tag);

    /* 3. Escape cancels active drag */
    CHECK(egui_dnd_begin(&ctx, src, 123u, NULL, "esc", true));
    CHECK(egui_dnd_is_active(&ctx));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_dnd_is_active(&ctx) && g_desk_dnd.cancels == 1);

    /* 4. Deleting source cancels active drag */
    CHECK(egui_dnd_begin(&ctx, src, 124u, NULL, "rm", true));
    CHECK(egui_dnd_is_active(&ctx));
    egui_remove_node(&ctx, src);
    CHECK(!egui_dnd_is_active(&ctx) && g_desk_dnd.cancels == 2);
}

typedef struct {
    int rrect_calls;
    int shadow_calls;
    int image_calls;
    int line_calls;
    int circle_calls;
} MockGpuStats;

static void mock_gpu_begin(void *u, int16_t lw, int16_t lh, uint16_t sq8)
{
    (void)u; (void)lw; (void)lh; (void)sq8;
}
static void mock_gpu_end(void *u) { (void)u; }
static void mock_gpu_rrect(void *u, GuiRect clip, GuiRect box, int16_t rad,
                           GuiColor fc, bool df, int16_t bw, GuiColor bc)
{
    (void)clip; (void)box; (void)rad; (void)fc; (void)df; (void)bw; (void)bc;
    ((MockGpuStats *)u)->rrect_calls++;
}
static void mock_gpu_shadow(void *u, GuiRect clip, GuiRect box, uint8_t rad, uint8_t el)
{
    (void)clip; (void)box; (void)rad; (void)el;
    ((MockGpuStats *)u)->shadow_calls++;
}
static void mock_gpu_image(void *u, GuiRect clip, int16_t x, int16_t y,
                           const GuiImage *img, GuiColor tint)
{
    (void)clip; (void)x; (void)y; (void)img; (void)tint;
    ((MockGpuStats *)u)->image_calls++;
}
static void mock_gpu_line(void *u, GuiRect clip, int16_t x0, int16_t y0,
                          int16_t x1, int16_t y1, int16_t th, GuiColor c)
{
    (void)clip; (void)x0; (void)y0; (void)x1; (void)y1; (void)th; (void)c;
    ((MockGpuStats *)u)->line_calls++;
}
static void mock_gpu_circle(void *u, GuiRect clip, int16_t cx, int16_t cy,
                            int16_t rad, GuiColor c, bool filled)
{
    (void)clip; (void)cx; (void)cy; (void)rad; (void)c; (void)filled;
    ((MockGpuStats *)u)->circle_calls++;
}

static struct {
    GuiCtx *ctx;
    GuiIdx root;
    GuiIdx target;
    int dnd_cancels;
    int ac_closes;
    GuiIdx re_added[2];
} g_reent;

static bool on_reent_dnd(GuiIdx src, GuiIdx tgt, GuiDndEvent ev, int16_t x, int16_t y,
                         uint32_t pid, void *pptr, void *user)
{
    (void)tgt; (void)x; (void)y; (void)pid; (void)pptr; (void)user;
    if (ev == EGUI_DND_CANCEL) {
        g_reent.dnd_cancels++;
        egui_remove_node(g_reent.ctx, src);
        g_reent.re_added[0] = egui_add_node(g_reent.ctx, g_reent.root, TAG_BTN, CLS_PRIMARY);
    }
    return true;
}

static void on_reent_ac_close(void *user)
{
    (void)user;
    g_reent.ac_closes++;
    egui_remove_node(g_reent.ctx, g_reent.target);
}

static void test_memory_safety_regressions(void)
{
    static uint32_t big_img_px[320u * 40u];
    for (size_t i = 0u; i < 320u * 40u; i++) big_img_px[i] = 0xFF336699u;
    GuiImage big_img = { 320u, 40u, EGUI_IMG_ARGB8888, 0u, big_img_px };

    static const char *const sel_opts[] = { "One", "Two" };
    GuiDocBlock dv_blocks[1];
    memset(dv_blocks, 0, sizeof(dv_blocks));
    dv_blocks[0].kind = EGUI_DOC_IMAGE;
    dv_blocks[0].id = 1u;
    dv_blocks[0].title = "img";
    dv_blocks[0].title_len = 3u;
    dv_blocks[0].image = &big_img;

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 640), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    char in_buf[32] = "hello";
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    egui_set_size(&ctx, inp, 160, 32);
    egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "ph");
    ctx.focused_node = inp;
    egui_set_state(&ctx, inp, ST_FOCUSED, true);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    egui_input_set_composition_ex(&ctx, "ab", 1, 1);

    GuiIdx cb = egui_add_node(&ctx, root, TAG_CHECKBOX, 0u);
    egui_set_text(&ctx, cb, "Check");
    egui_set_state(&ctx, cb, ST_CHECKED, true);

    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, CLS_PRIMARY);
    egui_set_size(&ctx, sel, 120, 30);
    egui_select_set_options(&ctx, sel, sel_opts, 2u, 0u);

    GuiIdx sb = egui_add_node(&ctx, root, TAG_SPINBOX, 0u);
    egui_set_size(&ctx, sb, 120, 30);

    GuiIdx sp = egui_add_node(&ctx, root, TAG_SPINNER, 0u);
    egui_set_size(&ctx, sp, 32, 32);

    GuiIdx arc = egui_add_node(&ctx, root, TAG_ARC, 0u);
    egui_set_size(&ctx, arc, 48, 48);

    GuiIdx gauge = egui_add_node(&ctx, root, TAG_GAUGE, 0u);
    egui_set_size(&ctx, gauge, 64, 64);

    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_BODY);
    egui_set_size(&ctx, dv, 180, 120);
    egui_docview_set_blocks(&ctx, dv, dv_blocks, 1u);

    GuiIdx dlg = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, dlg, 200, 120);
    egui_modal_open(&ctx, dlg, true, NULL);

    egui_layout(&ctx);

    /* 1. GPU dummy-buffer safety (full backend & partial-NULL backend) */
    MockGpuStats stats = { 0 };
    GuiRenderBackend full_gpu = {
        &stats, mock_gpu_begin, mock_gpu_end, mock_gpu_rrect,
        mock_gpu_shadow, NULL, mock_gpu_image, mock_gpu_line, mock_gpu_circle
    };
    egui_set_render_backend(&ctx, &full_gpu);
    egui_invalidate(&ctx, (GuiRect){ 0, 0, 479, 639 });
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(stats.rrect_calls > 0 && stats.line_calls > 0 && stats.image_calls > 0);

    GuiRenderBackend empty_gpu = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    egui_set_render_backend(&ctx, &empty_gpu);
    egui_invalidate(&ctx, (GuiRect){ 0, 0, 479, 639 });
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_set_render_backend(&ctx, NULL);

    /* 2. HiDPI software mode with exact heap-sized tile buffers */
    const uint16_t scales[2] = { 257u, 320u };
    for (int si = 0; si < 2; si++) {
        uint16_t sc = scales[si];
        int32_t phys_w = ((int32_t)480 * (int32_t)sc + 128) >> 8;
        size_t cap_px = (size_t)phys_w * (size_t)EGUI_TILE_H;
        GuiColor *htiles[2];
        htiles[0] = (GuiColor *)calloc(cap_px, sizeof(GuiColor));
        htiles[1] = (GuiColor *)calloc(cap_px, sizeof(GuiColor));
        CHECK(htiles[0] != NULL && htiles[1] != NULL);
        egui_set_dpi_scale(&ctx, sc);
        egui_render_rect(&ctx, (GuiRect){ 0, 0, 479, 639 }, htiles);
        egui_render_rect(&ctx, (GuiRect){ 10, 10, 10, 10 }, htiles);
        free(htiles[0]);
        free(htiles[1]);
    }
    egui_set_dpi_scale(&ctx, 256u);

    /* 3. free_subtree deferred callbacks must not corrupt free_head on re-entry */
    GuiCtx rctx;
    egui_init(&rctx, make_hal(320, 240), &g_pc_light_sheet);
    GuiIdx rroot = egui_add_node(&rctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rsrc = egui_add_node(&rctx, rroot, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&rctx, rsrc, 80, 24);
    (void)egui_add_node(&rctx, rsrc, TAG_LABEL, CLS_BODY);
    egui_layout(&rctx);

    memset(&g_reent, 0, sizeof(g_reent));
    g_reent.ctx = &rctx;
    g_reent.root = rroot;
    g_reent.target = rsrc;
    g_reent.re_added[0] = EGUI_NULL_IDX;
    g_reent.re_added[1] = EGUI_NULL_IDX;

    static const GuiAutoItem ac_items[1] = { { "/help", "desc", "/help", 1u } };
    egui_autocomplete_open(&rctx, rsrc, (GuiRect){ 0, 0, 80, 24 }, "Cmds",
                           ac_items, 1u, "", NULL, on_reent_ac_close);
    egui_dnd_set_handler(&rctx, on_reent_dnd);
    CHECK(egui_dnd_begin(&rctx, rsrc, 7u, NULL, "reent", true));

    egui_remove_node(&rctx, rsrc);
    g_reent.re_added[1] = egui_add_node(&rctx, rroot, TAG_LABEL, CLS_BODY);
    CHECK(g_reent.ac_closes == 1 && g_reent.dnd_cancels == 1);
    CHECK(g_reent.re_added[0] != EGUI_NULL_IDX && g_reent.re_added[1] != EGUI_NULL_IDX);
    CHECK(g_reent.re_added[0] != g_reent.re_added[1]);
    GuiIdx extra = egui_add_node(&rctx, rroot, TAG_BTN, CLS_PRIMARY);
    CHECK(extra != EGUI_NULL_IDX && extra != g_reent.re_added[0] && extra != g_reent.re_added[1]);
    egui_layout(&rctx);
}

static void test_version_and_abi_desktop(void)
{
    CHECK(strcmp(egui_version_string(), EGUI_VERSION_STR) == 0);
    CHECK(egui_version_number() == EGUI_VERSION_HEX);
    CHECK(egui_abi_fingerprint() == egui_caller_abi_fingerprint());

    GuiCtx ctx;
    GuiHal hal = make_hal(320, 240);
    CHECK(!egui_init_checked(&ctx, hal, &g_pc_light_sheet, egui_abi_fingerprint() ^ 1u));
    CHECK(!egui_init_checked(NULL, hal, &g_pc_light_sheet, egui_abi_fingerprint()));
    CHECK(EGUI_INIT_CHECKED(&ctx, hal, &g_pc_light_sheet));
    CHECK(ctx.hal.screen_w == 320 && ctx.hal.screen_h == 240);
}

static void test_multi_dirty_rects_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    (void)root;
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_dirty_rect_count(&ctx) == 0u);

    cap_clear(0x11223344u);
    egui_invalidate(&ctx, (GuiRect){ 0, 0, 23, 23 });
    egui_invalidate(&ctx, (GuiRect){ 610, 450, 639, 479 });
    CHECK(egui_dirty_rect_count(&ctx) == 2u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(10, 10) != 0x11223344u);
    CHECK(px_at(625, 465) != 0x11223344u);
    CHECK(px_at(320, 240) == 0x11223344u);
    CHECK(egui_dirty_rect_count(&ctx) == 0u);
}

static void test_font_4bpp_and_unicode_desktop(void)
{
    static const uint8_t glyphs[] = {
        0x0Fu, 0x00u, 0x0Fu, 0x00u,
        0x8Fu, 0x00u, 0x80u, 0x00u,
        0xF4u, 0x00u, 0x4Fu, 0x00u,
    };
    static const uint16_t rows[] = { 0u, 4u, 8u, 12u };
    static const uint16_t adv[] = { 3u, 4u, 6u };
    static const uint32_t cps[] = { 0x3Fu, 0x41u, 0x4E2Du };
    static const GuiFont f_a4 = {
        glyphs, rows, adv,
        0u, 0u, 2u, 4u,
        4u, 0u, 3u, cps, (const uint32_t *)0
    };

    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 80} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 16} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF000000u} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },
    };
    static const CssRule rules[] = {
        { 0x0000u, TAG_BOX, 0u, 0u, 0u, 4u },
    };
    static const GuiStylesheet sheet = { rules, 1u, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(120, 40), &sheet);
    egui_set_font(&ctx, &f_a4);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0u);
    egui_set_text(&ctx, lbl, "A\xE4\xB8\xAD\xE6\x97\xA5");
    egui_layout(&ctx);

    cap_clear(0xFF000000u);
    egui_render_frame(&ctx, g_tile_ptrs);

    int lx = ctx.nodes[lbl].x;
    int ly = ctx.nodes[lbl].y;
    GuiColor aa_px = px_at(lx, ly);
    uint8_t aa_r = (uint8_t)((aa_px >> 16) & 0xFFu);
    CHECK(aa_r >= 130u && aa_r <= 140u); /* 8*17 = 136 */
    CHECK(px_at(lx + 1, ly) == 0xFFFFFFFFu);
    CHECK(px_at(lx + 4, ly) == 0xFFFFFFFFu);
    GuiColor cjk_aa = px_at(lx + 5, ly);
    uint8_t cjk_r = (uint8_t)((cjk_aa >> 16) & 0xFFu);
    CHECK(cjk_r >= 64u && cjk_r <= 72u); /* 4*17 = 68 */
    CHECK(px_at(lx + 11, ly) == 0xFFFFFFFFu);
}

static void test_box_model_and_transitions_desktop(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 320} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 160} },
        { PROP_PAD, UNIT_PX, {.i16 = 6} },
        { PROP_PAD_X, UNIT_PX, {.i16 = 20} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF102030u} },

        { PROP_MARGIN, UNIT_PX, {.i16 = 4} },
        { PROP_MARGIN_X, UNIT_PX, {.i16 = 12} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 60} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 24} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF000000u} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u32 = 0xFF204060u} },
        { PROP_TRANSITION, UNIT_RAW, {.u16 = (uint16_t)((EGUI_TRANS_ALL << 8) | 12u)} },

        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u32 = 0xFFE0C0A0u} },
    };
    static const CssRule rules[] = {
        { (0u << 8) | 0u, TAG_BOX, 0u, 0u, 0u, 5u },
        { (1u << 8) | 1u, TAG_BTN, 0u, 0u, 5u, 7u },
        { (2u << 8) | 2u, TAG_BTN, 0u, 0x01u, 12u, 2u },
    };
    static const GuiStylesheet sheet = { rules, 3u, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 160), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, 0u);
    egui_layout(&ctx);
    CHECK(ctx.nodes[btn].x == 32 && ctx.nodes[btn].y == 10);

    egui_add_class(&ctx, btn, 0x01u);
    CHECK(egui_transition_is_running(&ctx, btn));
    CHECK(egui_tick(&ctx, 60u));

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[btn], &st);
    uint8_t bg_r = (uint8_t)((st.bg_color >> 16) & 0xFFu);
    uint8_t fg_r = (uint8_t)((st.text_color >> 16) & 0xFFu);
    CHECK(bg_r > 0u && bg_r < 255u);
    CHECK(fg_r > 0x20u && fg_r < 0xE0u);

    egui_tick(&ctx, 60u);
    CHECK(!egui_transition_is_running(&ctx, btn));
    egui_resolve_style(&ctx, &ctx.nodes[btn], &st);
    CHECK(st.bg_color == 0xFFFFFFFFu && st.text_color == 0xFFE0C0A0u);
}

#ifdef EGUI_USE_FREETYPE
typedef struct {
    int count;
    GuiRect first_clip;
    int16_t first_x;
    int16_t first_y;
} MockGpuGlyphCapture;

static void mock_gpu_draw_glyph(void *user, GuiRect clip, int16_t x, int16_t y,
                                uint16_t w, uint16_t h, const uint8_t *alpha,
                                uint64_t glyph_key, GuiColor color)
{
    MockGpuGlyphCapture *cap = (MockGpuGlyphCapture *)user;
    (void)w; (void)h; (void)alpha; (void)glyph_key; (void)color;
    if (cap->count == 0) {
        cap->first_clip = clip;
        cap->first_x = x;
        cap->first_y = y;
    }
    cap->count++;
}

static void test_gpu_hidpi_freetype_coords(void)
{
    EguiFtEngine *ft = egui_ft_create(NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);

    MockGpuGlyphCapture cap;
    memset(&cap, 0, sizeof(cap));
    GuiRenderBackend rb;
    memset(&rb, 0, sizeof(rb));
    rb.user = &cap;
    rb.draw_glyph = mock_gpu_draw_glyph;

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 300), &g_pc_light_sheet);
    egui_set_font_backend(&ctx, fb);
    egui_set_render_backend(&ctx, &rb);
    egui_set_dpi_scale(&ctx, 512u);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0u);
    egui_set_size(&ctx, lbl, 120, 30);
    egui_set_text(&ctx, lbl, "Hi");
    egui_layout(&ctx);
    ctx.nodes[lbl].x = 100;
    ctx.nodes[lbl].y = 50;
    egui_invalidate_node(&ctx, lbl);

    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(cap.count > 0);
    CHECK(cap.first_clip.x1 >= 198 && cap.first_clip.x1 <= 202);
    CHECK(cap.first_clip.y1 >= 98 && cap.first_clip.y1 <= 102);
    CHECK(cap.first_x >= 198);
    CHECK(cap.first_y >= 98);

    egui_set_render_backend(&ctx, NULL);
    egui_ft_destroy(ft);
}
#endif

static void test_overlay_hidden_parent_widgets(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_OVERFLOW, UNIT_RAW, {.u16 = OVERFLOW_AUTO} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x01u, 0, 2 },
        { 0x0101u, TAG_BOX, 0u, 0x02u, 2, 1 },
    };
    static const GuiStylesheet sheet = { rules, 2u, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 300), &sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    GuiIdx hidden_host = egui_add_node(&ctx, root, TAG_BOX, 0u);
    egui_set_visible(&ctx, hidden_host, false);

    GuiIdx modal = egui_add_node(&ctx, hidden_host, TAG_MODAL, 0u);
    egui_set_size(&ctx, modal, 260, 200);
    GuiIdx spin = egui_add_node(&ctx, modal, TAG_SPINNER, 0u);
    egui_set_size(&ctx, spin, 24, 24);
    GuiIdx sc = egui_add_node(&ctx, modal, TAG_BOX, 0x02u);
    egui_set_size(&ctx, sc, 180, 80);
    GuiIdx tall = egui_add_node(&ctx, sc, TAG_BOX, 0u);
    egui_set_size(&ctx, tall, 160, 300);

    egui_modal_open(&ctx, modal, true, NULL);
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    uint32_t anim0 = ctx.anim_ms;
    CHECK(egui_tick(&ctx, 16u));
    CHECK(ctx.anim_ms > anim0);

    GuiRect track, thumb;
    int32_t max_scroll = 0;
    CHECK(egui_scrollbar_rects(&ctx, sc, &track, &thumb, &max_scroll));
    CHECK(max_scroll > 0);
    egui_modal_close(&ctx);
}

static void test_set_text_inplace_buffer_update(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 200), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    static char buf[32];
    buf[0] = '\0';

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0u);
    egui_set_text(&ctx, lbl, buf);
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    strcpy(buf, "Updated");
    egui_set_text(&ctx, lbl, buf);
    CHECK(ctx.relayout);
    CHECK(ctx.has_dirty);
    egui_layout(&ctx);
    CHECK(ctx.nodes[lbl].w > 0);
}

typedef struct {
    GuiIdx victim_node;
    GuiIdx root;
    int replacement_steps;
    int reused_done_calls;
} AnimGenTestState;

static void anim_spawn_replacement_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    AnimGenTestState *st = (AnimGenTestState *)user;
    (void)node; (void)value;
    if (!st) return;
    egui_anim_stop(ctx, st->victim_node, 2u);
    egui_anim_start(ctx, st->victim_node, 3u, 0, 100, 100u, EGUI_EASE_LINEAR,
                    NULL, NULL);
}

static void anim_count_replacement_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    AnimGenTestState *st = (AnimGenTestState *)user;
    (void)ctx; (void)node; (void)value;
    if (st) st->replacement_steps++;
}

static void anim_destroy_and_reuse_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    AnimGenTestState *st = (AnimGenTestState *)user;
    (void)value;
    if (!st) return;
    egui_remove_node(ctx, node);
    (void)egui_add_node(ctx, st->root, TAG_BOX, 0u);
}

static void anim_reused_done(GuiCtx *ctx, GuiIdx node, void *user)
{
    AnimGenTestState *st = (AnimGenTestState *)user;
    (void)ctx; (void)node;
    if (st) st->reused_done_calls++;
}

static void test_anim_gen_and_node_reuse_guard(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 160), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx n1 = egui_add_node(&ctx, root, TAG_BOX, 0u);
    GuiIdx n2 = egui_add_node(&ctx, root, TAG_BOX, 0u);

    AnimGenTestState st;
    memset(&st, 0, sizeof(st));
    st.victim_node = n2;
    st.root = root;
    ctx.user_data = &st;

    /* Test 1: stopping slot j>i and restarting a new anim reusing slot j must not advance it in same tick. */
    CHECK(egui_anim_start(&ctx, n1, 1u, 0, 100, 100u, EGUI_EASE_LINEAR,
                          anim_spawn_replacement_step, NULL));
    CHECK(egui_anim_start(&ctx, n2, 2u, 0, 100, 100u, EGUI_EASE_LINEAR,
                          anim_count_replacement_step, NULL));
    egui_tick(&ctx, 16u);
    bool found_new = false;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx.anims[i].active && ctx.anims[i].node == n2 && ctx.anims[i].tag == 3u) {
            CHECK(ctx.anims[i].elapsed_ms == 0u);
            found_new = true;
        }
    }
    CHECK(found_new);
    CHECK(st.replacement_steps == 0);

    /* Test 2: destroying anode in on_step and reusing same GuiIdx must suppress on_done. */
    GuiCtx ctx2;
    egui_init(&ctx2, make_hal(320, 160), &g_pc_light_sheet);
    GuiIdx root2 = egui_add_node(&ctx2, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx target = egui_add_node(&ctx2, root2, TAG_BOX, 0u);
    AnimGenTestState st2;
    memset(&st2, 0, sizeof(st2));
    st2.root = root2;
    ctx2.user_data = &st2;
    CHECK(egui_anim_start(&ctx2, target, 7u, 0, 100, 10u, EGUI_EASE_LINEAR,
                          anim_destroy_and_reuse_step, anim_reused_done));
    egui_tick(&ctx2, 20u);
    CHECK(st2.reused_done_calls == 0);
}

static void test_drawer_anim_pool_full_fallback(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx drawer = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    egui_layout(&ctx);

    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        CHECK(egui_anim_start(&ctx, EGUI_NULL_IDX, (uint16_t)(100u + i), 0, 10, 500u,
                              EGUI_EASE_LINEAR, NULL, NULL));
    }

    egui_drawer_open_animated(&ctx, drawer, EGUI_DRAWER_RIGHT, 160, true, 200u, NULL);
    CHECK(egui_drawer_is_open(&ctx));
    CHECK(ctx.drawer.anim_offset == 0);

    egui_drawer_close_animated(&ctx, 200u);
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(!ctx.drawer.closing);
}

typedef struct {
    int px_ge_100;
} MockGpuRrectCapture;

static void mock_gpu_draw_rrect(void *user, GuiRect clip, GuiRect box, int16_t radius,
                                GuiColor fill, bool draw_fill, int16_t bw, GuiColor border)
{
    MockGpuRrectCapture *cap = (MockGpuRrectCapture *)user;
    (void)clip; (void)radius; (void)fill; (void)draw_fill; (void)bw; (void)border;
    if (box.x1 == box.x2 && box.y1 == box.y2 && box.x1 >= 100 && box.y1 >= 50) {
        cap->px_ge_100++;
    }
}

static void test_gpu_bitmap_font_no_stride_clamp(void)
{
    MockGpuRrectCapture cap;
    memset(&cap, 0, sizeof(cap));
    GuiRenderBackend rb;
    memset(&rb, 0, sizeof(rb));
    rb.user = &cap;
    rb.draw_rrect = mock_gpu_draw_rrect;

    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 300), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    egui_set_render_backend(&ctx, &rb);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0u);
    egui_set_size(&ctx, lbl, 120, 30);
    egui_set_text(&ctx, lbl, "Hi");
    egui_layout(&ctx);
    ctx.nodes[lbl].x = 100;
    ctx.nodes[lbl].y = 50;
    egui_invalidate_node(&ctx, lbl);

    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(cap.px_ge_100 > 0);
    egui_set_render_backend(&ctx, NULL);
}

static void test_flex_wrap_pct_row_measure(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 200} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_FLEX_WRAP, UNIT_RAW, {.u16 = FLEX_WRAP} },
        { PROP_GAP, UNIT_PX, {.i16 = 10} },
        { PROP_WIDTH, UNIT_PCT, {.i16 = 50} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x01u, 0, 4 },
        { 0x0101u, TAG_BOX, 0u, 0x02u, 4, 2 },
    };
    static const GuiStylesheet sheet = { rules, 2u, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 200), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    for (int i = 0; i < 3; i++) (void)egui_add_node(&ctx, root, TAG_BOX, 0x02u);
    egui_layout(&ctx);
    /* Three 50%-wide items + 10px gap in 200px row must wrap to 2 rows (20 + 10 + 20 = 50px). */
    CHECK(ctx.nodes[root].h >= 50);
}

static void test_max_width_auto_wrap(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 300} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 200} },
        { PROP_MAX_WIDTH, UNIT_PX, {.i16 = 120} },
        { PROP_WHITE_SPACE, UNIT_RAW, {.u16 = WHITE_SPACE_NORMAL} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x01u, 0, 2 },
        { 0x0101u, TAG_LABEL, 0u, 0x02u, 2, 2 },
    };
    static const GuiStylesheet sheet = { rules, 2u, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 200), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0x02u);
    egui_set_text(&ctx, lbl, "This is a long chat bubble message that must wrap cleanly.");
    GuiIdx short_lbl = egui_add_node(&ctx, root, TAG_LABEL, 0x02u);
    egui_set_text(&ctx, short_lbl, "Hi");
    egui_layout(&ctx);

    int16_t lh = egui_font_line_height(&ctx, 14);
    CHECK(ctx.nodes[lbl].w <= 120);
    CHECK(ctx.nodes[lbl].h >= lh * 2);
    CHECK(ctx.nodes[short_lbl].w < 60);
}

static void test_transition_bg_border_independent(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PX, {.i16 = 80} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 40} },
        { PROP_TRANSITION, UNIT_RAW, {.u16 = (uint16_t)((EGUI_TRANS_BG << 8) | 12u)} },
        { PROP_BORDER_W, UNIT_PX, {.i16 = 2} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u32 = 0xFF0000FFu} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u32 = 0xFFFF0000u} },
        { PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFFFFFFFu} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x01u, 0, 5 },
        { 0x0200u, TAG_BOX, 0u, 0x03u, 5, 2 },
    };
    static const GuiStylesheet sheet = { rules, 2u, props };

    GuiCtx ctx;
    egui_init(&ctx, make_hal(200, 120), &sheet);
    GuiIdx box = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    egui_layout(&ctx);

    /* Adding 0x02 gives a bg (was transparent) and changes border blue -> red. */
    egui_add_class(&ctx, box, 0x02u);
    CHECK(egui_transition_is_running(&ctx, box));
    CHECK(egui_tick(&ctx, 60u));

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[box], &st);
    /* Background must stay target white (no black-flash lerp from transparent 0). */
    CHECK(st.bg_color == 0xFFFFFFFFu);
    /* Border must be mid-transition between blue and red. */
    uint8_t br = (uint8_t)((st.border_color >> 16) & 0xFFu);
    uint8_t bb = (uint8_t)(st.border_color & 0xFFu);
    CHECK(br > 0u && bb > 0u);
}

static void test_hide_node_clears_hover_and_tooltip(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 200), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn, 100, 32);
    egui_set_text(&ctx, btn, "TipBtn");
    CHECK(egui_set_tooltip(&ctx, btn, "Secret tip"));
    egui_layout(&ctx);

    int16_t cx = (int16_t)(ctx.nodes[btn].x + ctx.nodes[btn].w / 2);
    int16_t cy = (int16_t)(ctx.nodes[btn].y + ctx.nodes[btn].h / 2);
    egui_input_pointer_move(&ctx, cx, cy);
    CHECK(ctx.hovered_node == btn);

    egui_set_visible(&ctx, btn, false);
    egui_tick(&ctx, 1000u);
    CHECK(ctx.hovered_node == EGUI_NULL_IDX);
    CHECK(ctx.tooltip_node == EGUI_NULL_IDX);
}

static void test_modal_promote_restores_focus(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx modal_a = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    GuiIdx btn_a = egui_add_node(&ctx, modal_a, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn_a, 80, 28);
    GuiIdx modal_b = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    GuiIdx btn_b = egui_add_node(&ctx, modal_b, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn_b, 80, 28);

    egui_modal_open(&ctx, modal_a, true, NULL);
    CHECK(ctx.focused_node == btn_a);
    egui_modal_open(&ctx, modal_b, true, NULL);
    CHECK(ctx.focused_node == btn_b);

    /* Promoting modal_a must save btn_b (not non-focusable modal_b) as prev_focus. */
    egui_modal_open(&ctx, modal_a, true, NULL);
    CHECK(egui_modal_top(&ctx) == modal_a);
    egui_modal_close(&ctx);
    CHECK(egui_modal_top(&ctx) == modal_b);
    CHECK(ctx.focused_node == btn_b);
    egui_modal_close(&ctx);
}

static GuiIdx g_replaced_drawer_closed = EGUI_NULL_IDX;
static void on_replaced_drawer_close(GuiIdx d, void *user)
{
    (void)user;
    g_replaced_drawer_closed = d;
}

static void test_overlay_symmetric_cleanup_and_drawer_replace(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx da = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    GuiIdx db = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    g_replaced_drawer_closed = EGUI_NULL_IDX;

    egui_drawer_open(&ctx, da, EGUI_DRAWER_LEFT, 160, true, on_replaced_drawer_close);
    egui_drawer_open(&ctx, db, EGUI_DRAWER_RIGHT, 160, true, NULL);
    CHECK(g_replaced_drawer_closed == da);

    static const GuiMenuItem items[1] = { { "Item", 0u, false, NULL, 0u } };
    egui_menu_open(&ctx, 10, 10, items, 1u, NULL);
    CHECK(egui_menu_is_open(&ctx));
    egui_drawer_close(&ctx);
    CHECK(!egui_menu_is_open(&ctx));
}

static void test_ime_rejected_on_readonly_textarea_and_combobox(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 320), &g_pc_light_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    char ta_buf[64] = "readonly";
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0u);
    egui_set_size(&ctx, ta, 200, 80);
    egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), NULL);
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);

    char cb_buf[64] = "opt";
    static const char *const opts[] = { "opt", "other" };
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0u);
    egui_set_size(&ctx, cb, 160, 30);
    egui_combobox_bind(&ctx, cb, cb_buf, (uint16_t)sizeof(cb_buf), NULL);
    egui_combobox_set_items(&ctx, cb, opts, 2u);
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_READONLY);

    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 10), (int16_t)(ctx.nodes[ta].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 10), (int16_t)(ctx.nodes[ta].y + 10), false);
    CHECK(ctx.focused_node == ta);
    egui_input_set_composition(&ctx, "nihao");
    CHECK(ctx.ime_comp[0] == '\0');

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 10), (int16_t)(ctx.nodes[cb].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 10), (int16_t)(ctx.nodes[cb].y + 10), false);
    CHECK(ctx.focused_node == cb);
    egui_input_set_composition(&ctx, "nihao");
    CHECK(ctx.ime_comp[0] == '\0');
}

static bool digit_only_filter(uint32_t cp, void *user)
{
    (void)user;
    return cp >= '0' && cp <= '9';
}

static void test_utf8_strict_validation(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 120), &g_pc_light_sheet);
    char buf[32] = "";
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    egui_set_size(&ctx, inp, 160, 28);
    egui_input_bind(&ctx, inp, buf, (uint16_t)sizeof(buf), NULL);
    egui_input_set_filter(&ctx, inp, digit_only_filter);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 10), (int16_t)(ctx.nodes[inp].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 10), (int16_t)(ctx.nodes[inp].y + 10), false);

    /* Overlong '0' ("\xC0\xB0") and surrogate must be rejected by digit filter. */
    egui_input_text(&ctx, "\xC0\xB0");
    egui_input_text(&ctx, "\xED\xA0\x80");
    CHECK(buf[0] == '\0');
    /* Valid '7' still passes. */
    egui_input_text(&ctx, "7");
    CHECK(strcmp(buf, "7") == 0);
}

void run_desktop_core_tests(void)
{
    test_desktop_types_and_32_classes();
    test_version_and_abi_desktop();
    test_multi_dirty_rects_desktop();
    test_font_4bpp_and_unicode_desktop();
    test_box_model_and_transitions_desktop();
    test_alpha_blend_and_aa_rounded();
    test_resize_hover_and_cursor();
    test_scroll_container_and_wheel();
    test_utf8_text_input_and_ime();
    test_ime_combobox_and_palette();
#ifdef EGUI_USE_FREETYPE
    test_freetype_utf8_and_multisize();
    test_gpu_hidpi_freetype_coords();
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
    test_css_opacity_and_debug_hud();
    test_clear_size_restores_css_layout();
    test_scrollable_popups_and_toast_queue_desktop();
    test_nested_modal_stack_desktop();
    test_drag_and_drop_desktop();
    test_overlay_hidden_parent_widgets();
    test_set_text_inplace_buffer_update();
    test_anim_gen_and_node_reuse_guard();
    test_drawer_anim_pool_full_fallback();
    test_gpu_bitmap_font_no_stride_clamp();
    test_flex_wrap_pct_row_measure();
    test_max_width_auto_wrap();
    test_transition_bg_border_independent();
    test_hide_node_clears_hover_and_tooltip();
    test_modal_promote_restores_focus();
    test_overlay_symmetric_cleanup_and_drawer_replace();
    test_ime_rejected_on_readonly_textarea_and_combobox();
    test_utf8_strict_validation();
    test_memory_safety_regressions();
}
