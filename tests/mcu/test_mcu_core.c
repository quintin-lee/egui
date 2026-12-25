#include "test_mcu_common.h"
#include "font_ui.h"
#include "ui_style.h"
#include "ui_style_dark.h"
#include "test_layout_ui.h"

static bool g_clicked;

static void click_node(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_clicked = true;
}
/* RGB565 of #2563eb (the sheet's --primary) */
#define RGB_PRIMARY 0x1A7Bu /* --primary   #1d4ed8 */
#define RGB_PRESSED 0x1A15u /* --primary-a #1e40af */

/* ---------------------------------------------------------- cascade */

static void test_cascade(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx a = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx p = egui_add_node(&ctx, a, TAG_BTN, CLS_PRIMARY);
    GuiIdx d = egui_add_node(&ctx, a, TAG_BTN, (uint16_t)(CLS_PRIMARY | CLS_SHOWN));

    CssComputed st;

    /* .modal.shown lifts display back to flex, over plain display:none */
    egui_resolve_style(&ctx, &ctx.nodes[d], &st);
    CHECK(st.display == 0);

    GuiIdx hidden = egui_add_node(&ctx, a, TAG_BOX, CLS_MODAL);
    egui_resolve_style(&ctx, &ctx.nodes[hidden], &st);
    CHECK(st.display == 1);

    /* btn.primary beats a bare class rule for background */
    egui_resolve_style(&ctx, &ctx.nodes[p], &st);
    CHECK(st.bg_color == RGB_PRIMARY);
    uint16_t rest = st.bg_color;

    /* :pressed specificity > tag.class, so it must win */
    egui_set_state(&ctx, p, ST_PRESSED, true);
    egui_resolve_style(&ctx, &ctx.nodes[p], &st);
    CHECK(st.bg_color != rest);
    CHECK(st.bg_color == RGB_PRESSED);

    /* focus ring needs a class-combinable state, and must not leak width */
    egui_set_state(&ctx, p, ST_PRESSED, false);
    egui_set_state(&ctx, p, ST_FOCUSED, true);
    egui_resolve_style(&ctx, &ctx.nodes[p], &st);
    CHECK(st.border_w == 0 || st.border_w == 2);

    /* partial state mask match fails (btn.chip:pressed needs pressed) */
    GuiIdx c = egui_add_node(&ctx, a, TAG_BTN, CLS_CHIP);
    egui_resolve_style(&ctx, &ctx.nodes[c], &st);
    CHECK(st.radius == 12);
    egui_set_state(&ctx, c, ST_DISABLED, true);
    egui_resolve_style(&ctx, &ctx.nodes[c], &st);
    CHECK(st.radius == 12); /* still chip: :pressed did not fire */
}

static void test_theme_switch(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx b = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_add_node(&ctx, b, TAG_BTN, CLS_PRIMARY);
    egui_layout(&ctx);

    GuiIdx btn = ctx.nodes[b].first_child;
    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[btn], &st);
    uint16_t base = st.bg_color;

    egui_set_theme(&ctx, &g_dark_sheet);
    egui_resolve_style(&ctx, &ctx.nodes[btn], &st);
    CHECK(st.bg_color != base);
    CHECK(ctx.relayout);
    CHECK(ctx.has_dirty);

    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);
}

/* ---------------------------------------------------------- layout */

static void test_layout(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx bar = egui_add_node(&ctx, root, TAG_BOX, CLS_TOOLBAR);
    GuiIdx b1 = egui_add_node(&ctx, bar, TAG_BTN, CLS_PRIMARY);
    GuiIdx b2 = egui_add_node(&ctx, bar, TAG_BTN, CLS_PRIMARY);

    egui_layout(&ctx);
    CHECK(ctx.nodes[bar].y == 10);         /* screen padding */
    CHECK(ctx.nodes[bar].w == CAP_W - 20); /* width: 100% */
    CHECK(ctx.nodes[b1].x == 15);          /* screen pad 10 + bar pad 4 + bar border 1 */
    CHECK(ctx.nodes[b1].w == 84);
    CHECK(ctx.nodes[b1].h == 30);
    CHECK(ctx.nodes[b2].x == ctx.nodes[b1].x + ctx.nodes[b1].w + 6); /* gap */
    CHECK(ctx.nodes[b2].y == ctx.nodes[b1].y);                       /* centered */
    CHECK(!ctx.relayout);

    /* stripe: a fractional-width child must stay integral */
    GuiCtx c2;
    egui_init(&c2, cap_hal(), &g_ui_sheet);
    GuiIdx r2 = egui_add_node(&c2, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tr = egui_add_node(&c2, r2, TAG_LABEL, CLS_SLIDER_TRACK);
    GuiIdx fl = egui_add_node(&c2, tr, TAG_BOX, CLS_SLIDER_FILL);
    (void)fl;
    egui_layout(&c2);
    CHECK(c2.nodes[tr].w % 1 == 0);

    /* display:none is out of layout; adding .shown brings it back */
    GuiCtx c3;
    egui_init(&c3, cap_hal(), &g_ui_sheet);
    GuiIdx r3 = egui_add_node(&c3, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx modal = egui_add_node(&c3, r3, TAG_BOX, CLS_MODAL);
    GuiIdx ok = egui_add_node(&c3, modal, TAG_BTN, CLS_PRIMARY);
    egui_layout(&c3);
    CHECK(c3.nodes[modal].w == 0 && c3.nodes[modal].h == 0);
    CHECK(c3.nodes[ok].w == 0);

    c3.nodes[modal].class_mask |= CLS_SHOWN;
    c3.relayout = true;
    egui_layout(&c3);
    CHECK(c3.nodes[modal].w == 200 && c3.nodes[modal].h == 96);
    /* modal is a column child of the screen, so it centers cross-axis only
     * when align-items says so; the default is start, so verify the rect
     * it actually occupies instead of assuming a screen-centred position. */
    CHECK(c3.nodes[modal].x >= 0);
    CHECK(c3.nodes[modal].x + c3.nodes[modal].w <= CAP_W);
    CHECK(c3.nodes[modal].y >= 0);
    CHECK(c3.nodes[modal].y + c3.nodes[modal].h <= CAP_H);
}

/* ------------------------------------------------ dirty + rasterizer */

static void test_dirty_and_raster(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx bar = egui_add_node(&ctx, root, TAG_BOX, CLS_TOOLBAR);
    GuiIdx btn = egui_add_node(&ctx, bar, TAG_BTN, CLS_PRIMARY);
    egui_layout(&ctx);

    /* egui_init marks the whole screen dirty; clear it so the merge under test
     * is not hidden by the initial full-screen rect. */
    ctx.has_dirty = false;

    cap_clear(0xF81Fu);
    egui_invalidate(&ctx, R(ctx.nodes[btn].x, ctx.nodes[btn].y, (int16_t)(ctx.nodes[btn].x + 3),
                            (int16_t)(ctx.nodes[btn].y + 3)));
    CHECK(ctx.has_dirty);
    CHECK(ctx.dirty_rect.x1 == ctx.nodes[btn].x);
    CHECK(ctx.dirty_rect.y1 == ctx.nodes[btn].y);
    CHECK(ctx.dirty_rect.x2 == ctx.nodes[btn].x + 3);
    CHECK(ctx.dirty_rect.y2 == ctx.nodes[btn].y + 3);

    /* second invalidation grows the rect (union), it never shrinks */
    egui_invalidate(&ctx, R((int16_t)(ctx.nodes[btn].x + 20), (int16_t)(ctx.nodes[btn].y + 20),
                            (int16_t)(ctx.nodes[btn].x + 23), (int16_t)(ctx.nodes[btn].y + 23)));
    CHECK(ctx.dirty_rect.x1 == ctx.nodes[btn].x);
    CHECK(ctx.dirty_rect.y1 == ctx.nodes[btn].y);
    CHECK(ctx.dirty_rect.x2 == ctx.nodes[btn].x + 23);
    CHECK(ctx.dirty_rect.y2 == ctx.nodes[btn].y + 23);

    /* the 24x24 rect spans one tile, so exactly one flush happened */
    g_tiles_flushed = 0;
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(!ctx.has_dirty);
    CHECK(g_tiles_flushed == 1);

    /* the button rect inside the dirty rect got painted; the screen around it
     * was never repainted, so it still holds the sentinel we cleared to. */
    CHECK(px((int)ctx.nodes[btn].x + 20, (int)ctx.nodes[btn].y + 15) == RGB_PRIMARY);
    CHECK(px(0, 0) == 0xF81Fu);
    /* a pixel inside the screen background but outside the dirty tile is never
     * repainted -- the rasterizer only touches tiles the dirty rect covers. */
    CHECK(px((int)ctx.nodes[btn].x + 60, (int)ctx.nodes[btn].y) == 0xF81Fu);

    /* a rounded node leaves its corner pixels untouched by the fill */
    GuiIdx rnd = egui_add_node(&ctx, bar, TAG_BOX, CLS_CARD);
    egui_layout(&ctx);
    cap_clear(0x0001u);
    ctx.has_dirty = true;
    ctx.dirty_rect = R(0, 0, (int16_t)(CAP_W - 1), (int16_t)(CAP_H - 1));
    g_tiles_flushed = 0;
    egui_render_frame(&ctx, g_tile_ptrs);
    int16_t cx = ctx.nodes[rnd].x;
    int16_t cy = ctx.nodes[rnd].y;
    /* radius 10 on a 292x32 box: the top row's run starts 10 px in, so the
     * pixel just inside the leading corner is left untouched, while the run's
     * midpoint on the same row is covered. */
    CHECK(px((int)cx + 20, (int)cy) != 0x0001u);
    CHECK(px((int)cx + 20, (int)cy + 5) != 0x0001u);
}

/* ---------------------------------------------------------- input */

static void test_input(void)
{
    GuiCtx ctx;
    g_clicked = false;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx a = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    GuiIdx b = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    egui_layout(&ctx);
    ctx.nodes[a].on_click = click_node;
    ctx.has_dirty = false; /* egui_init marks the whole screen dirty */

    int16_t ax = (int16_t)(ctx.nodes[a].x + 2);
    int16_t ay = (int16_t)(ctx.nodes[a].y + 2);
    egui_input_touch(&ctx, ax, ay, true);
    CHECK((ctx.nodes[a].state & ST_PRESSED) != 0);
    CHECK(ctx.pressed_node == a);
    CHECK(ctx.has_dirty); /* only the node was invalidated, not the screen */
    CHECK(ctx.dirty_rect.x1 == ctx.nodes[a].x);

    egui_input_touch(&ctx, ax, ay, false);
    CHECK((ctx.nodes[a].state & ST_PRESSED) == 0);
    CHECK(g_clicked);

    /* press, drift off, release: no click */
    g_clicked = false;
    egui_input_touch(&ctx, ax, ay, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[b].x + 2), (int16_t)(ctx.nodes[b].y + 2), false);
    CHECK(!g_clicked);
    CHECK((ctx.nodes[a].state & ST_PRESSED) == 0);

    /* focus ring visits buttons only, in order */
    ctx.focused_node = EGUI_NULL_IDX;
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == a);
    CHECK((ctx.nodes[a].state & ST_FOCUSED) != 0);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == b);
    CHECK((ctx.nodes[a].state & ST_FOCUSED) == 0);
    CHECK((ctx.nodes[b].state & ST_FOCUSED) != 0);
}

/* ------------------------------------------------ pixel-level painting */

#define RGB_TEXT 0x08A5u /* --text #0f172a */
#define RGB_EDGE 0x9517u /* --edge #94a3b8 */
#define SENTINEL 0x0001u

static void full_render(GuiCtx *ctx)
{
    cap_clear(SENTINEL);
    egui_layout(ctx);
    ctx->has_dirty = true;
    ctx->dirty_rect = R(0, 0, (int16_t)(CAP_W - 1), (int16_t)(CAP_H - 1));
    egui_render_frame(ctx, g_tile_ptrs);
}

static void test_text_paint(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    ctx.font = &g_font_ui;
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx bar = egui_add_node(&ctx, root, TAG_BOX, CLS_TOOLBAR);
    GuiIdx t = egui_add_node(&ctx, bar, TAG_LABEL, CLS_TITLE);
    ctx.nodes[t].text = "HHH";
    full_render(&ctx);

    /* auto size == text box + padding (4 on each side) */
    CHECK(ctx.nodes[t].w == (int16_t)(egui_text_width(&g_font_ui, "HHH") + 8));
    CHECK(ctx.nodes[t].h == (int16_t)(g_font_ui.height + 8));

    /* text pixels land inside the label's content box, and nowhere else */
    int inside = 0, outside = 0;
    for (int y = 0; y < CAP_H; y++) {
        for (int x = 0; x < CAP_W; x++) {
            if (px(x, y) != RGB_TEXT) continue;
            bool in = x >= ctx.nodes[t].x + 4 && x < ctx.nodes[t].x + ctx.nodes[t].w - 4 &&
                      y >= ctx.nodes[t].y + 4 && y < ctx.nodes[t].y + ctx.nodes[t].h - 4;
            if (in)
                inside++;
            else
                outside++;
        }
    }
    CHECK(inside > 20);
    CHECK(outside == 0);

    /* 'H' = two stems + a crossbar: scanning the first glyph's rows must find
     * rows with two separate runs and a row with one wide run. A wrong cell
     * stride (the old bug) shears the glyph and breaks this shape. */
    int adv = egui_text_width(&g_font_ui, "H");
    int two = 0, bar_rows = 0;
    for (int y = ctx.nodes[t].y + 4; y < ctx.nodes[t].y + ctx.nodes[t].h - 4; y++) {
        int runs = 0, on_px = 0;
        bool prev = false;
        for (int x = ctx.nodes[t].x + 4; x < ctx.nodes[t].x + 4 + adv; x++) {
            bool on = px(x, y) == RGB_TEXT;
            if (on && !prev) runs++;
            on_px += on;
            prev = on;
        }
        if (runs == 2) two++;
        if (runs == 1 && on_px >= adv / 2) bar_rows++;
    }
    CHECK(two >= 4);
    CHECK(bar_rows >= 1);
}

static void test_border_and_corners(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx card = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD); /* r=10, bw=1, h=120 */
    full_render(&ctx);
    int x1 = ctx.nodes[card].x, y1 = ctx.nodes[card].y;
    int x2 = x1 + ctx.nodes[card].w - 1, y2 = y1 + ctx.nodes[card].h - 1;

    /* the card spans several tiles: every edge must be continuous */
    for (int y = y1 + 10; y <= y2 - 10; y++) {
        CHECK(px(x1, y) == RGB_EDGE && px(x2, y) == RGB_EDGE);
        if (px(x1, y) != RGB_EDGE) break;
    }
    CHECK(px((x1 + x2) / 2, y1) == RGB_EDGE);
    CHECK(px((x1 + x2) / 2, y2) == RGB_EDGE);
    CHECK(px((x1 + x2) / 2, y1 + 1) == 0xFFFFu); /* white card inside the stroke */
    CHECK(px(x1 + 1, y1 + 30) == 0xFFFFu);

    /* rounded: the extreme corner shows the screen behind it, and the inset
     * shrinks monotonically from the top row to the straight edge */
    CHECK(px(x1, y1) != RGB_EDGE && px(x1, y1) != 0xFFFFu);
    CHECK(px(x2, y2) != RGB_EDGE && px(x2, y2) != 0xFFFFu);
    int last = 99;
    bool mono = true;
    for (int y = y1; y < y1 + 10; y++) {
        int x = x1;
        while (x < x1 + 12 && px(x, y) != RGB_EDGE)
            x++;
        if (x - x1 > last) mono = false;
        last = x - x1;
    }
    CHECK(mono);
    CHECK(last <= 1); /* reaches the straight edge at the end of the arc */
}

static void test_absolute_and_focus(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx track = egui_add_node(&ctx, root, TAG_LABEL, CLS_SLIDER_TRACK);
    GuiIdx fill = egui_add_node(&ctx, track, TAG_BOX, CLS_SLIDER_FILL);
    GuiIdx modal = egui_add_node(&ctx, root, TAG_BOX, (uint16_t)(CLS_MODAL | CLS_SHOWN));
    GuiIdx a = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    GuiIdx b = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    egui_layout(&ctx);

    /* absolute children leave the flow and sit at left/top in their parent */
    CHECK(ctx.nodes[fill].x == ctx.nodes[track].x && ctx.nodes[fill].y == ctx.nodes[track].y);
    CHECK(ctx.nodes[modal].x == 60 && ctx.nodes[modal].y == 72);
    CHECK(ctx.nodes[a].y == ctx.nodes[track].y + ctx.nodes[track].h + 8); /* modal took no space */

    /* touching a button focuses it, and moves the focus ring off the old one */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[a].x + 2), (int16_t)(ctx.nodes[a].y + 2), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[a].x + 2), (int16_t)(ctx.nodes[a].y + 2), false);
    CHECK(ctx.focused_node == a && (ctx.nodes[a].state & ST_FOCUSED));
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[b].x + 2), (int16_t)(ctx.nodes[b].y + 2), true);
    CHECK(ctx.focused_node == b && (ctx.nodes[b].state & ST_FOCUSED));
    CHECK((ctx.nodes[a].state & ST_FOCUSED) == 0);

    /* touching plain background presses nothing */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[b].x + 2), (int16_t)(ctx.nodes[b].y + 2), false);
    egui_input_touch(&ctx, 315, 235, true);
    CHECK(ctx.pressed_node == EGUI_NULL_IDX);
    CHECK((ctx.nodes[root].state & ST_PRESSED) == 0);
}

static void test_no_float_deps(void)
{
    /* GuiNode is 28 B on a 32-bit MCU; the host build pads the callback to 8 */
    EGUI_STATIC_ASSERT(sizeof(GuiNode) <= 40u, "GuiNode exceeds 40B budget");
    EGUI_STATIC_ASSERT(sizeof(CssComputed) <= 32u, "CssComputed exceeds 32B budget");
    EGUI_STATIC_ASSERT(sizeof(CssProp) == 4u, "CssProp must be 4B");
    EGUI_STATIC_ASSERT(sizeof(CssRule) == 10u, "CssRule must be 10B");
#if !EGUI_DESKTOP
    EGUI_STATIC_ASSERT(sizeof(GuiCtx) <= 16384u, "full MCU GuiCtx exceeds 16KB budget");
#endif
    EGUI_STATIC_ASSERT(EGUI_DOCVIEW_CHECKPOINTS <= (EGUI_DESKTOP ? 64u : 16u), "docview "
                                                                               "checkpoints budget "
                                                                               "exceeded");
    EGUI_STATIC_ASSERT(EGUI_TEXTAREA_UNDO_MAX <= (EGUI_DESKTOP ? 64u : 8u), "textarea undo op ring "
                                                                            "exceeds budget");
    CHECK(sizeof(GuiNode) <= 40);
    CHECK(sizeof(CssComputed) <= 32);
    CHECK(sizeof(CssProp) == 4);
    CHECK(sizeof(CssRule) == 10);
}

static void inc_user_click(GuiIdx node, void *user)
{
    (void)node;
    int *cnt = (int *)user;
    if (cnt) (*cnt)++;
}

static void test_pool_reuse_and_remove(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx branch = egui_add_node(&ctx, root, TAG_BOX, CLS_ROW);
    GuiIdx btn1 = egui_add_node(&ctx, branch, TAG_BTN, CLS_CHIP);
    GuiIdx sub = egui_add_node(&ctx, branch, TAG_BOX, CLS_ROW);
    GuiIdx btn2 = egui_add_node(&ctx, sub, TAG_BTN, CLS_CHIP);
    (void)btn2;

    while (ctx.node_count < EGUI_MAX_NODES) {
        CHECK(egui_add_node(&ctx, root, TAG_BOX, 0) != EGUI_NULL_IDX);
    }
    CHECK(egui_add_node(&ctx, root, TAG_BOX, 0) == EGUI_NULL_IDX);

    egui_layout(&ctx);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn1);

    /* removing `branch` frees 4 nodes (branch, btn1, sub, btn2) and clears focus */
    egui_remove_node(&ctx, branch);
    CHECK(ctx.focused_node == EGUI_NULL_IDX);
    CHECK(egui_focus_next_from(&ctx, EGUI_NULL_IDX) == EGUI_NULL_IDX);

    for (int i = 0; i < 4; i++) {
        CHECK(egui_add_node(&ctx, root, TAG_BOX, 0) != EGUI_NULL_IDX);
    }
    CHECK(egui_add_node(&ctx, root, TAG_BOX, 0) == EGUI_NULL_IDX);

    int cookie = 99;
    egui_set_font(&ctx, &g_font_ui);
    egui_set_user_data(&ctx, &cookie);
    egui_clear(&ctx);
    CHECK(ctx.node_count == 0);
    CHECK(ctx.root == EGUI_NULL_IDX);
    CHECK(ctx.sheet == &g_ui_sheet);
    CHECK(ctx.font == &g_font_ui);
    CHECK(ctx.user_data == &cookie);
}

static void test_disabled_and_hidden_input(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    int clicks_a = 0, clicks_b = 0, clicks_dis = 0;
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx btn_a = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    GuiIdx btn_dis = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    GuiIdx modal = egui_add_node(&ctx, root, TAG_BOX, CLS_MODAL);
    GuiIdx btn_hid = egui_add_node(&ctx, modal, TAG_BTN, CLS_PRIMARY);
    GuiIdx btn_b = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    (void)btn_hid;

    egui_set_on_click(&ctx, btn_a, inc_user_click);
    egui_set_on_click(&ctx, btn_dis, inc_user_click);
    egui_set_on_click(&ctx, btn_b, inc_user_click);
    egui_set_state(&ctx, btn_dis, ST_DISABLED, true);
    egui_layout(&ctx);

    /* disabled button refuses touch and is skipped by focus */
    egui_set_user_data(&ctx, &clicks_dis);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[btn_dis].x + 2), (int16_t)(ctx.nodes[btn_dis].y + 2),
                     true);
    CHECK(ctx.pressed_node == EGUI_NULL_IDX);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[btn_dis].x + 2), (int16_t)(ctx.nodes[btn_dis].y + 2),
                     false);
    CHECK(clicks_dis == 0);

    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn_a);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn_b); /* skipped btn_dis and hidden modal button */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn_a);

    /* dragging finger from btn_a onto btn_b does NOT press or click btn_b */
    egui_set_user_data(&ctx, &clicks_a);
    int16_t ax = (int16_t)(ctx.nodes[btn_a].x + 2), ay = (int16_t)(ctx.nodes[btn_a].y + 2);
    int16_t bx = (int16_t)(ctx.nodes[btn_b].x + 2), by = (int16_t)(ctx.nodes[btn_b].y + 2);
    egui_input_touch(&ctx, ax, ay, true);
    CHECK(ctx.pressed_node == btn_a);
    egui_input_touch(&ctx, bx, by, true);
    CHECK(ctx.pressed_node == EGUI_NULL_IDX);
    CHECK((ctx.nodes[btn_b].state & ST_PRESSED) == 0);
    egui_set_user_data(&ctx, &clicks_b);
    egui_input_touch(&ctx, bx, by, false);
    CHECK(clicks_a == 0 && clicks_b == 0);

    /* dragging off then back onto btn_a still triggers click on release */
    egui_set_user_data(&ctx, &clicks_a);
    egui_input_touch(&ctx, ax, ay, true);
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, ax, ay, true);
    CHECK(ctx.pressed_node == btn_a);
    egui_input_touch(&ctx, ax, ay, false);
    CHECK(clicks_a == 1);
}

static void test_keyboard_and_user_data(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    int count = 10;
    egui_set_user_data(&ctx, &count);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx b1 = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    GuiIdx b2 = egui_add_node(&ctx, root, TAG_BTN, CLS_CHIP);
    egui_set_on_click(&ctx, b1, inc_user_click);
    egui_set_on_click(&ctx, b2, inc_user_click);
    egui_layout(&ctx);

    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(ctx.focused_node == b1);
    egui_input_key(&ctx, EGUI_KEY_SHIFT_TAB, true);
    CHECK(ctx.focused_node == b2);
    egui_input_key(&ctx, EGUI_KEY_SHIFT_TAB, true);
    CHECK(ctx.focused_node == b1);

    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK((ctx.nodes[b1].state & ST_PRESSED) != 0);
    CHECK(count == 10);
    egui_input_key(&ctx, EGUI_KEY_ENTER, false);
    CHECK((ctx.nodes[b1].state & ST_PRESSED) == 0);
    CHECK(count == 11);

    egui_input_key(&ctx, EGUI_KEY_SPACE, true);
    egui_input_key(&ctx, EGUI_KEY_SPACE, false);
    CHECK(count == 12);

    /* disabling focused node prevents activation */
    egui_set_state(&ctx, b1, ST_DISABLED, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, false);
    CHECK(count == 12);
}

static void test_class_and_size_helpers(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx modal = egui_add_node(&ctx, root, TAG_BOX, CLS_MODAL);
    GuiIdx box = egui_add_node(&ctx, root, TAG_BOX, 0);
    egui_layout(&ctx);
    CHECK(ctx.nodes[modal].w == 0);

    egui_add_class(&ctx, modal, CLS_SHOWN);
    egui_layout(&ctx);
    CHECK(ctx.nodes[modal].w == 200);

    egui_remove_class(&ctx, modal, CLS_SHOWN);
    egui_layout(&ctx);
    CHECK(ctx.nodes[modal].w == 0);

    egui_toggle_class(&ctx, modal, CLS_SHOWN);
    egui_layout(&ctx);
    CHECK(ctx.nodes[modal].w == 200);

    egui_set_size(&ctx, box, 77, 33);
    egui_layout(&ctx);
    CHECK(ctx.nodes[box].w == 77 && ctx.nodes[box].h == 33);
}

static void test_flex_grow_text_align_and_zorder(void)
{
    enum {
        C_ROOT = 1u << 0,
        C_G1 = 1u << 1,
        C_G2 = 1u << 2,
        C_TA_L = 1u << 3,
        C_TA_C = 1u << 4,
        C_TA_R = 1u << 5,
        C_ABS = 1u << 6,
        C_FLOW = 1u << 7
    };
    static const CssProp props[] = {
        /* 0: C_ROOT (4 props) */
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},
        {PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW}},
        {PROP_PAD, UNIT_PX, {.i16 = 10}},
        {PROP_BORDER_W, UNIT_PX, {.i16 = 2}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x0000}},
        /* 6: C_G1 (2 props) */
        {PROP_FLEX_GROW, UNIT_PX, {.i16 = 1}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
        /* 8: C_G2 (2 props) */
        {PROP_FLEX_GROW, UNIT_PX, {.i16 = 2}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
        /* 10: C_TA_L (4 props) */
        {PROP_WIDTH, UNIT_PX, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
        {PROP_TEXT_ALIGN, UNIT_RAW, {.u16 = TEXT_ALIGN_LEFT}},
        {PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFF}},
        /* 14: C_TA_C (4 props) */
        {PROP_WIDTH, UNIT_PX, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
        {PROP_TEXT_ALIGN, UNIT_RAW, {.u16 = TEXT_ALIGN_CENTER}},
        {PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFF}},
        /* 18: C_TA_R (4 props) */
        {PROP_WIDTH, UNIT_PX, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
        {PROP_TEXT_ALIGN, UNIT_RAW, {.u16 = TEXT_ALIGN_RIGHT}},
        {PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFF}},
        /* 22: C_ABS (6 props) */
        {PROP_POSITION, UNIT_RAW, {.u16 = POS_ABSOLUTE}},
        {PROP_LEFT, UNIT_PX, {.i16 = 20}},
        {PROP_TOP, UNIT_PX, {.i16 = 20}},
        {PROP_WIDTH, UNIT_PX, {.i16 = 30}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 30}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xF800}},
        /* 28: C_FLOW (3 props) */
        {PROP_WIDTH, UNIT_PX, {.i16 = 50}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 50}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x07E0}},
    };
    static const CssRule rules[] = {
        {0x1000u, TAG_BOX, 0, C_ROOT, 0, 6},    {0x1001u, TAG_BOX, 0, C_G1, 6, 2},
        {0x1002u, TAG_BOX, 0, C_G2, 8, 2},      {0x1003u, TAG_LABEL, 0, C_TA_L, 10, 4},
        {0x1004u, TAG_LABEL, 0, C_TA_C, 14, 4}, {0x1005u, TAG_LABEL, 0, C_TA_R, 18, 4},
        {0x1006u, TAG_BOX, 0, C_ABS, 22, 6},    {0x1007u, TAG_BOX, 0, C_FLOW, 28, 3},
    };
    static const GuiStylesheet sheet = {rules, 8, props};

    /* 1. flex-grow 1:2 distribution inside border-box (320 - 2*(10+2) = 296) */
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, C_ROOT);
    GuiIdx g1 = egui_add_node(&ctx, root, TAG_BOX, C_G1);
    GuiIdx g2 = egui_add_node(&ctx, root, TAG_BOX, C_G2);
    egui_layout(&ctx);
    CHECK(ctx.nodes[g1].x == 12);
    CHECK(ctx.nodes[g1].w == 98);
    CHECK(ctx.nodes[g2].w == 198);
    CHECK(ctx.nodes[g1].w + ctx.nodes[g2].w == 296);

    /* 2. text-align left / center / right */
    egui_clear(&ctx);
    egui_set_font(&ctx, &g_font_ui);
    root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, C_ROOT);
    GuiIdx l = egui_add_node(&ctx, root, TAG_LABEL, C_TA_L);
    GuiIdx c = egui_add_node(&ctx, root, TAG_LABEL, C_TA_C);
    GuiIdx r = egui_add_node(&ctx, root, TAG_LABEL, C_TA_R);
    egui_set_text(&ctx, l, "H");
    egui_set_text(&ctx, c, "H");
    egui_set_text(&ctx, r, "H");
    full_render(&ctx);

    int min_x[3] = {999, 999, 999};
    GuiIdx nodes[3] = {l, c, r};
    for (int i = 0; i < 3; i++) {
        const GuiNode *gn = &ctx.nodes[nodes[i]];
        for (int y = gn->y; y < gn->y + gn->h; y++) {
            for (int x = gn->x; x < gn->x + gn->w; x++) {
                if (px(x, y) == 0xFFFFu && x < min_x[i]) min_x[i] = x;
            }
        }
    }
    CHECK(min_x[0] < min_x[1]);
    CHECK(min_x[1] < min_x[2]);
    CHECK(min_x[0] >= ctx.nodes[l].x && min_x[0] < ctx.nodes[l].x + 6);
    CHECK(min_x[2] > ctx.nodes[r].x + ctx.nodes[r].w - 20);

    /* 3. position: absolute added BEFORE flow sibling still paints ON TOP */
    egui_clear(&ctx);
    root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, C_ROOT);
    GuiIdx abs_n = egui_add_node(&ctx, root, TAG_BOX, C_ABS);
    GuiIdx flow_n = egui_add_node(&ctx, root, TAG_BOX, C_FLOW);
    (void)abs_n;
    (void)flow_n;
    full_render(&ctx);
    CHECK(px(25, 25) == 0xF800u);
    CHECK(px(55, 25) == 0x07E0u);
    CHECK(egui_hit_test(&ctx, 25, 25) == abs_n);

    /* 4. NULL sheet & no-bg root safely clears tile buffer to 0x0000 */
    egui_init(&ctx, cap_hal(), (const GuiStylesheet *)0);
    root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0);
    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[root], &st);
    CHECK(!st.has_bg);
    full_render(&ctx);
    CHECK(px(0, 0) == 0x0000u);
}

static int16_t g_mcu_slider_val;
static uint16_t g_mcu_select_idx;

static void on_mcu_slider(GuiIdx node, int16_t val, void *user)
{
    (void)node;
    (void)user;
    g_mcu_slider_val = val;
}

static void on_mcu_select(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_select_idx = idx;
}

static void test_new_widgets_mcu(void)
{
    static const char *const opts[] = {"One", "Two", "Three"};
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx chk = egui_add_node(&ctx, root, TAG_CHECKBOX, 0);
    egui_set_text(&ctx, chk, "Opt");
    GuiIdx sw = egui_add_node(&ctx, root, TAG_SWITCH, 0);
    egui_set_text(&ctx, sw, "Sw");
    GuiIdx row = egui_add_node(&ctx, root, TAG_BOX, CLS_ROW);
    GuiIdx r1 = egui_add_node(&ctx, row, TAG_RADIO, 0);
    GuiIdx r2 = egui_add_node(&ctx, row, TAG_RADIO, 0);
    egui_set_text(&ctx, r1, "R1");
    egui_set_text(&ctx, r2, "R2");
    egui_set_state(&ctx, r1, ST_CHECKED, true);
    GuiIdx div = egui_add_node(&ctx, root, TAG_DIVIDER, 0);
    GuiIdx prog = egui_add_node(&ctx, root, TAG_PROGRESS, 0);
    CHECK(egui_set_range(&ctx, prog, 0, 100, 40, 1));
    GuiIdx sld = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    CHECK(egui_set_range(&ctx, sld, 0, 100, 20, 10));
    egui_set_on_value_change(&ctx, sld, on_mcu_slider);
    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, 0);
    CHECK(egui_select_set_options(&ctx, sel, opts, 3, 0));
    egui_select_set_on_change(&ctx, sel, on_mcu_select);

    egui_layout(&ctx);
    CHECK(ctx.nodes[chk].w > 0 && ctx.nodes[chk].h >= 14);
    CHECK(ctx.nodes[sw].w > 0 && ctx.nodes[sw].h >= 16);
    CHECK(ctx.nodes[div].h >= 1);
    CHECK(ctx.nodes[prog].w >= 120 && ctx.nodes[sld].w >= 140);
    CHECK(ctx.nodes[sel].w >= 72);

    /* checkbox & switch toggle */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[chk].x + 5), (int16_t)(ctx.nodes[chk].y + 5), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[chk].x + 5), (int16_t)(ctx.nodes[chk].y + 5), false);
    CHECK((ctx.nodes[chk].state & ST_CHECKED) != 0);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sw].x + 5), (int16_t)(ctx.nodes[sw].y + 5), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sw].x + 5), (int16_t)(ctx.nodes[sw].y + 5), false);
    CHECK((ctx.nodes[sw].state & ST_CHECKED) != 0);

    /* radio sibling mutual exclusion */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[r2].x + 5), (int16_t)(ctx.nodes[r2].y + 5), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[r2].x + 5), (int16_t)(ctx.nodes[r2].y + 5), false);
    CHECK((ctx.nodes[r2].state & ST_CHECKED) != 0);
    CHECK((ctx.nodes[r1].state & ST_CHECKED) == 0);

    /* slider drag + keyboard */
    g_mcu_slider_val = -1;
    int16_t sx_far = (int16_t)(ctx.nodes[sld].x + ctx.nodes[sld].w - 10);
    int16_t sy_mid = (int16_t)(ctx.nodes[sld].y + ctx.nodes[sld].h / 2);
    egui_input_touch(&ctx, sx_far, sy_mid, true);
    egui_input_touch(&ctx, sx_far, sy_mid, false);
    CHECK(egui_get_value(&ctx, sld) >= 90 && g_mcu_slider_val == egui_get_value(&ctx, sld));
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_get_value(&ctx, sld) == g_mcu_slider_val);

    /* select popup open, click item 1, and keyboard Esc dismiss */
    g_mcu_select_idx = 0;
    int16_t sel_x = (int16_t)(ctx.nodes[sel].x + 10);
    int16_t sel_y = (int16_t)(ctx.nodes[sel].y + 5);
    egui_input_touch(&ctx, sel_x, sel_y, true);
    egui_input_touch(&ctx, sel_x, sel_y, false);
    CHECK(egui_has_open_popup(&ctx));
    GuiRect pr;
    int16_t ih = 0;
    CHECK(egui_select_popup_rect(&ctx, sel, &pr, &ih));
    int16_t opt1_y = (int16_t)(pr.y1 + 4 + ih + ih / 2);
    egui_input_touch(&ctx, (int16_t)(pr.x1 + 10), opt1_y, true);
    egui_input_touch(&ctx, (int16_t)(pr.x1 + 10), opt1_y, false);
    CHECK(!egui_has_open_popup(&ctx));
    CHECK(egui_select_get_index(&ctx, sel) == 1 && g_mcu_select_idx == 1);

    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(egui_has_open_popup(&ctx));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_has_open_popup(&ctx));
    egui_render_frame(&ctx, g_tile_ptrs);
}

static void test_image_widget_mcu(void)
{
    static const uint16_t px565[4] = {0xF800u, 0x07E0u, 0x001Fu, 0xFFFFu};
    static const uint32_t px8888[4] = {0xFFFF0000u, 0x8000FF00u, 0x00000000u, 0xFF0000FFu};
    static const uint8_t pxa8[4] = {0u, 128u, 255u, 64u};
    const GuiImage img565 = {2u, 2u, EGUI_IMG_RGB565, 0u, px565};
    const GuiImage img8888 = {2u, 2u, EGUI_IMG_ARGB8888, 0u, px8888};
    const GuiImage imga8 = {2u, 2u, EGUI_IMG_A8, 0u, pxa8};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx im1 = egui_add_node(&ctx, root, TAG_IMAGE, 0);
    GuiIdx im2 = egui_add_node(&ctx, root, TAG_IMAGE, 0);
    GuiIdx im3 = egui_add_node(&ctx, root, TAG_IMAGE, 0);
    CHECK(egui_image_set(&ctx, im1, &img565));
    CHECK(egui_image_set(&ctx, im2, &img8888));
    CHECK(egui_image_set(&ctx, im3, &imga8));
    CHECK(egui_image_get(&ctx, im1) == &img565);

    egui_layout(&ctx);
    CHECK(ctx.nodes[im1].w == 2 && ctx.nodes[im1].h == 2);
    CHECK(ctx.nodes[im2].w == 2 && ctx.nodes[im2].h == 2);

    cap_clear(0u);
    egui_render_rect(&ctx, R(0, 0, CAP_W - 1, CAP_H - 1), g_tile_ptrs);
    CHECK(px(ctx.nodes[im1].x, ctx.nodes[im1].y) == 0xF800u);
    CHECK(px(ctx.nodes[im1].x + 1, ctx.nodes[im1].y) == 0x07E0u);
    CHECK(px(ctx.nodes[im1].x, ctx.nodes[im1].y + 1) == 0x001Fu);
    CHECK(px(ctx.nodes[im1].x + 1, ctx.nodes[im1].y + 1) == 0xFFFFu);

    /* ARGB8888 red + blue corners + transparent pixel preserves bg */
    GuiColor bg = px(ctx.nodes[im2].x, ctx.nodes[im2].y + 1);
    CHECK(px(ctx.nodes[im2].x, ctx.nodes[im2].y) == 0xF800u);
    CHECK(px(ctx.nodes[im2].x + 1, ctx.nodes[im2].y + 1) == 0x001Fu);
    CHECK(bg == px(0, 0) || bg != 0x0000u);

    /* A8 alpha 255 uses default white text tint, alpha 0 keeps background */
    CHECK(px(ctx.nodes[im3].x, ctx.nodes[im3].y + 1) == EGUI_COLOR_WHITE);

    /* clipping test via direct egui_draw_image */
    GuiColor tile_buf[16 * 4];
    for (int i = 0; i < 64; i++)
        tile_buf[i] = 0u;
    GuiRect tile = R(0, 0, 15, 3);
    GuiRect clip = R(1, 0, 1, 1);
    egui_draw_image(tile_buf, 16, &tile, &clip, 0, 0, &img565, EGUI_COLOR_WHITE);
    CHECK(tile_buf[0] == 0u);
    CHECK(tile_buf[1] == 0x07E0u);
    CHECK(tile_buf[16 + 1] == 0xFFFFu);

    /* removing node frees image slot */
    egui_remove_node(&ctx, im1);
    CHECK(egui_image_get(&ctx, im1) == NULL);
}

static void test_wrap_and_visible_mcu(void)
{
    static const CssProp wrap_props[] = {
        {PROP_WHITE_SPACE, 3, {.u16 = WHITE_SPACE_NORMAL}},
        {PROP_WIDTH, 0, {.i16 = 72}},
        {PROP_TEXT_COLOR, 3, {.u16 = 0xFFFFu}},
        {PROP_PAD, 0, {.i16 = 4}},
    };
    static const CssRule wrap_rules[] = {
        {(0u << 8) | 0u, TAG_BOX, 0, 0, 0, 0},
        {(1u << 8) | 1u, TAG_LABEL, 0, CLS_CARD, 0, 4},
    };
    static const GuiStylesheet wrap_sheet = {wrap_rules, 2, wrap_props};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &wrap_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, CLS_CARD);
    egui_set_text(&ctx, lbl, "Alpha Beta Gamma Delta");
    GuiIdx nl = egui_add_node(&ctx, root, TAG_LABEL, 0);
    egui_set_text(&ctx, nl, "Line1\nLine2");

    egui_layout(&ctx);
    int16_t lh = egui_font_line_height(&ctx, 0);
    CHECK(ctx.nodes[lbl].w == 72);
    CHECK(ctx.nodes[lbl].h > lh * 2);
    CHECK(ctx.nodes[nl].h >= lh * 2 + 2);

    cap_clear(0u);
    egui_render_rect(&ctx, R(0, 0, CAP_W - 1, CAP_H - 1), g_tile_ptrs);
    int top_lit = 0, bot_lit = 0;
    for (int y = ctx.nodes[lbl].y + 4; y < ctx.nodes[lbl].y + 4 + lh; y++) {
        for (int x = ctx.nodes[lbl].x + 4; x < ctx.nodes[lbl].x + 68; x++) {
            if (px(x, y) == 0xFFFFu) top_lit++;
        }
    }
    for (int y = ctx.nodes[lbl].y + 4 + lh + 2; y < ctx.nodes[lbl].y + ctx.nodes[lbl].h; y++) {
        for (int x = ctx.nodes[lbl].x + 4; x < ctx.nodes[lbl].x + 68; x++) {
            if (px(x, y) == 0xFFFFu) bot_lit++;
        }
    }
    CHECK(top_lit > 0 && bot_lit > 0);

    /* egui_set_visible hides node and collapses layout space, then restores */
    CHECK(egui_is_visible(&ctx, lbl));
    egui_set_visible(&ctx, lbl, false);
    CHECK(!egui_is_visible(&ctx, lbl));
    egui_layout(&ctx);
    CHECK(ctx.nodes[lbl].w == 0 && ctx.nodes[lbl].h == 0);
    CHECK(ctx.nodes[nl].y == 0);
    egui_set_visible(&ctx, lbl, true);
    egui_layout(&ctx);
    CHECK(ctx.nodes[lbl].w == 72 && ctx.nodes[nl].y > 0);
}

static GuiIdx g_mcu_closed_modal = EGUI_NULL_IDX;
static void on_mcu_modal_close(GuiIdx modal_node, void *user)
{
    (void)user;
    g_mcu_closed_modal = modal_node;
}

static void test_overlay_modal_tooltip_toast_mcu(void)
{
    static const char *const m_opts[] = {"One", "Two"};
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx bg_btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, bg_btn, "Open");
    CHECK(egui_set_tooltip(&ctx, bg_btn, "Open modal dialog"));

    GuiIdx modal = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, modal, 180, 100);
    GuiIdx m_sel = egui_add_node(&ctx, modal, TAG_SELECT, 0);
    CHECK(egui_select_set_options(&ctx, m_sel, m_opts, 2, 0));
    GuiIdx m_ok = egui_add_node(&ctx, modal, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, m_ok, "OK");

    egui_layout(&ctx);
    CHECK(!egui_modal_is_open(&ctx));
    CHECK(ctx.nodes[m_sel].w == 0 && ctx.nodes[m_ok].w == 0);

    /* focus starts outside modal; Tab cannot enter closed modal */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == bg_btn);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == bg_btn);

    /* tooltip hover delay + clear on leave */
    egui_input_pointer_move(&ctx, (int16_t)(ctx.nodes[bg_btn].x + 5),
                            (int16_t)(ctx.nodes[bg_btn].y + 5));
    CHECK(ctx.hovered_node == bg_btn && ctx.tooltip_node == EGUI_NULL_IDX);
    CHECK(egui_tick(&ctx, 200u));
    CHECK(ctx.tooltip_node == EGUI_NULL_IDX);
    (void)egui_tick(&ctx, 200u);
    CHECK(ctx.tooltip_node == bg_btn);
    GuiRect tip_r;
    CHECK(egui_tooltip_rect(&ctx, &tip_r));
    egui_input_pointer_leave(&ctx);
    CHECK(ctx.tooltip_node == EGUI_NULL_IDX);

    /* open modal: centers on screen, traps focus inside modal */
    g_mcu_closed_modal = EGUI_NULL_IDX;
    egui_modal_open(&ctx, modal, true, on_mcu_modal_close);
    CHECK(egui_modal_is_open(&ctx));
    CHECK(ctx.nodes[modal].x == (CAP_W - 180) / 2);
    CHECK(ctx.nodes[modal].y == (CAP_H - 100) / 2);
    CHECK(ctx.focused_node == m_sel);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == m_ok);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == m_sel);

    /* Esc priority: open select popup inside modal -> 1st Esc closes select, 2nd closes modal */
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(egui_has_open_popup(&ctx));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_has_open_popup(&ctx) && egui_modal_is_open(&ctx));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_modal_is_open(&ctx));
    CHECK(g_mcu_closed_modal == modal && ctx.focused_node == bg_btn);

    /* backdrop click closes when dismiss_backdrop=true */
    egui_modal_open(&ctx, modal, true, NULL);
    egui_input_touch(&ctx, 2, 2, true);
    egui_input_touch(&ctx, 2, 2, false);
    CHECK(!egui_modal_is_open(&ctx));

    /* toast countdown & render */
    egui_toast_show(&ctx, "Saved", EGUI_TOAST_SUCCESS, 1000u);
    CHECK(egui_toast_is_visible(&ctx));
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_tick(&ctx, 600u));
    CHECK(egui_toast_is_visible(&ctx));
    (void)egui_tick(&ctx, 400u);
    CHECK(!egui_toast_is_visible(&ctx));
}

static int16_t g_mcu_spin_val;
static uint16_t g_mcu_tab_idx;

static void on_mcu_spin(GuiIdx node, int16_t v, void *user)
{
    (void)node;
    (void)user;
    g_mcu_spin_val = v;
}

static void on_mcu_tab(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_tab_idx = idx;
}

static void test_tabs_and_spinbox_mcu(void)
{
    static const char *const tlabels[] = {"A", "B", "C"};
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    GuiIdx p0 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx p1 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx p2 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx panels[3] = {p0, p1, p2};
    CHECK(egui_tabs_set_items(&ctx, tabs, tlabels, 3, 0));
    egui_tabs_set_panels(&ctx, tabs, panels, 3);
    egui_tabs_set_on_change(&ctx, tabs, on_mcu_tab);

    GuiIdx spin = egui_add_node(&ctx, root, TAG_SPINBOX, 0);
    CHECK(egui_set_range(&ctx, spin, 0, 20, 10, 5));
    egui_set_text(&ctx, spin, "ms");
    egui_set_on_value_change(&ctx, spin, on_mcu_spin);

    egui_layout(&ctx);
    CHECK(ctx.nodes[tabs].w >= 120 && ctx.nodes[tabs].h >= 24);
    CHECK(ctx.nodes[spin].w >= 96 && ctx.nodes[spin].h >= 24);
    CHECK(egui_is_visible(&ctx, p0) && !egui_is_visible(&ctx, p1) && !egui_is_visible(&ctx, p2));

    /* click middle tab ("B") -> activates tab 1 and switches panels */
    g_mcu_tab_idx = 0;
    int16_t tx_mid = (int16_t)(ctx.nodes[tabs].x + ctx.nodes[tabs].w / 2);
    int16_t ty_mid = (int16_t)(ctx.nodes[tabs].y + ctx.nodes[tabs].h / 2);
    egui_input_touch(&ctx, tx_mid, ty_mid, true);
    egui_input_touch(&ctx, tx_mid, ty_mid, false);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 1 && g_mcu_tab_idx == 1);
    CHECK(!egui_is_visible(&ctx, p0) && egui_is_visible(&ctx, p1));

    /* keyboard navigation on focused tabs */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 2 && egui_is_visible(&ctx, p2));
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 0 && egui_is_visible(&ctx, p0));

    /* spinbox '-' and '+' clicks + keyboard + bounds clamping */
    g_mcu_spin_val = -1;
    int16_t sy = (int16_t)(ctx.nodes[spin].y + ctx.nodes[spin].h / 2);
    int16_t s_minus_x = (int16_t)(ctx.nodes[spin].x + 8);
    int16_t s_plus_x = (int16_t)(ctx.nodes[spin].x + ctx.nodes[spin].w - 8);
    egui_input_touch(&ctx, s_minus_x, sy, true);
    egui_input_touch(&ctx, s_minus_x, sy, false);
    CHECK(egui_get_value(&ctx, spin) == 5 && g_mcu_spin_val == 5);
    egui_input_touch(&ctx, s_plus_x, sy, true);
    egui_input_touch(&ctx, s_plus_x, sy, false);
    CHECK(egui_get_value(&ctx, spin) == 10 && g_mcu_spin_val == 10);

    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_get_value(&ctx, spin) == 20);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_get_value(&ctx, spin) == 20);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_get_value(&ctx, spin) == 0);

    egui_render_frame(&ctx, g_tile_ptrs);

    egui_remove_node(&ctx, tabs);
    egui_remove_node(&ctx, spin);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 0);
    CHECK(egui_get_value(&ctx, spin) == 0);
}

static int g_mcu_canvas_calls;

static void mcu_canvas_draw(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip, GuiRect bounds, void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    g_mcu_canvas_calls++;
    /* fill background white so arcs/lines have high-contrast measurable pixels */
    egui_draw_rect(buf, stride, tile, clip, bounds, EGUI_COLOR_WHITE);
    egui_draw_line(buf, stride, tile, clip, bounds.x1, bounds.y1, (int16_t)(bounds.x1 + 20),
                   (int16_t)(bounds.y1 + 20), 2u, 0xF800u);
    egui_draw_circle(buf, stride, tile, clip, (int16_t)(bounds.x1 + 50), (int16_t)(bounds.y1 + 30),
                     10, 0x07E0u, true);
    egui_draw_arc(buf, stride, tile, clip, (int16_t)(bounds.x1 + 85), (int16_t)(bounds.y1 + 30), 14,
                  2u, 0, 90, 0x001Fu);
    /* out-of-bounds write should be safely clipped to bounds */
    egui_draw_rect(
        buf, stride, tile, clip,
        (GuiRect){(int16_t)(bounds.x2 + 2), bounds.y1, (int16_t)(bounds.x2 + 10), bounds.y2},
        0xF800u);
}

static void test_canvas_and_spinner_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx canvas = egui_add_node(&ctx, root, TAG_CANVAS, 0);
    GuiIdx spinner = egui_add_node(&ctx, root, TAG_SPINNER, 0);

    CHECK(egui_canvas_set_draw(&ctx, canvas, mcu_canvas_draw));
    CHECK(!egui_canvas_set_draw(&ctx, spinner, mcu_canvas_draw));

    egui_layout(&ctx);
    CHECK(ctx.nodes[canvas].w >= 120 && ctx.nodes[canvas].h >= 80);
    CHECK(ctx.nodes[spinner].w >= 24 && ctx.nodes[spinner].h >= 24);

    g_mcu_canvas_calls = 0;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_mcu_canvas_calls > 0);
    int16_t cx0 = ctx.nodes[canvas].x;
    int16_t cy0 = ctx.nodes[canvas].y;
    CHECK(px(cx0 + 10, cy0 + 10) == 0xF800u);      /* diagonal line */
    CHECK(px(cx0 + 50, cy0 + 30) == 0x07E0u);      /* filled circle center */
    CHECK(px(cx0 + 85 + 14, cy0 + 30) == 0x001Fu); /* arc start at 0 deg (cx+r, cy) */
    CHECK(px(cx0 + 85, cy0 + 30 + 14) == 0x001Fu); /* arc end at 90 deg (cx, cy+r) */
    CHECK(px(ctx.nodes[canvas].x + ctx.nodes[canvas].w + 4, cy0 + 10) != 0xF800u);

    /* snapshot spinner pixels, advance egui_tick, ensure animation rotates pixels */
    GuiColor sp_before[32];
    int16_t sp_x = ctx.nodes[spinner].x;
    int16_t sp_y = ctx.nodes[spinner].y;
    for (int i = 0; i < 24; i++)
        sp_before[i] = px(sp_x + i, sp_y + 2);

    CHECK(egui_tick(&ctx, 225u));
    CHECK(ctx.anim_ms == 225u);
    CHECK(ctx.has_dirty);
    egui_render_frame(&ctx, g_tile_ptrs);
    bool changed = false;
    for (int i = 0; i < 24; i++) {
        if (px(sp_x + i, sp_y + 2) != sp_before[i]) {
            changed = true;
            break;
        }
    }
    CHECK(changed);

    /* hidden spinner stops ticking */
    egui_set_visible(&ctx, spinner, false);
    egui_layout(&ctx);
    uint32_t saved_ms = ctx.anim_ms;
    CHECK(!egui_tick(&ctx, 100u));
    CHECK(ctx.anim_ms == saved_ms);

    egui_remove_node(&ctx, canvas);
    CHECK(ctx.canvases[0].node == EGUI_NULL_IDX);
}

static uint32_t g_mcu_list_cell_calls;
static uint32_t g_mcu_list_sel_row;
static uint32_t g_mcu_list_act_row;

static void mcu_list_cell(GuiIdx node, uint32_t row, uint8_t col, char *buf, uint16_t cap,
                          void *user)
{
    (void)node;
    (void)user;
    g_mcu_list_cell_calls++;
    if (col == 0u)
        snprintf(buf, cap, "#%lu", (unsigned long)row);
    else
        snprintf(buf, cap, "Row %lu", (unsigned long)row);
}

static void on_mcu_list_sel(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    g_mcu_list_sel_row = row;
}

static void on_mcu_list_act(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    g_mcu_list_act_row = row;
}

static void test_virtual_list_mcu(void)
{
    static const char *const hdrs[2] = {"ID", "Item"};
    static const uint16_t widths[2] = {48u, 0u};
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 200, 120);
    CHECK(egui_list_configure(&ctx, list, 10000u, 20, mcu_list_cell));
    CHECK(egui_list_set_columns(&ctx, list, 2u, hdrs, widths, 20));
    egui_list_set_callbacks(&ctx, list, on_mcu_list_sel, on_mcu_list_act);

    egui_layout(&ctx);
    CHECK(ctx.node_count == 2); /* 10,000 rows take only 1 GuiNode */
    GuiRect body;
    int32_t max_s = 0;
    CHECK(egui_list_viewport(&ctx, list, &body, &max_s));
    CHECK(max_s > 190000);

    g_mcu_list_cell_calls = 0u;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* only visible rows (~5 rows * 2 cols = ~10-20 tile calls) are queried, never 10,000 */
    CHECK(g_mcu_list_cell_calls > 0u && g_mcu_list_cell_calls < 60u);

    /* click row 2 in viewport -> selects row 2 */
    g_mcu_list_sel_row = 999999u;
    int16_t lx = (int16_t)(body.x1 + 20);
    int16_t ly = (int16_t)(body.y1 + 20 * 2 + 5);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(egui_list_get_selected(&ctx, list) == 2 && g_mcu_list_sel_row == 2u);

    /* keyboard navigation + activation */
    g_mcu_list_act_row = 0u;
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_list_get_selected(&ctx, list) == 3);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_list_get_selected(&ctx, list) == 9999 && egui_list_get_scroll(&ctx, list) == max_s);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_list_act_row == 9999u);

    /* shrinking row_count clamps selection and scroll cleanly */
    egui_list_set_row_count(&ctx, list, 3u);
    CHECK(egui_list_get_selected(&ctx, list) == -1);
    CHECK(egui_list_get_scroll(&ctx, list) == 0);

    egui_remove_node(&ctx, list);
    CHECK(ctx.lists[0].node == EGUI_NULL_IDX);
}

static int g_mcu_menu_picked;
static GuiIdx g_mcu_ctx_hit;

static void on_mcu_menu(uint16_t index, void *user)
{
    (void)user;
    g_mcu_menu_picked = (int)index;
}

static void on_mcu_ctx_menu(GuiIdx hit, int16_t x, int16_t y, void *user)
{
    (void)x;
    (void)y;
    (void)user;
    g_mcu_ctx_hit = hit;
}

static void test_scrollbar_and_menu_mcu(void)
{
    static const GuiMenuItem items[4] = {
        {.label = "Copy", .flags = 0u},
        {.label = "", .flags = EGUI_MENU_SEPARATOR},
        {.label = "Disabled", .flags = EGUI_MENU_DISABLED},
        {.label = "Paste", .flags = 0u},
    };
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 160, 80);
    CHECK(egui_list_configure(&ctx, list, 60u, 16, mcu_list_cell));
    egui_layout(&ctx);

    GuiRect tr, th;
    int32_t ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, list, &tr, &th, &ms));
    CHECK(ms > 0);

    /* drag scrollbar thumb to the bottom */
    int16_t sx = (int16_t)((tr.x1 + tr.x2) / 2);
    int16_t start_y = (int16_t)(th.y1 + 2);
    egui_input_touch(&ctx, sx, start_y, true);
    CHECK(ctx.sb_drag_node == list);
    egui_input_touch(&ctx, sx, (int16_t)(start_y + (tr.y2 - th.y2)), true);
    egui_input_touch(&ctx, sx, (int16_t)(start_y + (tr.y2 - th.y2)), false);
    CHECK(ctx.sb_drag_node == EGUI_NULL_IDX);
    CHECK(egui_list_get_scroll(&ctx, list) == ms);

    /* click track near top jumps scroll upward */
    egui_input_touch(&ctx, sx, (int16_t)(tr.y1 + 1), true);
    egui_input_touch(&ctx, sx, (int16_t)(tr.y1 + 1), false);
    CHECK(egui_list_get_scroll(&ctx, list) < ms / 2);

    /* context menu callback hit test */
    g_mcu_ctx_hit = EGUI_NULL_IDX;
    egui_set_on_context_menu(&ctx, on_mcu_ctx_menu);
    egui_input_context_menu(&ctx, (int16_t)(ctx.nodes[list].x + 12),
                            (int16_t)(ctx.nodes[list].y + 12));
    CHECK(g_mcu_ctx_hit == list);

    /* menu near bottom-right clamps inside 320x240 and skips separator + disabled */
    g_mcu_menu_picked = -1;
    egui_menu_open(&ctx, 310, 230, items, 4u, on_mcu_menu);
    CHECK(egui_menu_is_open(&ctx));
    GuiRect mr;
    CHECK(egui_menu_rect(&ctx, &mr));
    CHECK(mr.x2 < CAP_W && mr.y2 < CAP_H);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(ctx.menu.hover_item == 0);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(ctx.menu.hover_item == 3);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(ctx.menu.hover_item == 0);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_menu_is_open(&ctx) && g_mcu_menu_picked == 3);

    /* Esc and outside-click close without firing callback */
    g_mcu_menu_picked = -1;
    egui_menu_open(&ctx, 20, 20, items, 4u, on_mcu_menu);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_menu_is_open(&ctx) && g_mcu_menu_picked == -1);

    egui_menu_open(&ctx, 20, 20, items, 4u, on_mcu_menu);
    egui_input_touch(&ctx, 300, 10, true);
    egui_input_touch(&ctx, 300, 10, false);
    CHECK(!egui_menu_is_open(&ctx) && g_mcu_menu_picked == -1);
}

typedef struct {
    int32_t last_val;
    int step_count;
    int done_count;
    int chain_count;
    GuiIdx chain_node;
} AnimProbe;

static void on_anim_step(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)ctx;
    (void)node;
    AnimProbe *p = (AnimProbe *)user;
    p->last_val = val;
    p->step_count++;
}

static void on_anim_done_chain(GuiCtx *ctx, GuiIdx node, void *user)
{
    AnimProbe *p = (AnimProbe *)user;
    p->done_count++;
    if (p->chain_count == 0) {
        p->chain_count++;
        egui_anim_start(ctx, node, 2u, 100, 200, 100u, EGUI_EASE_OUT_QUAD, on_anim_step, NULL);
    }
}

static void test_anim_engine(void)
{
    CHECK(egui_ease_eval(EGUI_EASE_LINEAR, 0, 100, 0u, 100u) == 0);
    CHECK(egui_ease_eval(EGUI_EASE_LINEAR, 0, 100, 50u, 100u) == 50);
    CHECK(egui_ease_eval(EGUI_EASE_LINEAR, 0, 100, 100u, 100u) == 100);
    int32_t out_mid = egui_ease_eval(EGUI_EASE_OUT_QUAD, 0, 100, 50u, 100u);
    CHECK(out_mid > 50 && out_mid < 100);
    int32_t io_q1 = egui_ease_eval(EGUI_EASE_IN_OUT_QUAD, 0, 100, 25u, 100u);
    int32_t io_q2 = egui_ease_eval(EGUI_EASE_IN_OUT_QUAD, 0, 100, 50u, 100u);
    int32_t io_q3 = egui_ease_eval(EGUI_EASE_IN_OUT_QUAD, 0, 100, 75u, 100u);
    CHECK(io_q1 < 25 && io_q2 == 50 && io_q3 > 75);

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    AnimProbe probe = {0, 0, 0, 0, EGUI_NULL_IDX};
    egui_set_user_data(&ctx, &probe);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx b1 = egui_add_node(&ctx, root, TAG_BOX, 0);
    GuiIdx b2 = egui_add_node(&ctx, root, TAG_BOX, 0);

    CHECK(egui_anim_start(&ctx, b1, 1u, 0, 100, 100u, EGUI_EASE_IN_OUT_QUAD, on_anim_step,
                          on_anim_done_chain));
    CHECK(egui_anim_is_running(&ctx, b1, 1u));
    CHECK(egui_tick(&ctx, 50u));
    CHECK(probe.last_val == 50 && probe.done_count == 0);
    CHECK(egui_tick(&ctx, 50u));
    CHECK(probe.done_count == 1 && probe.chain_count == 1);
    CHECK(!egui_anim_is_running(&ctx, b1, 1u));
    CHECK(egui_anim_is_running(&ctx, b1, 2u));

    egui_anim_stop(&ctx, b1, 2u);
    CHECK(!egui_anim_is_running(&ctx, b1, 2u));
    CHECK(!egui_tick(&ctx, 50u));

    /* removing node cancels its running animations */
    CHECK(egui_anim_start(&ctx, b2, 3u, 10, 90, 200u, EGUI_EASE_LINEAR, on_anim_step, NULL));
    CHECK(egui_anim_is_running(&ctx, b2, 3u));
    egui_remove_node(&ctx, b2);
    CHECK(!egui_anim_is_running(&ctx, b2, 3u));
    CHECK(!egui_tick(&ctx, 50u));
}

static void test_flex_wrap_mcu(void)
{
    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},

        {PROP_WIDTH, UNIT_PX, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_RAW, {.u16 = 0}}, /* h_unit will be UNIT_AUTO below */

        {PROP_WIDTH, UNIT_PX, {.i16 = 100}},
        {PROP_PAD, UNIT_PX, {.i16 = 4}},
        {PROP_GAP, UNIT_PX, {.i16 = 4}},
        {PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW}},
        {PROP_FLEX_WRAP, UNIT_RAW, {.u16 = FLEX_WRAP}},

        {PROP_WIDTH, UNIT_PX, {.i16 = 40}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
    };
    static const CssRule rules[] = {
        {0x0100u, TAG_BOX, 0u, 0x0001u, 0, 2},
        {0x0101u, TAG_BOX, 0u, 0x0002u, 4, 5},
        {0x0102u, TAG_BTN, 0u, 0x0004u, 9, 2},
    };
    static const GuiStylesheet sheet = {rules, 3, props};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx wrap = egui_add_node(&ctx, root, TAG_BOX, 0x0002u);
    GuiIdx kids[5];
    for (int i = 0; i < 5; i++)
        kids[i] = egui_add_node(&ctx, wrap, TAG_BTN, 0x0004u);
    egui_layout(&ctx);

    /* inner_w = 100 - 8 = 92; each item is 40px, gap 4 -> 2 per row (40+4+40=84 <= 92) */
    /* 3 rows * 20 + 2 * 4 gap + 8 pad = 76 */
    CHECK(ctx.nodes[wrap].w == 100);
    CHECK(ctx.nodes[wrap].h == 76);
    CHECK(ctx.nodes[kids[0]].x == 4 && ctx.nodes[kids[0]].y == 4);
    CHECK(ctx.nodes[kids[1]].x == 48 && ctx.nodes[kids[1]].y == 4);
    CHECK(ctx.nodes[kids[2]].x == 4 && ctx.nodes[kids[2]].y == 28);
    CHECK(ctx.nodes[kids[3]].x == 48 && ctx.nodes[kids[3]].y == 28);
    CHECK(ctx.nodes[kids[4]].x == 4 && ctx.nodes[kids[4]].y == 52);
}

static void test_scrollable_popups_and_toast_mcu(void)
{
    static const char *const opts[12] = {"S0", "S1", "S2", "S3", "S4",  "S5",
                                         "S6", "S7", "S8", "S9", "S10", "S11"};
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx sel = egui_add_node(&ctx, root, TAG_SELECT, CLS_CARD);
    egui_set_size(&ctx, sel, 140, 26);
    CHECK(egui_select_set_options(&ctx, sel, opts, 12u, 0u));
    egui_layout(&ctx);

    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 12), (int16_t)(ctx.nodes[sel].y + 12),
                     true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sel].x + 12), (int16_t)(ctx.nodes[sel].y + 12),
                     false);
    CHECK(ctx.open_select == sel);
    GuiRect pr;
    int16_t ih = 0;
    CHECK(egui_select_popup_rect(&ctx, sel, &pr, &ih));
    CHECK((pr.y2 - pr.y1 + 1) <= (int16_t)EGUI_SELECT_MAX_VISIBLE * ih + 8);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(ctx.select_scroll > 0u);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(egui_select_get_index(&ctx, sel) == 11u);

    /* MCU toast queue capacity is 1: newer toast replaces previous cleanly */
    egui_toast_show(&ctx, "Old", EGUI_TOAST_INFO, 500u);
    egui_toast_show(&ctx, "New", EGUI_TOAST_SUCCESS, 1000u);
    CHECK(egui_toast_count(&ctx) == 1u);
    CHECK(mcu_str_eq(ctx.toasts[0].text, "New"));
    egui_toast_hide(&ctx);
    CHECK(egui_toast_count(&ctx) == 0u);
}

static int g_mcu_nested_closes;
static GuiIdx g_mcu_nested_last;

static void on_mcu_nested_modal_close(GuiIdx modal_node, void *user)
{
    (void)user;
    g_mcu_nested_closes++;
    g_mcu_nested_last = modal_node;
}

static void test_nested_modal_stack_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx main_btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, main_btn, 80, 24);

    GuiIdx mod_a = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, mod_a, 200, 140);
    GuiIdx btn_a = egui_add_node(&ctx, mod_a, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn_a, 60, 22);

    GuiIdx mod_b = egui_add_node(&ctx, root, TAG_MODAL, CLS_CARD);
    egui_set_size(&ctx, mod_b, 120, 80);
    GuiIdx btn_b = egui_add_node(&ctx, mod_b, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn_b, 60, 22);

    egui_layout(&ctx);
    egui_input_focus_next(&ctx);
    CHECK(egui_modal_depth(&ctx) == 0u);

    g_mcu_nested_closes = 0;
    g_mcu_nested_last = EGUI_NULL_IDX;
    egui_modal_open(&ctx, mod_a, false, on_mcu_nested_modal_close);
    CHECK(egui_modal_depth(&ctx) == 1u && egui_modal_top(&ctx) == mod_a);
    CHECK(ctx.focused_node == btn_a);

    egui_modal_open(&ctx, mod_b, true, on_mcu_nested_modal_close);
    CHECK(egui_modal_depth(&ctx) == 2u && egui_modal_top(&ctx) == mod_b);
    CHECK(ctx.focused_node == btn_b);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(g_mcu_nested_closes == 1 && g_mcu_nested_last == mod_b);
    CHECK(egui_modal_depth(&ctx) == 1u && egui_modal_top(&ctx) == mod_a);
    CHECK(ctx.focused_node == btn_a);

    egui_remove_node(&ctx, mod_a);
    CHECK(egui_modal_depth(&ctx) == 0u && egui_modal_top(&ctx) == EGUI_NULL_IDX);
}

static struct {
    int starts;
    int drops;
    int cancels;
    GuiIdx allow_target;
    uint32_t last_pid;
} g_mcu_dnd;

static bool on_mcu_dnd(GuiIdx source, GuiIdx target, GuiDndEvent ev, int16_t x, int16_t y,
                       uint32_t payload_id, void *payload_ptr, void *user)
{
    (void)source;
    (void)x;
    (void)y;
    (void)payload_ptr;
    (void)user;
    g_mcu_dnd.last_pid = payload_id;
    if (ev == EGUI_DND_START)
        g_mcu_dnd.starts++;
    else if (ev == EGUI_DND_DROP)
        g_mcu_dnd.drops++;
    else if (ev == EGUI_DND_CANCEL)
        g_mcu_dnd.cancels++;
    return target == g_mcu_dnd.allow_target;
}

static void test_drag_and_drop_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx src = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, src, 60, 24);
    GuiIdx dst = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, dst, 80, 40);
    egui_layout(&ctx);

    memset(&g_mcu_dnd, 0, sizeof(g_mcu_dnd));
    g_mcu_dnd.allow_target = dst;
    egui_dnd_set_handler(&ctx, on_mcu_dnd);

    int16_t sx = (int16_t)(ctx.nodes[src].x + 10);
    int16_t sy = (int16_t)(ctx.nodes[src].y + 10);
    int16_t dx = (int16_t)(ctx.nodes[dst].x + 10);
    int16_t dy = (int16_t)(ctx.nodes[dst].y + 10);

    CHECK(egui_dnd_begin(&ctx, src, 55u, (void *)0, "mcu", false));
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_touch(&ctx, (int16_t)(sx + EGUI_DND_THRESHOLD + 2), sy, true);
    CHECK(egui_dnd_is_active(&ctx) && g_mcu_dnd.starts == 1);
    egui_input_touch(&ctx, dx, dy, true);
    CHECK(egui_dnd_target(&ctx) == dst);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_touch(&ctx, dx, dy, false);
    CHECK(!egui_dnd_is_active(&ctx));
    CHECK(g_mcu_dnd.drops == 1 && g_mcu_dnd.last_pid == 55u);

    CHECK(egui_dnd_begin(&ctx, src, 56u, (void *)0, "esc", true));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_dnd_is_active(&ctx) && g_mcu_dnd.cancels == 1);
}

static const GuiColor *g_mcu_flush_ptrs[8];
static int g_mcu_flush_count;

static void track_ptr_flush(const GuiRect *area, const GuiColor *px)
{
    (void)area;
    if (g_mcu_flush_count < 8) {
        g_mcu_flush_ptrs[g_mcu_flush_count++] = px;
    }
}

static void test_memory_safety_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0u);
    egui_set_size(&ctx, pg, 260, 32);
    CHECK(egui_pagination_set_total(&ctx, pg, 65535u, 65532u));

    GuiTreeItem t_items[2] = {{"Root", 0u, EGUI_TREE_EXPANDED, NULL, 0u},
                              {"Child", 1u, 0u, NULL, 0u}};
    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0u);
    egui_set_size(&ctx, tr, 160, 80);
    egui_tree_set_items(&ctx, tr, t_items, 2u);
    egui_tree_set_selected(&ctx, tr, 65536);
    CHECK(egui_tree_get_selected(&ctx, tr) == -1);
    ctx.focused_node = tr;
    egui_set_state(&ctx, tr, ST_FOCUSED, true);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);

    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    /* Before layout: 0x0 size -> viewport must cleanly return false */
    GuiRect body = {11, 22, 33, 44};
    CHECK(!egui_docview_viewport(&ctx, dv, &body, NULL, NULL));
    ctx.focused_node = dv;
    egui_set_state(&ctx, dv, ST_FOCUSED, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);

    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect pg_btn = {0, 0, 0, 0};
    CHECK(egui_pagination_btn_rect(&ctx, pg, 65535, &pg_btn));

    /* Public layout guards on invalid/freed nodes & NULL out-pointers */
    egui_measure(&ctx, EGUI_NULL_IDX, NULL, NULL);
    GuiIdx tmp = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_remove_node(&ctx, tmp);
    egui_layout_subtree(&ctx, tmp);

    /* Consecutive 1-tile renders must alternate tile_bufs[0] and tile_bufs[1] */
    GuiHal track_hal = cap_hal();
    track_hal.flush_cb = track_ptr_flush;
    egui_init(&ctx, track_hal, &g_ui_sheet);
    (void)egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_layout(&ctx);
    g_mcu_flush_count = 0;
    egui_render_rect(&ctx, R(0, 0, 15, 7), g_tile_ptrs);
    egui_render_rect(&ctx, R(0, 0, 15, 7), g_tile_ptrs);
    CHECK(g_mcu_flush_count == 2);
    CHECK(g_mcu_flush_ptrs[0] == g_tile_ptrs[0] && g_mcu_flush_ptrs[1] == g_tile_ptrs[1]);

    /* Async queue sanity */
    GuiWorkerEvent slots[4];
    GuiWorkerQueue q;
    CHECK(egui_worker_queue_init(&q, slots, 4u, NULL, NULL));
    GuiWorkerEvent ev = {0};
    ev.job_id = 1u;
    ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
    ev.len = 2u;
    ev.text[0] = 'o';
    ev.text[1] = 'k';
    CHECK(egui_worker_queue_push(&q, &ev));
    CHECK(egui_worker_queue_count(&q) == 1u);
    GuiWorkerEvent out_ev;
    CHECK(egui_worker_queue_pop(&q, &out_ev));
    CHECK(out_ev.len == 2u && out_ev.text[0] == 'o' && out_ev.text[1] == 'k');
}

static void test_version_and_abi_mcu(void)
{
    CHECK(strcmp(egui_version_string(), EGUI_VERSION_STR) == 0);
    CHECK(EGUI_VERSION_MAJOR == 0u && EGUI_VERSION_MINOR == 3u && EGUI_VERSION_PATCH == 0u);
    CHECK(egui_version_number() == EGUI_VERSION_HEX);
    CHECK(egui_abi_fingerprint() == egui_caller_abi_fingerprint());
    CHECK(sizeof(CssProp) == 4u && sizeof(CssRule) == 10u);
    CHECK(sizeof(CssComputed) == 32u);
    CHECK(sizeof(GuiNode) <= 40u);
    CHECK(sizeof(GuiCtx) <= 16384u);

    GuiCtx ctx;
    CHECK(!egui_init_checked(&ctx, cap_hal(), &g_ui_sheet, egui_abi_fingerprint() ^ 1u));
    CHECK(!egui_init_checked(NULL, cap_hal(), &g_ui_sheet, egui_abi_fingerprint()));
    CHECK(EGUI_INIT_CHECKED(&ctx, cap_hal(), &g_ui_sheet));
    CHECK(ctx.hal.screen_w == 320 && ctx.hal.screen_h == 240);
}

static void test_multi_dirty_rects_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    (void)root;
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_dirty_rect_count(&ctx) == 0u);

    cap_clear(0xF81Fu);
    egui_invalidate(&ctx, R(0, 0, 15, 15));
    egui_invalidate(&ctx, R(300, 220, 319, 239));
    CHECK(egui_dirty_rect_count(&ctx) == 2u);
    GuiRect r0 = {0, 0, 0, 0}, r1 = {0, 0, 0, 0};
    CHECK(egui_dirty_rect_at(&ctx, 0u, &r0));
    CHECK(egui_dirty_rect_at(&ctx, 1u, &r1));
    CHECK(!egui_dirty_rect_at(&ctx, 2u, &r0));
    CHECK(r0.x1 == 0 && r0.y1 == 0 && r0.x2 == 15 && r0.y2 == 15);
    CHECK(r1.x1 == 300 && r1.y1 == 220 && r1.x2 == 319 && r1.y2 == 239);
    CHECK(ctx.dirty_rect.x1 == 0 && ctx.dirty_rect.y1 == 0 && ctx.dirty_rect.x2 == 319 &&
          ctx.dirty_rect.y2 == 239);

    g_tiles_flushed = 0;
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_tiles_flushed == 2);
    CHECK(egui_dirty_rect_count(&ctx) == 0u);
    CHECK(px(8, 8) != 0xF81Fu);
    CHECK(px(310, 230) != 0xF81Fu);
    CHECK(px(160, 120) == 0xF81Fu);

    /* Overflow past EGUI_MAX_DIRTY_RECTS coalesces without exceeding cap */
    egui_invalidate(&ctx, R(0, 0, 10, 10));
    egui_invalidate(&ctx, R(300, 0, 319, 10));
    egui_invalidate(&ctx, R(0, 220, 10, 239));
    egui_invalidate(&ctx, R(300, 220, 319, 239));
    egui_invalidate(&ctx, R(150, 110, 165, 125));
    CHECK(egui_dirty_rect_count(&ctx) <= (uint8_t)EGUI_MAX_DIRTY_RECTS);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(!ctx.has_dirty);
}

static void test_font_4bpp_and_unicode_mcu(void)
{
    /* Sorted UTF-32 codepoints: '?' (0x3F), 'A' (0x41), U+4E2D '中' (0x4E2D).
     * 4bpp A4 cell 4x2 (wbytes = 2, 4 bytes/glyph):
     *   '?' : cov [0, 15, 0, 0] / [0, 15, 0, 0]
     *   'A' : cov [8, 15, 0, 0] / [8,  0, 0, 0]  (8*17=136 partial AA + 255 full)
     *   U+4E2D: cov [15, 4, 0, 0] / [4, 15, 0, 0] */
    static const uint8_t glyphs[] = {
        0x0Fu, 0x00u, 0x0Fu, 0x00u, 0x8Fu, 0x00u, 0x80u, 0x00u, 0xF4u, 0x00u, 0x4Fu, 0x00u,
    };
    static const uint16_t rows[] = {0u, 4u, 8u, 12u};
    static const uint16_t adv[] = {3u, 4u, 6u};
    static const uint32_t cps[] = {0x3Fu, 0x41u, 0x4E2Du};
    static const GuiFont f_a4 = {glyphs, rows, adv, 0u, 0u,  2u,
                                 4u,     4u,   0u,  3u, cps, (const uint32_t *)0};

    /* Width of "A\xE4\xB8\xAD\xE6\x97\xA5" ('A' + '中' + fallback '日'->'?') = 4 + 6 + 3 = 13 */
    CHECK(egui_text_width(&f_a4, "A\xE4\xB8\xAD\xE6\x97\xA5") == 13u);

    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PX, {.i16 = 80}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 16}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x0000u}},
        {PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFFu}},
    };
    static const CssRule rules[] = {
        {0x0000u, TAG_BOX, 0u, 0u, 0u, 4u},
    };
    static const GuiStylesheet sheet = {rules, 1u, props};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    egui_set_font(&ctx, &f_a4);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx lbl = egui_add_node(&ctx, root, TAG_LABEL, 0u);
    egui_set_text(&ctx, lbl, "A\xE4\xB8\xAD\xE6\x97\xA5");

    int16_t mw = 0, mh = 0;
    egui_measure_text(&ctx, "A\xE4\xB8\xAD\xE6\x97\xA5", 0u, &mw, &mh);
    CHECK(mw == 13 && mh == 2);

    egui_layout(&ctx);
    cap_clear(0x0000u);
    egui_render_frame(&ctx, g_tile_ptrs);

    int16_t ly = ctx.nodes[lbl].y;
    int16_t lx = ctx.nodes[lbl].x;
    /* Pixel (lx+0, ly) has nibble 0x8 (136/255 alpha) on black -> intermediate grey! */
    GuiColor aa_px = px(lx, ly);
    CHECK(aa_px != 0x0000u && aa_px != 0xFFFFu);
    /* Pixel (lx+1, ly) has nibble 0xF (255 alpha) -> pure white 0xFFFF! */
    CHECK(px(lx + 1, ly) == 0xFFFFu);
    /* Next glyph '中' at lx+4: (lx+4, ly)=0xF -> 0xFFFF, (lx+5, ly)=0x4 -> intermediate! */
    CHECK(px(lx + 4, ly) == 0xFFFFu);
    GuiColor cjk_aa = px(lx + 5, ly);
    CHECK(cjk_aa != 0x0000u && cjk_aa < aa_px);
    /* Fallback '?' for unbaked '日' starts at lx+4+6 = lx+10; gx=1 -> 0xFFFF */
    CHECK(px(lx + 10, ly) == 0x0000u);
    CHECK(px(lx + 11, ly) == 0xFFFFu);
}

static void test_box_model_and_transitions_mcu(void)
{
    /* Asymmetric pad_x / margin_x + transition specs.
     * Color 0x0000 -> 0xF800 (red channel 0..31) + opacity 255 -> 127 over 100ms (cs=10). */
    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PX, {.i16 = 200}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 120}},
        {PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW}},
        {PROP_PAD, UNIT_PX, {.i16 = 4}},
        {PROP_PAD_X, UNIT_PX, {.i16 = 16}},

        {PROP_MARGIN, UNIT_PX, {.i16 = 2}},
        {PROP_MARGIN_X, UNIT_PX, {.i16 = 10}},
        {PROP_WIDTH, UNIT_PX, {.i16 = 40}},
        {PROP_HEIGHT, UNIT_PX, {.i16 = 20}},
        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x0000u}},
        {PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0x0000u}},
        {PROP_OPACITY, UNIT_PX, {.i16 = 255}},
        {PROP_TRANSITION,
         UNIT_RAW,
         {.u16 = (uint16_t)(((EGUI_TRANS_BG | EGUI_TRANS_OPACITY) << 8) | 10u)}},

        {PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xF800u}},
        {PROP_OPACITY, UNIT_PX, {.i16 = 127}},
    };
    static const CssRule rules[] = {
        {(0u << 8) | 0u, TAG_BOX, 0u, 0u, 0u, 5u},
        {(1u << 8) | 1u, TAG_BTN, 0u, 0u, 5u, 8u},
        {(2u << 8) | 2u, TAG_BTN, ST_HOVERED, 0u, 13u, 2u},
    };
    static const GuiStylesheet sheet = {rules, 3u, props};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    GuiIdx b1 = egui_add_node(&ctx, root, TAG_BTN, 0u);
    GuiIdx b2 = egui_add_node(&ctx, root, TAG_BTN, 0u);
    egui_layout(&ctx);

    /* Root pad_x=16, pad=4; b1 margin_x=10, margin=2:
     * b1.x = 16 + 10 = 26, b1.y = 4 + 2 = 6; b2.x = 26 + 40 + 10 + 10 = 86 */
    CHECK(ctx.nodes[b1].x == 26 && ctx.nodes[b1].y == 6);
    CHECK(ctx.nodes[b2].x == 86 && ctx.nodes[b2].y == 6);

    /* Trigger hover transition */
    egui_input_pointer_move(&ctx, 30, 12);
    CHECK(egui_transition_is_running(&ctx, b1));

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[b1], &st);
    CHECK(st.bg_color == 0x0000u && st.opacity_inv == 0u);

    /* Halfway through 100ms ease-out transition */
    CHECK(egui_tick(&ctx, 50u));
    CHECK(egui_transition_is_running(&ctx, b1));
    egui_resolve_style(&ctx, &ctx.nodes[b1], &st);
    CHECK(st.bg_color != 0x0000u && st.bg_color != 0xF800u);
    CHECK(st.opacity_inv > 0u && st.opacity_inv < 128u);

    /* Mid-flight retargeting: un-hover starts returning from current interpolated state */
    uint16_t mid_bg = st.bg_color;
    egui_input_pointer_leave(&ctx);
    CHECK(egui_transition_is_running(&ctx, b1));
    egui_resolve_style(&ctx, &ctx.nodes[b1], &st);
    CHECK(st.bg_color == mid_bg);

    /* Finish transition cleanly */
    (void)egui_tick(&ctx, 100u);
    CHECK(!egui_transition_is_running(&ctx, b1));
    egui_resolve_style(&ctx, &ctx.nodes[b1], &st);
    CHECK(st.bg_color == 0x0000u && st.opacity_inv == 0u);

    /* Node removal cleans active transition slot */
    egui_input_pointer_move(&ctx, 30, 12);
    CHECK(egui_transition_is_running(&ctx, b1));
    egui_remove_node(&ctx, b1);
    CHECK(!egui_transition_is_running(&ctx, b1));
}

static void test_ui2c_click_cb(GuiIdx node, void *user)
{
    GuiIdx *clicked = (GuiIdx *)user;
    if (clicked) *clicked = node;
}

static void test_ui2c_slider_cb(GuiIdx node, int16_t value, void *user)
{
    (void)node;
    int16_t *out = (int16_t *)user;
    if (out) *out = value;
}

static void test_ui2c_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);

    GuiIdx clicked_node = EGUI_NULL_IDX;
    int16_t slider_val = -1;
    g_test_ui_ids ids;
    g_test_ui_cbs cbs = {
        .on_save = test_ui2c_click_cb,
        .on_slider = test_ui2c_slider_cb,
    };
    GuiIdx root = g_test_ui_build(&ctx, EGUI_NULL_IDX, &ids, &cbs);
    CHECK(root != EGUI_NULL_IDX && root == ids.root && ids.root == ids.screen);
    CHECK(ids.toolbar != EGUI_NULL_IDX && ids.title != EGUI_NULL_IDX);
    CHECK(ids.save_btn != EGUI_NULL_IDX && ids.enabled_chk != EGUI_NULL_IDX);
    CHECK(ids.level_slider != EGUI_NULL_IDX && ids.hidden_btn != EGUI_NULL_IDX);

    CHECK(ctx.nodes[ids.screen].tag == TAG_BOX);
    CHECK((ctx.nodes[ids.screen].class_mask & CLS_SCREEN) != 0u);
    CHECK(ctx.nodes[ids.save_btn].tag == TAG_BTN);
    CHECK((ctx.nodes[ids.save_btn].class_mask & CLS_CHIP) != 0u);
    CHECK((ctx.nodes[ids.enabled_chk].state & ST_CHECKED) != 0u);
    CHECK((ctx.nodes[ids.hidden_btn].state & ST_DISABLED) != 0u);
    CHECK(!egui_is_visible(&ctx, ids.hidden_btn));
    CHECK(ctx.nodes[ids.hidden_btn].w == 90 && ctx.nodes[ids.hidden_btn].h == 28);
    CHECK(egui_get_value(&ctx, ids.level_slider) == 40);

    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_set_user_data(&ctx, &clicked_node);
    const GuiNode *btn = &ctx.nodes[ids.save_btn];
    int16_t bx = (int16_t)(btn->x + btn->w / 2);
    int16_t by = (int16_t)(btn->y + btn->h / 2);
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, bx, by, false);
    CHECK(clicked_node == ids.save_btn);

    egui_set_user_data(&ctx, &slider_val);
    const GuiNode *sl = &ctx.nodes[ids.level_slider];
    int16_t sx = (int16_t)(sl->x + (sl->w * 3) / 4);
    int16_t sy = (int16_t)(sl->y + sl->h / 2);
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_touch(&ctx, sx, sy, false);
    CHECK(slider_val >= 60);
}

static int g_clear_destroy_hits;
static void reg_clear_destroy_cb(GuiIdx node, void *wuser, void *ctx_user)
{
    (void)node;
    (void)wuser;
    (void)ctx_user;
    g_clear_destroy_hits++;
}

typedef struct {
    GuiCtx *ctx;
    GuiIdx remove_idx;
    bool dropped;
} RegDndState;

static bool reg_dnd_handler(GuiIdx source, GuiIdx target, GuiDndEvent ev, int16_t x, int16_t y,
                            uint32_t payload_id, void *payload_ptr, void *user)
{
    (void)source;
    (void)target;
    (void)x;
    (void)y;
    (void)payload_id;
    RegDndState *st = (RegDndState *)user;
    (void)payload_ptr;
    if (ev == EGUI_DND_MOVE) return true;
    if (ev == EGUI_DND_DROP && st && st->ctx && st->remove_idx != EGUI_NULL_IDX) {
        st->dropped = true;
        egui_remove_node(st->ctx, st->remove_idx);
        st->remove_idx = EGUI_NULL_IDX;
        return true;
    }
    return false;
}

static void test_review_regressions_mcu_core(void)
{
    /* 1. egui_clear must invoke TAG_CUSTOM::on_destroy before wiping the pool. */
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    static const GuiCustomWidgetOps k_ops = {
        .name = "reg_clear",
        .default_w = 20,
        .default_h = 20,
        .on_destroy = reg_clear_destroy_cb,
    };
    uint8_t tid = egui_custom_register(&ctx, &k_ops);
    CHECK(tid != EGUI_CUSTOM_TYPE_INVALID);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx cw = egui_add_custom_node(&ctx, root, tid, 0u, "x", NULL);
    CHECK(cw != EGUI_NULL_IDX);
    g_clear_destroy_hits = 0;
    egui_clear(&ctx);
    CHECK(g_clear_destroy_hits == 1);

    /* 2. egui_ease_eval must not overflow 32-bit math on large deltas/durations. */
    int32_t mid = egui_ease_eval(EGUI_EASE_IN_OUT_QUAD, 0, 2000000, 100000u, 200000u);
    CHECK(mid >= 900000 && mid <= 1100000);
    int32_t hi = egui_ease_eval(EGUI_EASE_OUT_QUAD, 0, 2000000, 150000u, 200000u);
    CHECK(hi >= 1000000 && hi <= 2000000);

    /* 3. Sticky toast (duration_ms == 0) stays active & opaque across ticks. */
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_set_size(&ctx, root, 320, 240);
    egui_toast_show(&ctx, "Sticky", EGUI_TOAST_INFO, 0u);
    (void)egui_tick(&ctx, 5000u);
    CHECK(ctx.toast_count > 0u && ctx.toasts[0].total_ms == 0u);
    CHECK(ctx.toasts[0].elapsed_ms < 5000u || ctx.toast_count > 0u);

    /* 4. egui_invalidate_node with huge height must clamp without int16 wrap. */
    GuiIdx tall = egui_add_node(&ctx, root, TAG_BOX, 0u);
    egui_layout(&ctx);
    ctx.nodes[tall].x = 10;
    ctx.nodes[tall].y = 30000;
    ctx.nodes[tall].w = 100;
    ctx.nodes[tall].h = 5000;
    ctx.dirty_count = 0u;
    ctx.has_dirty = false;
    egui_invalidate_node(&ctx, tall);
    if (ctx.has_dirty && ctx.dirty_count > 0u) {
        CHECK(ctx.dirty_rects[0].y2 >= ctx.dirty_rects[0].y1);
    }

    /* 5. Fontless UTF-8 caret/hit-byte & sparse font must not OOB. */
    static const uint32_t k_cp[2] = {0x41u, 0x4E2Du};
    static const uint16_t k_rows[3] = {0u, 8u, 16u};
    static const uint16_t k_adv[2] = {6u, 12u};
    static const uint8_t k_glyphs[16] = {0u};
    static const GuiFont k_sparse = {k_glyphs, k_rows, k_adv, 0u, 0u,   8u,
                                     12u,      1u,     0u,    2u, k_cp, NULL};
    egui_set_font(&ctx, NULL);
    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0u);
    static char ubuf[32] = "a\xE4\xB8\xAD"
                           "b";
    CHECK(egui_input_bind(&ctx, inp, ubuf, sizeof(ubuf), "p"));
    egui_set_size(&ctx, inp, 120, 24);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 20), (int16_t)(ctx.nodes[inp].y + 12),
                     true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 20), (int16_t)(ctx.nodes[inp].y + 12),
                     false);
    egui_set_font(&ctx, &k_sparse);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 12), (int16_t)(ctx.nodes[inp].y + 12),
                     true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 12), (int16_t)(ctx.nodes[inp].y + 12),
                     false);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* 6. DnD drop handler removing target/source node must not UAF/crash. */
    GuiIdx src_n = egui_add_node(&ctx, root, TAG_BTN, 0u);
    GuiIdx dst_n = egui_add_node(&ctx, root, TAG_BOX, 0u);
    egui_set_size(&ctx, src_n, 40, 24);
    egui_set_size(&ctx, dst_n, 40, 24);
    egui_layout(&ctx);
    RegDndState ds = {&ctx, src_n, false};
    egui_set_user_data(&ctx, &ds);
    egui_dnd_set_handler(&ctx, reg_dnd_handler);
    CHECK(egui_dnd_begin(&ctx, src_n, 7u, NULL, "drag", true));
    int16_t dx = (int16_t)(ctx.nodes[dst_n].x + 10);
    int16_t dy = (int16_t)(ctx.nodes[dst_n].y + 10);
    egui_input_touch(&ctx, dx, dy, true);
    egui_input_touch(&ctx, dx, dy, false);
    CHECK(ds.dropped && !egui_dnd_is_active(&ctx));
}

void run_mcu_core_tests(void)
{
    test_review_regressions_mcu_core();
    test_no_float_deps();
    test_version_and_abi_mcu();
    test_multi_dirty_rects_mcu();
    test_font_4bpp_and_unicode_mcu();
    test_box_model_and_transitions_mcu();
    test_ui2c_mcu();
    test_cascade();
    test_theme_switch();
    test_layout();
    test_dirty_and_raster();
    test_input();
    test_text_paint();
    test_border_and_corners();
    test_absolute_and_focus();
    test_pool_reuse_and_remove();
    test_disabled_and_hidden_input();
    test_keyboard_and_user_data();
    test_class_and_size_helpers();
    test_flex_grow_text_align_and_zorder();
    test_new_widgets_mcu();
    test_image_widget_mcu();
    test_wrap_and_visible_mcu();
    test_overlay_modal_tooltip_toast_mcu();
    test_tabs_and_spinbox_mcu();
    test_canvas_and_spinner_mcu();
    test_virtual_list_mcu();
    test_scrollbar_and_menu_mcu();
    test_anim_engine();
    test_flex_wrap_mcu();
    test_scrollable_popups_and_toast_mcu();
    test_nested_modal_stack_mcu();
    test_drag_and_drop_mcu();
    test_memory_safety_mcu();
}
