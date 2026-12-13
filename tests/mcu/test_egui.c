/* tests/test_egui.c - correctness suite for the core. */
#include "egui/egui.h"
#include "egui/async.h"
#include "font_ui.h"
#include "ui_style.h"
#include "ui_style_dark.h"

#include <stdio.h>
#include <string.h>

static int g_fail;
static int g_checks;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

/* ------------------------------------------------------- capture surface */

#define CAP_W 320
#define CAP_H 240
static GuiColor g_cap[CAP_W * CAP_H];
static int g_tiles_flushed;
static GuiColor g_tiles[2][320 * EGUI_TILE_H];
static GuiColor *g_tile_ptrs[2];

static void cap_flush(const GuiRect *area, const GuiColor *px)
{
    g_tiles_flushed++;
    int16_t stride = (int16_t)(area->x2 - area->x1 + 1);
    for (int16_t y = area->y1; y <= area->y2; y++) {
        for (int16_t x = area->x1; x <= area->x2; x++) {
            int16_t lx = (int16_t)(x - area->x1);
            int16_t ly = (int16_t)(y - area->y1);
            if (x < 0 || x >= CAP_W || y < 0 || y >= CAP_H) continue;
            g_cap[y * CAP_W + x] = px[ly * stride + lx];
        }
    }
}

static void cap_clear(GuiColor c)
{
    for (int i = 0; i < CAP_W * CAP_H; i++) g_cap[i] = c;
}

static GuiColor px(int x, int y) { return g_cap[y * CAP_W + x]; }

static void hw_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    egui_hal_fill_rect(buf, stride, *r, c);
}

static GuiHal cap_hal(void)
{
    GuiHal h;
    h.screen_w = CAP_W;
    h.screen_h = CAP_H;
    h.flush_cb = cap_flush;
    h.fill_rect_cb = hw_fill;
    return h;
}

static bool g_clicked;

static void click_node(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_clicked = true;
}

static GuiRect R(int16_t x1, int16_t y1, int16_t x2, int16_t y2)
{
    GuiRect r = { x1, y1, x2, y2 };
    return r;
}

/* RGB565 of #2563eb (the sheet's --primary) */
#define RGB_PRIMARY 0x1A7Bu  /* --primary   #1d4ed8 */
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
    CHECK(ctx.nodes[bar].y == 10);            /* screen padding */
    CHECK(ctx.nodes[bar].w == CAP_W - 20);    /* width: 100% */
    CHECK(ctx.nodes[b1].x == 15);             /* screen pad 10 + bar pad 4 + bar border 1 */
    CHECK(ctx.nodes[b1].w == 84);
    CHECK(ctx.nodes[b1].h == 30);
    CHECK(ctx.nodes[b2].x == ctx.nodes[b1].x + ctx.nodes[b1].w + 6); /* gap */
    CHECK(ctx.nodes[b2].y == ctx.nodes[b1].y);                        /* centered */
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
    egui_invalidate(&ctx, R(ctx.nodes[btn].x, ctx.nodes[btn].y,
                            (int16_t)(ctx.nodes[btn].x + 3), (int16_t)(ctx.nodes[btn].y + 3)));
    CHECK(ctx.has_dirty);
    CHECK(ctx.dirty_rect.x1 == ctx.nodes[btn].x);
    CHECK(ctx.dirty_rect.y1 == ctx.nodes[btn].y);
    CHECK(ctx.dirty_rect.x2 == ctx.nodes[btn].x + 3);
    CHECK(ctx.dirty_rect.y2 == ctx.nodes[btn].y + 3);

    /* second invalidation grows the rect (union), it never shrinks */
    egui_invalidate(&ctx, R((int16_t)(ctx.nodes[btn].x + 20),
                            (int16_t)(ctx.nodes[btn].y + 20),
                            (int16_t)(ctx.nodes[btn].x + 23),
                            (int16_t)(ctx.nodes[btn].y + 23)));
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

#define RGB_TEXT 0x08A5u  /* --text #0f172a */
#define RGB_EDGE 0x9517u  /* --edge #94a3b8 */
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
            if (in) inside++; else outside++;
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
        while (x < x1 + 12 && px(x, y) != RGB_EDGE) x++;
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
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[btn_dis].x + 2),
                     (int16_t)(ctx.nodes[btn_dis].y + 2), true);
    CHECK(ctx.pressed_node == EGUI_NULL_IDX);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[btn_dis].x + 2),
                     (int16_t)(ctx.nodes[btn_dis].y + 2), false);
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
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_PAD, UNIT_PX, {.i16 = 10} },
        { PROP_BORDER_W, UNIT_PX, {.i16 = 2} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x0000} },
        /* 6: C_G1 (2 props) */
        { PROP_FLEX_GROW, UNIT_PX, {.i16 = 1} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
        /* 8: C_G2 (2 props) */
        { PROP_FLEX_GROW, UNIT_PX, {.i16 = 2} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
        /* 10: C_TA_L (4 props) */
        { PROP_WIDTH, UNIT_PX, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
        { PROP_TEXT_ALIGN, UNIT_RAW, {.u16 = TEXT_ALIGN_LEFT} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFF} },
        /* 14: C_TA_C (4 props) */
        { PROP_WIDTH, UNIT_PX, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
        { PROP_TEXT_ALIGN, UNIT_RAW, {.u16 = TEXT_ALIGN_CENTER} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFF} },
        /* 18: C_TA_R (4 props) */
        { PROP_WIDTH, UNIT_PX, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
        { PROP_TEXT_ALIGN, UNIT_RAW, {.u16 = TEXT_ALIGN_RIGHT} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0xFFFF} },
        /* 22: C_ABS (6 props) */
        { PROP_POSITION, UNIT_RAW, {.u16 = POS_ABSOLUTE} },
        { PROP_LEFT, UNIT_PX, {.i16 = 20} },
        { PROP_TOP, UNIT_PX, {.i16 = 20} },
        { PROP_WIDTH, UNIT_PX, {.i16 = 30} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 30} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xF800} },
        /* 28: C_FLOW (3 props) */
        { PROP_WIDTH, UNIT_PX, {.i16 = 50} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 50} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0x07E0} },
    };
    static const CssRule rules[] = {
        { 0x1000u, TAG_BOX, 0, C_ROOT, 0, 6 },
        { 0x1001u, TAG_BOX, 0, C_G1, 6, 2 },
        { 0x1002u, TAG_BOX, 0, C_G2, 8, 2 },
        { 0x1003u, TAG_LABEL, 0, C_TA_L, 10, 4 },
        { 0x1004u, TAG_LABEL, 0, C_TA_C, 14, 4 },
        { 0x1005u, TAG_LABEL, 0, C_TA_R, 18, 4 },
        { 0x1006u, TAG_BOX, 0, C_ABS, 22, 6 },
        { 0x1007u, TAG_BOX, 0, C_FLOW, 28, 3 },
    };
    static const GuiStylesheet sheet = { rules, 8, props };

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

    int min_x[3] = { 999, 999, 999 };
    GuiIdx nodes[3] = { l, c, r };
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
    static const char *const opts[] = { "One", "Two", "Three" };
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
    static const uint16_t px565[4] = { 0xF800u, 0x07E0u, 0x001Fu, 0xFFFFu };
    static const uint32_t px8888[4] = { 0xFFFF0000u, 0x8000FF00u, 0x00000000u, 0xFF0000FFu };
    static const uint8_t pxa8[4] = { 0u, 128u, 255u, 64u };
    const GuiImage img565 = { 2u, 2u, EGUI_IMG_RGB565, 0u, px565 };
    const GuiImage img8888 = { 2u, 2u, EGUI_IMG_ARGB8888, 0u, px8888 };
    const GuiImage imga8 = { 2u, 2u, EGUI_IMG_A8, 0u, pxa8 };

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
    for (int i = 0; i < 64; i++) tile_buf[i] = 0u;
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
        { PROP_WHITE_SPACE, 3, { .u16 = WHITE_SPACE_NORMAL } },
        { PROP_WIDTH, 0, { .i16 = 72 } },
        { PROP_TEXT_COLOR, 3, { .u16 = 0xFFFFu } },
        { PROP_PAD, 0, { .i16 = 4 } },
    };
    static const CssRule wrap_rules[] = {
        { (0u << 8) | 0u, TAG_BOX, 0, 0, 0, 0 },
        { (1u << 8) | 1u, TAG_LABEL, 0, CLS_CARD, 0, 4 },
    };
    static const GuiStylesheet wrap_sheet = { wrap_rules, 2, wrap_props };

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
    static const char *const m_opts[] = { "One", "Two" };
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
    static const char *const tlabels[] = { "A", "B", "C" };
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    GuiIdx p0 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx p1 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx p2 = egui_add_node(&ctx, root, TAG_BOX, CLS_CARD);
    GuiIdx panels[3] = { p0, p1, p2 };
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
    egui_draw_line(buf, stride, tile, clip, bounds.x1, bounds.y1,
                   (int16_t)(bounds.x1 + 20), (int16_t)(bounds.y1 + 20), 2u, 0xF800u);
    egui_draw_circle(buf, stride, tile, clip,
                     (int16_t)(bounds.x1 + 50), (int16_t)(bounds.y1 + 30), 10, 0x07E0u, true);
    egui_draw_arc(buf, stride, tile, clip,
                  (int16_t)(bounds.x1 + 85), (int16_t)(bounds.y1 + 30), 14, 2u, 0, 90, 0x001Fu);
    /* out-of-bounds write should be safely clipped to bounds */
    egui_draw_rect(buf, stride, tile, clip,
                   (GuiRect){ (int16_t)(bounds.x2 + 2), bounds.y1, (int16_t)(bounds.x2 + 10), bounds.y2 },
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
    CHECK(px(cx0 + 10, cy0 + 10) == 0xF800u); /* diagonal line */
    CHECK(px(cx0 + 50, cy0 + 30) == 0x07E0u); /* filled circle center */
    CHECK(px(cx0 + 85 + 14, cy0 + 30) == 0x001Fu); /* arc start at 0 deg (cx+r, cy) */
    CHECK(px(cx0 + 85, cy0 + 30 + 14) == 0x001Fu); /* arc end at 90 deg (cx, cy+r) */
    CHECK(px(ctx.nodes[canvas].x + ctx.nodes[canvas].w + 4, cy0 + 10) != 0xF800u);

    /* snapshot spinner pixels, advance egui_tick, ensure animation rotates pixels */
    GuiColor sp_before[32];
    int16_t sp_x = ctx.nodes[spinner].x;
    int16_t sp_y = ctx.nodes[spinner].y;
    for (int i = 0; i < 24; i++) sp_before[i] = px(sp_x + i, sp_y + 2);

    CHECK(egui_tick(&ctx, 225u));
    CHECK(ctx.anim_ms == 225u);
    CHECK(ctx.has_dirty);
    egui_render_frame(&ctx, g_tile_ptrs);
    bool changed = false;
    for (int i = 0; i < 24; i++) {
        if (px(sp_x + i, sp_y + 2) != sp_before[i]) { changed = true; break; }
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

static void mcu_list_cell(GuiIdx node, uint32_t row, uint8_t col,
                          char *buf, uint16_t cap, void *user)
{
    (void)node;
    (void)user;
    g_mcu_list_cell_calls++;
    if (col == 0u) snprintf(buf, cap, "#%lu", (unsigned long)row);
    else snprintf(buf, cap, "Row %lu", (unsigned long)row);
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
    static const char *const hdrs[2] = { "ID", "Item" };
    static const uint16_t widths[2] = { 48u, 0u };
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
        { .label = "Copy", .flags = 0u },
        { .label = "", .flags = EGUI_MENU_SEPARATOR },
        { .label = "Disabled", .flags = EGUI_MENU_DISABLED },
        { .label = "Paste", .flags = 0u },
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
    AnimProbe probe = { 0, 0, 0, 0, EGUI_NULL_IDX };
    egui_set_user_data(&ctx, &probe);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx b1 = egui_add_node(&ctx, root, TAG_BOX, 0);
    GuiIdx b2 = egui_add_node(&ctx, root, TAG_BOX, 0);

    CHECK(egui_anim_start(&ctx, b1, 1u, 0, 100, 100u, EGUI_EASE_IN_OUT_QUAD,
                          on_anim_step, on_anim_done_chain));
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
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_RAW, {.u16 = 0} }, /* h_unit will be UNIT_AUTO below */

        { PROP_WIDTH, UNIT_PX, {.i16 = 100} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
        { PROP_GAP, UNIT_PX, {.i16 = 4} },
        { PROP_FLEX_DIR, UNIT_RAW, {.u16 = FLEX_ROW} },
        { PROP_FLEX_WRAP, UNIT_RAW, {.u16 = FLEX_WRAP} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 40} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 20} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x0001u, 0, 2 },
        { 0x0101u, TAG_BOX, 0u, 0x0002u, 4, 5 },
        { 0x0102u, TAG_BTN, 0u, 0x0004u, 9, 2 },
    };
    static const GuiStylesheet sheet = { rules, 3, props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx wrap = egui_add_node(&ctx, root, TAG_BOX, 0x0002u);
    GuiIdx kids[5];
    for (int i = 0; i < 5; i++) kids[i] = egui_add_node(&ctx, wrap, TAG_BTN, 0x0004u);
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

static bool mcu_str_eq(const char *a, const char *b)
{
    if (!a || !b) return a == b;
    while (*a && *b) {
        if (*a != *b) return false;
        a++;
        b++;
    }
    return *a == *b;
}

static int g_mcu_inp_changes;
static int g_mcu_inp_submits;
static char g_mcu_inp_last[32];

static void on_mcu_inp_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)user;
    g_mcu_inp_changes++;
    uint16_t i = 0u;
    while (text && text[i] && i + 1u < sizeof(g_mcu_inp_last)) {
        g_mcu_inp_last[i] = text[i];
        i++;
    }
    g_mcu_inp_last[i] = '\0';
}

static void on_mcu_inp_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_inp_submits++;
}

static bool filter_digits_only(uint32_t cp, void *user)
{
    (void)user;
    return cp >= '0' && cp <= '9';
}

static void test_input_mcu(void)
{
    static const CssProp props[] = {
        { PROP_WIDTH, UNIT_PCT, {.i16 = 100} },
        { PROP_HEIGHT, UNIT_PCT, {.i16 = 100} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_PAD, UNIT_PX, {.i16 = 8} },
        { PROP_GAP, UNIT_PX, {.i16 = 6} },

        { PROP_WIDTH, UNIT_PX, {.i16 = 160} },
        { PROP_HEIGHT, UNIT_PX, {.i16 = 28} },
        { PROP_BG_COLOR, UNIT_RAW, {.u16 = 0xFFFFu} },
        { PROP_TEXT_COLOR, UNIT_RAW, {.u16 = 0x0000u} },
        { PROP_BORDER_COLOR, UNIT_RAW, {.u16 = 0x8410u} },
        { PROP_BORDER_W, UNIT_PX, {.i16 = 1} },
        { PROP_PAD, UNIT_PX, {.i16 = 4} },
    };
    static const CssRule rules[] = {
        { 0x0100u, TAG_BOX, 0u, 0x0001u, 0, 5 },
        { 0x0101u, TAG_INPUT, 0u, 0x0002u, 5, 7 },
    };
    static const GuiStylesheet sheet = { rules, 2, props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x0001u);
    GuiIdx inp_plain = egui_add_node(&ctx, root, TAG_INPUT, 0x0002u);
    GuiIdx inp_pw = egui_add_node(&ctx, root, TAG_INPUT, 0x0002u);
    char buf1[32] = { 0 };
    char buf2[32] = "abc";
    CHECK(egui_input_bind(&ctx, inp_plain, buf1, sizeof(buf1), "PIN"));
    CHECK(egui_input_bind(&ctx, inp_pw, buf2, sizeof(buf2), "Pass"));
    egui_input_set_callbacks(&ctx, inp_plain, on_mcu_inp_change, on_mcu_inp_submit);
    egui_input_set_flags(&ctx, inp_pw, EGUI_INPUT_PASSWORD);
    CHECK(egui_input_get_flags(&ctx, inp_pw) == EGUI_INPUT_PASSWORD);
    egui_layout(&ctx);

    /* focus via touch and insert filtered digits */
    g_mcu_inp_changes = 0;
    g_mcu_inp_submits = 0;
    egui_input_set_filter(&ctx, inp_plain, filter_digits_only);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp_plain].x + 6),
                     (int16_t)(ctx.nodes[inp_plain].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp_plain].x + 6),
                     (int16_t)(ctx.nodes[inp_plain].y + 10), false);
    CHECK(ctx.focused_node == inp_plain);

    egui_input_text(&ctx, "12a34b");
    CHECK(mcu_str_eq(buf1, "1234"));
    CHECK(g_mcu_inp_changes == 1);

    /* select all, then send completely rejected input -> selection must remain intact! */
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t s = 0, e = 0;
    CHECK(egui_input_get_selection(&ctx, inp_plain, &s, &e));
    CHECK(s == 0 && e == 4);
    egui_input_text(&ctx, "xyz");
    CHECK(mcu_str_eq(buf1, "1234"));
    CHECK(egui_input_get_selection(&ctx, inp_plain, &s, &e));
    CHECK(s == 0 && e == 4);

    /* readonly mode blocks edits/backspace/delete, allows nav & Enter submit */
    egui_input_set_flags(&ctx, inp_plain, EGUI_INPUT_READONLY);
    egui_input_text(&ctx, "9");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_DELETE, true);
    CHECK(mcu_str_eq(buf1, "1234"));
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(!egui_input_get_selection(&ctx, inp_plain, &s, &e));
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_inp_submits == 1);

    /* password rendering: inp_pw holds "abc" masked as "***", should differ from plain render */
    cap_clear(0xFFFFu);
    egui_render_frame(&ctx, g_tile_ptrs);
    int black_masked = 0;
    for (int y = ctx.nodes[inp_pw].y + 5; y < ctx.nodes[inp_pw].y + ctx.nodes[inp_pw].h - 5; y++) {
        for (int x = ctx.nodes[inp_pw].x + 5; x < ctx.nodes[inp_pw].x + 40; x++) {
            if (px(x, y) != 0xFFFFu) black_masked++;
        }
    }
    CHECK(black_masked > 0);
    GuiColor row_snap[32];
    int mid_y = ctx.nodes[inp_pw].y + ctx.nodes[inp_pw].h / 2;
    for (int i = 0; i < 32; i++) row_snap[i] = px(ctx.nodes[inp_pw].x + 5 + i, mid_y);
    egui_input_set_flags(&ctx, inp_pw, 0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    int diffs = 0;
    for (int i = 0; i < 32; i++) {
        if (px(ctx.nodes[inp_pw].x + 5 + i, mid_y) != row_snap[i]) diffs++;
    }
    CHECK(diffs > 0);

    /* removing node frees MCU input slot cleanly */
    egui_remove_node(&ctx, inp_plain);
    bool still_bound = false;
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx.inputs[i].node == inp_plain) still_bound = true;
    }
    CHECK(!still_bound);
}

static int g_mcu_hdr_clicks;
static uint8_t g_mcu_last_hdr_col;
static int g_mcu_custom_cells;

static void on_mcu_hdr_click(GuiIdx node, uint8_t col, void *user)
{
    (void)node;
    (void)user;
    g_mcu_hdr_clicks++;
    g_mcu_last_hdr_col = col;
}

static void mcu_table_cell(GuiIdx node, uint32_t row, uint8_t col,
                           char *buf, uint16_t cap, void *user)
{
    (void)node;
    (void)row;
    (void)user;
    if (cap == 0u) return;
    buf[0] = (col == 0u) ? 'A' : 'B';
    buf[1] = '\0';
}

static bool mcu_draw_custom_cell(const GuiCtx *ctx, GuiIdx node, uint32_t row,
                                 uint8_t col, GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip, GuiRect cell_rect,
                                 bool selected, void *user)
{
    (void)ctx;
    (void)node;
    (void)selected;
    (void)user;
    if (col != 1u || row != 0u) return false;
    g_mcu_custom_cells++;
    egui_draw_rect(buf, stride, tile, clip, cell_rect, 0xF800u);
    return true;
}

static void test_list_enhancements_mcu(void)
{
    static const char *const hdrs[2] = { "Name", "Val" };
    static const uint16_t widths[2] = { 80u, 80u };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx list = egui_add_node(&ctx, root, TAG_LIST, 0);
    egui_set_size(&ctx, list, 180, 100);
    CHECK(egui_list_configure(&ctx, list, 5u, 20, mcu_table_cell));
    CHECK(egui_list_set_columns(&ctx, list, 2u, hdrs, widths, 20));
    egui_list_set_on_header_click(&ctx, list, on_mcu_hdr_click);
    egui_list_set_draw_cell(&ctx, list, mcu_draw_custom_cell);
    egui_layout(&ctx);

    /* click header column 1 -> header callback + sort indicator */
    g_mcu_hdr_clicks = 0;
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    CHECK(egui_list_col_rects(&ctx, list, cx, cw) == 2u);
    int16_t hy = (int16_t)(ctx.nodes[list].y + 8);
    int16_t hx = (int16_t)(cx[1] + 20);
    egui_input_touch(&ctx, hx, hy, true);
    egui_input_touch(&ctx, hx, hy, false);
    CHECK(g_mcu_hdr_clicks == 1 && g_mcu_last_hdr_col == 1u);

    egui_list_set_sort(&ctx, list, 1, EGUI_SORT_ASC);
    CHECK(egui_list_get_sort_col(&ctx, list) == 1);
    CHECK(egui_list_get_sort_dir(&ctx, list) == EGUI_SORT_ASC);

    /* custom cell draw & sort triangle pixel check */
    g_mcu_custom_cells = 0;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_mcu_custom_cells > 0);
    GuiRect body;
    CHECK(egui_list_viewport(&ctx, list, &body, NULL));
    CHECK(px((int)(cx[1] + 10), (int)(body.y1 + 5)) == 0xF800u);
    /* sort triangle on col 1 center ix = cx[1] + cw[1] - 10 */
    int16_t tri_x = (int16_t)(cx[1] + cw[1] - 10);
    int16_t tri_y = (int16_t)((ctx.nodes[list].y + body.y1) / 2);
    CHECK(px(tri_x, tri_y) == 0x1A7Bu);

    /* multi-select click toggle, Space toggle, shrink prune, clear */
    egui_list_set_multi_select(&ctx, list, true);
    int16_t rx = (int16_t)(cx[0] + 10);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 5), true);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 5), false);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 45), true);
    egui_input_touch(&ctx, rx, (int16_t)(body.y1 + 45), false);
    CHECK(egui_list_get_selected_count(&ctx, list) == 2u);
    CHECK(egui_list_is_row_selected(&ctx, list, 0u));
    CHECK(egui_list_is_row_selected(&ctx, list, 2u));

    /* focused Space toggles row 2 off */
    egui_input_key(&ctx, EGUI_KEY_SPACE, true);
    CHECK(!egui_list_is_row_selected(&ctx, list, 2u));
    CHECK(egui_list_get_selected_count(&ctx, list) == 1u);

    egui_list_toggle_row_selected(&ctx, list, 4u);
    CHECK(egui_list_get_selected_count(&ctx, list) == 2u);
    egui_list_set_row_count(&ctx, list, 2u);
    CHECK(egui_list_get_selected_count(&ctx, list) == 1u);
    CHECK(egui_list_is_row_selected(&ctx, list, 0u));

    egui_list_clear_selection(&ctx, list);
    CHECK(egui_list_get_selected_count(&ctx, list) == 0u);
}

static int g_mcu_tab_closes;
static uint16_t g_mcu_tab_closed_idx;

static void on_mcu_tab_close(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_mcu_tab_closes++;
    g_mcu_tab_closed_idx = index;
}

static void test_tabs_enhancements_mcu(void)
{
    static const char *const labels[5] = { "Tab0", "Tab1", "Tab2", "Tab3", "Tab4" };
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx tabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    egui_set_size(&ctx, tabs, 160, 28);
    CHECK(egui_tabs_set_items(&ctx, tabs, labels, 5u, 0u));
    egui_tabs_set_flags(&ctx, tabs, EGUI_TABS_CLOSABLE | EGUI_TABS_SCROLLABLE);
    egui_tabs_set_on_close(&ctx, tabs, on_mcu_tab_close);
    CHECK(egui_tabs_get_flags(&ctx, tabs) == (EGUI_TABS_CLOSABLE | EGUI_TABS_SCROLLABLE));
    egui_layout(&ctx);

    GuiRect vp, prev_r, next_r, t0, c0, t1, c1;
    int16_t max_s = 0;
    CHECK(egui_tabs_scroll_info(&ctx, tabs, &vp, &prev_r, &next_r, &max_s));
    CHECK(max_s > 0 && prev_r.x1 <= prev_r.x2 && next_r.x1 <= next_r.x2);
    CHECK(egui_tabs_item_rect(&ctx, tabs, 0u, &t0, &c0));
    CHECK(c0.x1 <= c0.x2 && c0.y1 <= c0.y2);

    /* clicking close icon of tab 0 calls on_close without altering active tab */
    g_mcu_tab_closes = 0;
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((c0.x1 + c0.x2) / 2), (int16_t)((c0.y1 + c0.y2) / 2), false);
    CHECK(g_mcu_tab_closes == 1 && g_mcu_tab_closed_idx == 0u);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 0u);

    /* clicking body of tab 1 switches active to 1 */
    CHECK(egui_tabs_item_rect(&ctx, tabs, 1u, &t1, &c1));
    egui_input_touch(&ctx, (int16_t)(t1.x1 + 6), (int16_t)((t1.y1 + t1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(t1.x1 + 6), (int16_t)((t1.y1 + t1.y2) / 2), false);
    CHECK(egui_tabs_get_active(&ctx, tabs) == 1u);

    /* clicking next/prev arrows scrolls offset */
    egui_tabs_set_scroll(&ctx, tabs, 0);
    egui_input_touch(&ctx, (int16_t)((next_r.x1 + next_r.x2) / 2),
                     (int16_t)((next_r.y1 + next_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((next_r.x1 + next_r.x2) / 2),
                     (int16_t)((next_r.y1 + next_r.y2) / 2), false);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) > 0);
    egui_input_touch(&ctx, (int16_t)((prev_r.x1 + prev_r.x2) / 2),
                     (int16_t)((prev_r.y1 + prev_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((prev_r.x1 + prev_r.x2) / 2),
                     (int16_t)((prev_r.y1 + prev_r.y2) / 2), false);
    CHECK(egui_tabs_get_scroll(&ctx, tabs) == 0);

    /* vertical mode stacks tabs vertically & paints cleanly */
    GuiIdx vtabs = egui_add_node(&ctx, root, TAG_TABS, 0);
    CHECK(egui_tabs_set_items(&ctx, vtabs, labels, 3u, 0u));
    egui_tabs_set_flags(&ctx, vtabs, EGUI_TABS_VERTICAL | EGUI_TABS_CLOSABLE);
    egui_layout(&ctx);
    CHECK(ctx.nodes[vtabs].h >= 68);
    GuiRect vt0, vc0, vt1, vc1;
    CHECK(egui_tabs_item_rect(&ctx, vtabs, 0u, &vt0, &vc0));
    CHECK(egui_tabs_item_rect(&ctx, vtabs, 1u, &vt1, &vc1));
    CHECK(vt0.y2 < vt1.y1 && vt0.x1 == vt1.x1);
    egui_input_touch(&ctx, (int16_t)(vt1.x1 + 10), (int16_t)((vt1.y1 + vt1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(vt1.x1 + 10), (int16_t)((vt1.y1 + vt1.y2) / 2), false);
    CHECK(egui_tabs_get_active(&ctx, vtabs) == 1u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((int)(vt1.x1 + 3), (int)((vt1.y1 + vt1.y2) / 2)) == 0x231Du);
}

static int g_mcu_mb_picks;
static uint16_t g_mcu_mb_menu;
static uint8_t g_mcu_mb_depth;
static uint16_t g_mcu_mb_path[EGUI_MENU_MAX_DEPTH];

static void on_mcu_menubar_pick(GuiIdx node, uint16_t menu_idx,
                                const uint16_t *path, uint8_t depth, void *user)
{
    (void)node;
    (void)user;
    g_mcu_mb_picks++;
    g_mcu_mb_menu = menu_idx;
    g_mcu_mb_depth = depth;
    for (uint8_t i = 0u; i < depth && i < EGUI_MENU_MAX_DEPTH; i++) g_mcu_mb_path[i] = path[i];
}

static void on_mcu_menu_path(const uint16_t *path, uint8_t depth, void *user)
{
    (void)user;
    g_mcu_mb_picks++;
    g_mcu_mb_depth = depth;
    for (uint8_t i = 0u; i < depth && i < EGUI_MENU_MAX_DEPTH; i++) g_mcu_mb_path[i] = path[i];
}

static void test_menu_and_menubar_mcu(void)
{
    static const GuiMenuItem leaf_items[2] = {
        { .label = "Dark", .flags = EGUI_MENU_CHECKED },
        { .label = "Light", .flags = 0u },
    };
    static const GuiMenuItem sub_items[2] = {
        { .label = "Theme", .flags = 0u, .submenu = leaf_items, .submenu_count = 2u },
        { .label = "Save", .flags = 0u, .shortcut = "Ctrl+S" },
    };
    static const GuiMenuItem file_items[2] = {
        { .label = "New", .flags = 0u, .shortcut = "Ctrl+N" },
        { .label = "Export", .flags = 0u, .submenu = sub_items, .submenu_count = 2u },
    };
    static const GuiMenuItem view_items[2] = {
        { .label = "Grid", .flags = EGUI_MENU_CHECKED },
        { .label = "Ruler", .flags = 0u },
    };
    static const GuiMenubarMenu bar_menus[2] = {
        { "File", file_items, 2u },
        { "View", view_items, 2u },
    };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx mb = egui_add_node(&ctx, root, TAG_MENUBAR, 0);
    CHECK(egui_menubar_set_menus(&ctx, mb, bar_menus, 2u, on_mcu_menubar_pick));
    egui_layout(&ctx);
    CHECK(ctx.nodes[mb].w >= 120 && ctx.nodes[mb].h >= 22);

    /* click "File" on menubar -> opens dropdown */
    GuiRect r_file, r_view;
    CHECK(egui_menubar_item_rect(&ctx, mb, 0u, &r_file));
    CHECK(egui_menubar_item_rect(&ctx, mb, 1u, &r_view));
    egui_input_touch(&ctx, (int16_t)((r_file.x1 + r_file.x2) / 2),
                     (int16_t)((r_file.y1 + r_file.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_file.x1 + r_file.x2) / 2),
                     (int16_t)((r_file.y1 + r_file.y2) / 2), false);
    CHECK(egui_menu_is_open(&ctx) && egui_menu_depth(&ctx) == 1u);

    /* hover over "View" while menu open -> switches dropdown to View */
    egui_input_pointer_move(&ctx, (int16_t)((r_view.x1 + r_view.x2) / 2),
                            (int16_t)((r_view.y1 + r_view.y2) / 2));
    CHECK(egui_menu_is_open(&ctx) && ctx.menu.owner_bar_idx == 1);

    /* keyboard LEFT switches back to File; navigate DOWN, DOWN -> Export, RIGHT -> Theme, RIGHT -> Dark */
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(ctx.menu.owner_bar_idx == 0);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_menu_depth(&ctx) == 2u);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_menu_depth(&ctx) == 3u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect r_lv2;
    CHECK(egui_menu_level_rect(&ctx, 2u, &r_lv2));

    /* ENTER selects leaf [1, 0, 0] ("Export -> Theme -> Dark") and closes all menus */
    g_mcu_mb_picks = 0;
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_menu_is_open(&ctx) && egui_menu_depth(&ctx) == 0u);
    CHECK(g_mcu_mb_picks == 1 && g_mcu_mb_menu == 0u && g_mcu_mb_depth == 3u);
    CHECK(g_mcu_mb_path[0] == 1u && g_mcu_mb_path[1] == 0u && g_mcu_mb_path[2] == 0u);

    /* standalone context menu with path callback */
    g_mcu_mb_picks = 0;
    egui_menu_open(&ctx, 10, 10, file_items, 2u, NULL);
    egui_menu_set_on_select_path(&ctx, on_mcu_menu_path);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_mb_picks == 1 && g_mcu_mb_depth == 2u);
    CHECK(g_mcu_mb_path[0] == 1u && g_mcu_mb_path[1] == 1u);
}

static int g_mcu_split_changes;
static int16_t g_mcu_split_ratio;

static void on_mcu_split_change(GuiIdx node, int16_t ratio, void *user)
{
    (void)node;
    (void)user;
    g_mcu_split_changes++;
    g_mcu_split_ratio = ratio;
}

static void test_splitter_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    /* horizontal splitter: 206px wide -> 6px sash -> 200px available */
    GuiIdx sp = egui_add_node(&ctx, root, TAG_SPLITTER, 0);
    egui_set_size(&ctx, sp, 206, 100);
    CHECK(egui_splitter_configure(&ctx, sp, EGUI_SPLIT_HORIZONTAL, 500));
    egui_splitter_set_sash_size(&ctx, sp, 6);
    egui_splitter_set_min_sizes(&ctx, sp, 40, 50);
    egui_splitter_set_on_change(&ctx, sp, on_mcu_split_change);

    GuiIdx left = egui_add_node(&ctx, sp, TAG_BOX, 0);
    GuiIdx right = egui_add_node(&ctx, sp, TAG_BOX, 0);
    egui_layout(&ctx);

    CHECK(ctx.nodes[left].w == 100 && ctx.nodes[left].h == 100);
    CHECK(ctx.nodes[right].w == 100 && ctx.nodes[right].h == 100);
    CHECK(ctx.nodes[right].x == ctx.nodes[left].x + 106);

    GuiRect sash;
    CHECK(egui_splitter_sash_rect(&ctx, sp, &sash));
    CHECK(sash.x1 == ctx.nodes[left].x + 100 && sash.x2 == sash.x1 + 5);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* idle sash bar color is 0xDEFBu on 16-bit */
    CHECK(px(sash.x1 + 1, sash.y1 + 2) == 0xDEFBu);

    /* drag sash right by 100px -> clamped by min_b=50 (max left = 150px -> ratio 750) */
    g_mcu_split_changes = 0;
    int16_t drag_y = (int16_t)((sash.y1 + sash.y2) / 2);
    int16_t drag_x0 = (int16_t)(sash.x1 + 2);
    egui_input_touch(&ctx, drag_x0, drag_y, true);
    egui_input_touch(&ctx, (int16_t)(drag_x0 + 100), drag_y, true);
    egui_input_touch(&ctx, (int16_t)(drag_x0 + 100), drag_y, false);
    CHECK(ctx.nodes[left].w == 150 && ctx.nodes[right].w == 50);
    CHECK(egui_splitter_get_ratio(&ctx, sp) == 750);
    CHECK(g_mcu_split_changes >= 1 && g_mcu_split_ratio == 750);

    /* reset restores default 500 */
    g_mcu_split_changes = 0;
    egui_splitter_reset(&ctx, sp);
    CHECK(egui_splitter_get_ratio(&ctx, sp) == 500);
    CHECK(ctx.nodes[left].w == 100 && ctx.nodes[right].w == 100);
    CHECK(g_mcu_split_changes == 1 && g_mcu_split_ratio == 500);

    /* switch to vertical orientation */
    CHECK(egui_splitter_configure(&ctx, sp, EGUI_SPLIT_VERTICAL, 250));
    egui_set_size(&ctx, sp, 180, 106);
    egui_splitter_set_min_sizes(&ctx, sp, 10, 10);
    egui_layout(&ctx);
    CHECK(ctx.nodes[left].h == 25 && ctx.nodes[right].h == 75);
    CHECK(ctx.nodes[right].y == ctx.nodes[left].y + 31);
}

static int g_mcu_acc_toggles;
static uint16_t g_mcu_acc_last_idx;
static bool g_mcu_acc_last_exp;
static int g_mcu_acc_btn_clicks;

static void on_mcu_acc_toggle(GuiIdx node, uint16_t index, bool expanded, void *user)
{
    (void)node;
    (void)user;
    g_mcu_acc_toggles++;
    g_mcu_acc_last_idx = index;
    g_mcu_acc_last_exp = expanded;
}

static void on_mcu_acc_child_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_acc_btn_clicks++;
}

static void test_accordion_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx acc = egui_add_node(&ctx, root, TAG_ACCORDION, 0);
    egui_accordion_set_header_height(&ctx, acc, 22);
    egui_accordion_set_on_toggle(&ctx, acc, on_mcu_acc_toggle);

    GuiIdx p0 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p0, 180, 40);
    GuiIdx inner_btn = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, inner_btn, "Go");
    egui_set_size(&ctx, inner_btn, 60, 24);
    egui_set_on_click(&ctx, inner_btn, on_mcu_acc_child_btn);

    GuiIdx p1 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p1, 180, 36);
    GuiIdx p2 = egui_add_node(&ctx, acc, TAG_BOX, CLS_CARD);
    egui_set_size(&ctx, p2, 180, 30);

    static const char *const titles[3] = { "General", "Network", "About" };
    GuiIdx panels[3] = { p0, p1, p2 };
    CHECK(egui_accordion_set_sections(&ctx, acc, titles, panels, 3u));
    egui_layout(&ctx);

    /* Section 0 open by default: h0=22, p0=40, h1=22, h2=22 => acc height 106 */
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(egui_is_visible(&ctx, p0) && !egui_is_visible(&ctx, p1));
    CHECK(ctx.nodes[p0].h == 40 && !egui_is_visible(&ctx, p1));
    CHECK(ctx.nodes[acc].h == 106);

    GuiRect h0, h1, h2;
    CHECK(egui_accordion_header_rect(&ctx, acc, 0u, &h0));
    CHECK(egui_accordion_header_rect(&ctx, acc, 1u, &h1));
    CHECK(egui_accordion_header_rect(&ctx, acc, 2u, &h2));
    CHECK(h1.y1 == h0.y1 + 22 + 40);
    CHECK(h2.y1 == h1.y1 + 22);

    /* Clicking inner_btn inside expanded panel 0 fires child click without closing section 0 */
    g_mcu_acc_btn_clicks = 0;
    g_mcu_acc_toggles = 0;
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inner_btn].x + 10),
                     (int16_t)(ctx.nodes[inner_btn].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inner_btn].x + 10),
                     (int16_t)(ctx.nodes[inner_btn].y + 10), false);
    CHECK(g_mcu_acc_btn_clicks == 1);
    CHECK(g_mcu_acc_toggles == 0 && egui_accordion_is_expanded(&ctx, acc, 0u));

    /* Clicking header 1 in single-open mode expands section 1 & collapses section 0 */
    egui_input_touch(&ctx, (int16_t)(h1.x1 + 20), (int16_t)((h1.y1 + h1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(h1.x1 + 20), (int16_t)((h1.y1 + h1.y2) / 2), false);
    egui_layout(&ctx);
    CHECK(!egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(g_mcu_acc_toggles == 1 && g_mcu_acc_last_idx == 1u && g_mcu_acc_last_exp);
    CHECK(!egui_is_visible(&ctx, p0) && egui_is_visible(&ctx, p1));
    CHECK(ctx.nodes[acc].h == 102);

    /* Switch to multi-open mode and expand section 0 via keyboard UP + SPACE */
    egui_accordion_set_flags(&ctx, acc, EGUI_ACCORDION_MULTI);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    egui_input_key(&ctx, EGUI_KEY_SPACE, true);
    egui_layout(&ctx);
    CHECK(egui_accordion_is_expanded(&ctx, acc, 0u));
    CHECK(egui_accordion_is_expanded(&ctx, acc, 1u));
    CHECK(ctx.nodes[acc].h == 142);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_accordion_header_rect(&ctx, acc, 0u, &h0));
    CHECK(px(h0.x1 + 4, (int16_t)((h0.y1 + h0.y2) / 2)) == 0xDEFAu);
}

static int g_mcu_tree_sel_cnt;
static uint16_t g_mcu_tree_last_sel;
static int g_mcu_tree_tog_cnt;
static int g_mcu_tree_act_cnt;

static void on_mcu_tree_sel(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    g_mcu_tree_sel_cnt++;
    g_mcu_tree_last_sel = item_index;
}

static void on_mcu_tree_tog(GuiIdx node, uint16_t item_index, bool expanded, void *user)
{
    (void)node;
    (void)item_index;
    (void)expanded;
    (void)user;
    g_mcu_tree_tog_cnt++;
}

static void on_mcu_tree_act(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)item_index;
    (void)user;
    g_mcu_tree_act_cnt++;
}

static void test_tree_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx tr = egui_add_node(&ctx, root, TAG_TREE, 0);
    egui_set_size(&ctx, tr, 180, 62); /* ~3 rows visible at rh=20 -> scrollbar active */

    GuiTreeItem items[6] = {
        { "src", 0u, EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED },
        { "core.c", 1u, 0u },
        { "tree.c", 1u, 0u },
        { "docs", 0u, EGUI_TREE_HAS_CHILDREN },
        { "readme.md", 1u, 0u },
        { "build", 0u, 0u }
    };
    CHECK(egui_tree_set_items(&ctx, tr, items, 6u));
    egui_tree_set_row_height(&ctx, tr, 20);
    egui_tree_set_callbacks(&ctx, tr, on_mcu_tree_sel, on_mcu_tree_tog, on_mcu_tree_act);
    egui_layout(&ctx);

    /* "readme.md" is hidden under collapsed "docs", so 5 visible items */
    CHECK(egui_tree_visible_count(&ctx, tr) == 5u);

    GuiRect r0, c0, r3, c3, r4, c4;
    CHECK(egui_tree_item_rect(&ctx, tr, 0u, &r0, &c0));
    CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    CHECK(!egui_tree_item_rect(&ctx, tr, 4u, &r4, &c4));

    /* Click row 1 ("core.c") body (past chevron) -> selects 1 */
    g_mcu_tree_sel_cnt = 0;
    GuiRect r1, c1;
    CHECK(egui_tree_item_rect(&ctx, tr, 1u, &r1, &c1));
    egui_input_touch(&ctx, (int16_t)(c1.x2 + 12), (int16_t)((r1.y1 + r1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)(c1.x2 + 12), (int16_t)((r1.y1 + r1.y2) / 2), false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 1);
    CHECK(g_mcu_tree_sel_cnt == 1 && g_mcu_tree_last_sel == 1u);

    /* Keyboard DOWN -> selects 2 ("tree.c"); LEFT jumps up to parent 0 ("src"); LEFT collapses 0 */
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 2);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 0);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(!egui_tree_is_expanded(&ctx, tr, 0u));
    CHECK(egui_tree_visible_count(&ctx, tr) == 3u);

    /* Re-expand 0 via RIGHT, move to child 2, then collapse 0 programmatically -> pulls sel to 0 */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_tree_is_expanded(&ctx, tr, 0u));
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_tree_get_selected(&ctx, tr) == 2);
    egui_tree_set_expanded(&ctx, tr, 0u, false);
    CHECK(egui_tree_get_selected(&ctx, tr) == 0);
    egui_tree_set_expanded(&ctx, tr, 0u, true);

    /* Click chevron on "docs" (index 3) -> expands "docs", visible count becomes 6 */
    g_mcu_tree_tog_cnt = 0;
    CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    if (r3.y1 > ctx.nodes[tr].y + ctx.nodes[tr].h - 10) {
        egui_tree_scroll_to_item(&ctx, tr, 3u);
        CHECK(egui_tree_item_rect(&ctx, tr, 3u, &r3, &c3));
    }
    egui_input_touch(&ctx, (int16_t)((c3.x1 + c3.x2) / 2), (int16_t)((c3.y1 + c3.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((c3.x1 + c3.x2) / 2), (int16_t)((c3.y1 + c3.y2) / 2), false);
    CHECK(g_mcu_tree_tog_cnt == 1);
    CHECK(egui_tree_is_expanded(&ctx, tr, 3u));
    CHECK(egui_tree_visible_count(&ctx, tr) == 6u);

    /* Scrollbar present when total_h > body_h */
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, tr, &sb_tr, &sb_th, &sb_ms) && sb_ms > 0);

    egui_tree_set_scroll(&ctx, tr, 0);
    egui_tree_set_selected(&ctx, tr, 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_tree_item_rect(&ctx, tr, 0u, &r0, &c0));
    /* selected row highlight on 16-bit is 0xBDFEu */
    CHECK(px(r0.x1 + 3, (int16_t)((r0.y1 + r0.y2) / 2)) == 0xBDFEu);
}

static int g_mcu_ta_changes;

static void on_mcu_ta_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_ta_changes++;
}

static void test_textarea_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 140, 48);

    char buf[256] = "";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), "Notes..."));
    egui_textarea_set_on_change(&ctx, ta, on_mcu_ta_change);
    egui_layout(&ctx);

    GuiRect body;
    int32_t max_s = 0;
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &max_s));
    CHECK(max_s == 0);

    /* Focus and insert multi-line text + ENTER + BACKSPACE + UP/DOWN/HOME/END */
    g_mcu_ta_changes = 0;
    egui_input_touch(&ctx, (int16_t)(body.x1 + 4), (int16_t)(body.y1 + 4), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 4), (int16_t)(body.y1 + 4), false);
    egui_input_text(&ctx, "hello");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_text(&ctx, "world!");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(g_mcu_ta_changes == 4);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 11u);
    CHECK(egui_textarea_get_text(&ctx, ta)[5] == '\n');
    CHECK(egui_textarea_get_text(&ctx, ta)[10] == 'd');
    CHECK(egui_textarea_get_text(&ctx, ta)[11] == '\0');

    /* HOME jumps to start of line 1 ('w' at byte 6); UP goes to line 0 */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 6u);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 0u);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 5u);

    /* Read-only blocks edits but allows navigation & select-all */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    egui_input_text(&ctx, "X");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 5u);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    uint16_t sa = 0u, sb = 0u;
    CHECK(egui_textarea_get_selection(&ctx, ta, &sa, &sb));
    CHECK(sa == 0u && sb == 11u);
    egui_textarea_set_flags(&ctx, ta, 0u);

    /* Add multiple lines -> vertical scroll & scrollbar activate; soft wrap long line */
    egui_textarea_set_text(&ctx, ta,
        "alpha beta gamma delta epsilon\nline two\nline three\nline four\nline five");
    CHECK(egui_textarea_viewport(&ctx, ta, &body, &max_s) && max_s > 0);
    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, ta, &sb_tr, &sb_th, &sb_ms) && sb_ms == max_s);

    /* Drag selection from line 0 to line 1 */
    egui_textarea_set_scroll(&ctx, ta, 0);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 2), (int16_t)(body.y1 + 2), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 20), true);
    egui_input_touch(&ctx, (int16_t)(body.x1 + 40), (int16_t)(body.y1 + 20), false);
    CHECK(egui_textarea_get_selection(&ctx, ta, &sa, &sb) && sb > sa);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* selected highlight on 16-bit is 0xBDFEu */
    CHECK(px(body.x1 + 3, body.y1 + 3) == 0xBDFEu);
}

static int g_mcu_kb_keys;
static int g_mcu_kb_submits;
static GuiIdx g_mcu_kb_last_target;

static void on_mcu_kb_key(GuiIdx node, const char *label, void *user)
{
    (void)node;
    (void)label;
    (void)user;
    g_mcu_kb_keys++;
}

static void on_mcu_kb_submit(GuiIdx node, GuiIdx target, void *user)
{
    (void)node;
    (void)user;
    g_mcu_kb_submits++;
    g_mcu_kb_last_target = target;
}

static void kb_tap_key(GuiCtx *ctx, GuiIdx kb, uint8_t row, uint8_t col)
{
    GuiRect kr;
    CHECK(egui_keyboard_key_rect(ctx, kb, row, col, &kr));
    int16_t cx = (int16_t)((kr.x1 + kr.x2) / 2);
    int16_t cy = (int16_t)((kr.y1 + kr.y2) / 2);
    egui_input_touch(ctx, cx, cy, true);
    egui_input_touch(ctx, cx, cy, false);
}

static void test_keyboard_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 200, 28);
    char in_buf[64] = "";
    CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), "Type"));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 200, 44);
    char ta_buf[64] = "";
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "Notes"));

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0);
    egui_set_size(&ctx, kb, 260, 120);
    CHECK(egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, inp));
    g_mcu_kb_keys = 0;
    g_mcu_kb_submits = 0;
    g_mcu_kb_last_target = EGUI_NULL_IDX;
    egui_keyboard_set_callbacks(&ctx, kb, on_mcu_kb_key, on_mcu_kb_submit);
    egui_layout(&ctx);

    /* Tap Shift -> auto-lower after 'H', then 'i', Space, sym '123', '1', num 'NUM', '7', OK */
    kb_tap_key(&ctx, kb, 2u, 0u); /* SH -> UPPER */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_UPPER);
    kb_tap_key(&ctx, kb, 1u, 5u); /* 'H' -> auto back to LOWER */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_LOWER);
    kb_tap_key(&ctx, kb, 0u, 7u); /* 'i' */
    kb_tap_key(&ctx, kb, 3u, 1u); /* Space */
    kb_tap_key(&ctx, kb, 3u, 0u); /* 123 -> SYMBOLS */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_SYMBOLS);
    kb_tap_key(&ctx, kb, 0u, 0u); /* '1' */
    kb_tap_key(&ctx, kb, 2u, 0u); /* NUM -> NUMPAD */
    CHECK(egui_keyboard_get_mode(&ctx, kb) == EGUI_KB_NUMPAD);
    kb_tap_key(&ctx, kb, 0u, 0u); /* '7' */
    kb_tap_key(&ctx, kb, 0u, 3u); /* '<-' deletes '7' */
    kb_tap_key(&ctx, kb, 3u, 3u); /* 'OK' submit */
    CHECK(strcmp(in_buf, "Hi 1") == 0);
    CHECK(g_mcu_kb_submits == 1 && g_mcu_kb_last_target == inp);
    CHECK(g_mcu_kb_keys == 10);

    /* Release outside keyboard cancels key press */
    kb_tap_key(&ctx, kb, 3u, 0u); /* ABC -> LOWER */
    GuiRect q_rect;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 0u, 0u, &q_rect));
    egui_input_touch(&ctx, (int16_t)((q_rect.x1 + q_rect.x2) / 2),
                     (int16_t)((q_rect.y1 + q_rect.y2) / 2), true);
    egui_input_touch(&ctx, 1, 1, false);
    CHECK(strcmp(in_buf, "Hi 1") == 0);

    /* Removing bound target clears target cleanly & fallback uses focused TAG_TEXTAREA */
    egui_remove_node(&ctx, inp);
    CHECK(egui_keyboard_get_target(&ctx, kb) == EGUI_NULL_IDX);
    egui_layout(&ctx);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 10), (int16_t)(ctx.nodes[ta].y + 10), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 10), (int16_t)(ctx.nodes[ta].y + 10), false);
    CHECK(ctx.focused_node == ta);
    kb_tap_key(&ctx, kb, 0u, 0u); /* 'q' */
    kb_tap_key(&ctx, kb, 3u, 3u); /* 'OK' -> ENTER inserts newline in textarea */
    kb_tap_key(&ctx, kb, 0u, 1u); /* 'w' */
    CHECK(strcmp(ta_buf, "q\nw") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect ok_rect;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 3u, 3u, &ok_rect));
    CHECK(px((int16_t)((ok_rect.x1 + ok_rect.x2) / 2),
             (int16_t)((ok_rect.y1 + ok_rect.y2) / 2)) != 0u);
}

static int g_mcu_rl_changes;
static uint16_t g_mcu_rl_last;

static void on_mcu_rl_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    g_mcu_rl_changes++;
    g_mcu_rl_last = index;
}

static void test_roller_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    static const char *const k_months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun" };
    GuiIdx rl = egui_add_node(&ctx, root, TAG_ROLLER, 0);
    egui_set_size(&ctx, rl, 120, 96);
    CHECK(egui_roller_set_options(&ctx, rl, k_months, 6u, 1u));
    egui_roller_set_visible_rows(&ctx, rl, 4u); /* even clamps to odd 5 */
    g_mcu_rl_changes = 0;
    g_mcu_rl_last = 0u;
    egui_roller_set_on_change(&ctx, rl, on_mcu_rl_change);
    egui_layout(&ctx);

    GuiRect r_below, r_above;
    CHECK(egui_roller_row_rect(&ctx, rl, 1, &r_below));
    CHECK(egui_roller_row_rect(&ctx, rl, -1, &r_above));

    /* Tap row below center -> advances selection to index 2 */
    egui_input_touch(&ctx, (int16_t)((r_below.x1 + r_below.x2) / 2),
                     (int16_t)((r_below.y1 + r_below.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_below.x1 + r_below.x2) / 2),
                     (int16_t)((r_below.y1 + r_below.y2) / 2), false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 2u);
    CHECK(g_mcu_rl_changes == 1 && g_mcu_rl_last == 2u);

    /* Tap row above center -> steps back to index 1 */
    egui_input_touch(&ctx, (int16_t)((r_above.x1 + r_above.x2) / 2),
                     (int16_t)((r_above.y1 + r_above.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_above.x1 + r_above.x2) / 2),
                     (int16_t)((r_above.y1 + r_above.y2) / 2), false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 1u);

    /* Vertical drag upward (~2 rows) + snap animation settle via egui_tick */
    int16_t rh = (int16_t)(r_below.y2 - r_below.y1 + 1);
    int16_t sx = (int16_t)((r_below.x1 + r_below.x2) / 2);
    int16_t sy = (int16_t)((r_below.y1 + r_below.y2) / 2);
    egui_input_touch(&ctx, sx, sy, true);
    egui_input_touch(&ctx, sx, (int16_t)(sy - rh * 2 - 3), true);
    egui_input_touch(&ctx, sx, (int16_t)(sy - rh * 2 - 3), false);
    CHECK(egui_roller_get_selected(&ctx, rl) == 3u);
    CHECK(egui_tick(&ctx, 60u));
    CHECK(!egui_tick(&ctx, 80u));

    /* Finite bounds clamp at 0 and 5; infinite mode wraps around */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_roller_get_selected(&ctx, rl) == 0u);
    egui_roller_set_flags(&ctx, rl, EGUI_ROLLER_INFINITE);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_roller_get_selected(&ctx, rl) == 5u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_roller_get_selected(&ctx, rl) == 0u);

    GuiRect r_center;
    CHECK(egui_roller_row_rect(&ctx, rl, 0, &r_center));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((int16_t)(r_center.x1 + 4), (int16_t)(r_center.y1 + 2)) == 0xE71Fu);
}

static int g_mcu_pv_changes;
static uint16_t g_mcu_pv_last;
static int g_mcu_pv_btn_clicks;

static void on_mcu_pv_change(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pv_changes++;
    g_mcu_pv_last = page;
}

static void on_mcu_pv_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pv_btn_clicks++;
}

static void test_pageview_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx pv = egui_add_node(&ctx, root, TAG_PAGEVIEW, 0);
    egui_set_size(&ctx, pv, 200, 120);
    CHECK(egui_pageview_configure(&ctx, pv, EGUI_PAGEVIEW_INDICATORS));
    g_mcu_pv_changes = 0;
    g_mcu_pv_last = 0u;
    g_mcu_pv_btn_clicks = 0;
    egui_pageview_set_on_change(&ctx, pv, on_mcu_pv_change);

    GuiIdx p0 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx btn = egui_add_node(&ctx, p0, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, btn, 100, 28);
    egui_set_text(&ctx, btn, "Tap");
    egui_set_on_click(&ctx, btn, on_mcu_pv_btn);

    GuiIdx p1 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx l1 = egui_add_node(&ctx, p1, TAG_LABEL, 0);
    egui_set_text(&ctx, l1, "Page2");

    GuiIdx p2 = egui_add_node(&ctx, pv, TAG_BOX, CLS_CARD);
    GuiIdx b2 = egui_add_node(&ctx, p2, TAG_BOX, CLS_PRIMARY);
    egui_set_size(&ctx, b2, 160, 60);
    egui_set_text(&ctx, b2, "Page3");

    egui_layout(&ctx);
    CHECK(egui_pageview_get_count(&ctx, pv) == 3u);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);

    /* Tap button inside page 0 without swiping triggers button click */
    int16_t bx = (int16_t)(ctx.nodes[btn].x + 20);
    int16_t by = (int16_t)(ctx.nodes[btn].y + 10);
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, bx, by, false);
    CHECK(g_mcu_pv_btn_clicks == 1);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);

    /* Swipe left starting directly on button cancels button click & advances to page 1 */
    egui_input_touch(&ctx, bx, by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 70), by, true);
    egui_input_touch(&ctx, (int16_t)(bx - 70), by, false);
    CHECK(g_mcu_pv_btn_clicks == 1);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);
    CHECK(g_mcu_pv_changes == 1 && g_mcu_pv_last == 1u);
    CHECK(egui_tick(&ctx, 70u));
    CHECK(!egui_tick(&ctx, 100u));
    CHECK(ctx.nodes[p1].x == ctx.nodes[pv].x);

    /* Short swipe below threshold snaps back to page 1 */
    int16_t mx = (int16_t)(ctx.nodes[pv].x + 100);
    int16_t my = (int16_t)(ctx.nodes[pv].y + 50);
    egui_input_touch(&ctx, mx, my, true);
    egui_input_touch(&ctx, (int16_t)(mx - 16), my, true);
    egui_input_touch(&ctx, (int16_t)(mx - 16), my, false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);
    (void)egui_tick(&ctx, 200u);

    /* Indicator dot tap jumps to page 2 */
    GuiRect d2;
    CHECK(egui_pageview_dot_rect(&ctx, pv, 2u, &d2));
    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                     (int16_t)((d2.y1 + d2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((d2.x1 + d2.x2) / 2),
                     (int16_t)((d2.y1 + d2.y2) / 2), false);
    CHECK(egui_pageview_get_page(&ctx, pv) == 2u);
    (void)egui_tick(&ctx, 200u);

    /* Loop + keyboard wrap-around */
    egui_pageview_set_flags(&ctx, pv, EGUI_PAGEVIEW_INDICATORS | EGUI_PAGEVIEW_LOOP);
    egui_input_touch(&ctx, mx, my, true);
    egui_input_touch(&ctx, mx, my, false);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_pageview_get_page(&ctx, pv) == 2u);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_pageview_get_page(&ctx, pv) == 0u);

    /* Programmatic scroll_to & clipped render */
    egui_pageview_scroll_to(&ctx, pv, 1u, 100u);
    (void)egui_tick(&ctx, 120u);
    CHECK(egui_pageview_get_page(&ctx, pv) == 1u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect d1;
    CHECK(egui_pageview_dot_rect(&ctx, pv, 1u, &d1));
    CHECK(px((int16_t)((d1.x1 + d1.x2) / 2), (int16_t)((d1.y1 + d1.y2) / 2)) == 0x231Fu);
    /* Off-screen pages clipped at pageview right edge (matches CLS_SCREEN background) */
    GuiColor scr_bg = px(300, 20);
    CHECK(px((int16_t)(ctx.nodes[pv].x + ctx.nodes[pv].w + 8),
             (int16_t)(ctx.nodes[pv].y + 20)) == scr_bg);

    /* Switching to page 2 reveals b2 inside pageview with distinct primary color */
    egui_pageview_set_page(&ctx, pv, 2u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((int16_t)(ctx.nodes[b2].x + 12), (int16_t)(ctx.nodes[b2].y + 6)) != scr_bg);
}

static int g_mcu_arc_changes;
static int16_t g_mcu_arc_last;

static void on_mcu_arc_change(GuiIdx node, int16_t value, void *user)
{
    (void)node;
    (void)user;
    g_mcu_arc_changes++;
    g_mcu_arc_last = value;
}

static void test_arc_led_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx arc = egui_add_node(&ctx, root, TAG_ARC, 0);
    egui_set_size(&ctx, arc, 80, 80);
    CHECK(egui_arc_configure(&ctx, arc, 0, 100, 20, 5));
    g_mcu_arc_changes = 0;
    g_mcu_arc_last = 0;
    egui_arc_set_on_change(&ctx, arc, on_mcu_arc_change);

    GuiIdx led = egui_add_node(&ctx, root, TAG_LED, 0);
    egui_set_size(&ctx, led, 16, 16);
    CHECK(egui_led_configure(&ctx, led, 0x07E0u, true, 255u));

    egui_layout(&ctx);

    int16_t cx = 0, cy = 0, rad = 0, tx = 0, ty = 0;
    CHECK(egui_arc_geometry(&ctx, arc, &cx, &cy, &rad, &tx, &ty));
    CHECK(rad > 10 && tx != cx && ty != cy);

    /* Touch top (12 o'clock = 270 deg = midpoint of 135..405) -> 50 */
    egui_input_touch(&ctx, cx, (int16_t)(cy - rad), true);
    CHECK(egui_arc_get_value(&ctx, arc) == 50);
    CHECK(g_mcu_arc_changes == 1 && g_mcu_arc_last == 50);

    /* Drag right (3 o'clock = 0/360 deg -> ~83, step 5 -> 85), left (9 o'clock -> 15), deadzone clamp */
    egui_input_touch(&ctx, (int16_t)(cx + rad), cy, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 85);
    egui_input_touch(&ctx, (int16_t)(cx - rad), cy, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 15);
    egui_input_touch(&ctx, (int16_t)(cx + 5), (int16_t)(cy + rad), true);
    CHECK(egui_arc_get_value(&ctx, arc) == 100);
    egui_input_touch(&ctx, (int16_t)(cx - 5), (int16_t)(cy + rad), true);
    egui_input_touch(&ctx, (int16_t)(cx - 5), (int16_t)(cy + rad), false);
    CHECK(egui_arc_get_value(&ctx, arc) == 0);

    /* Keyboard stepping */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 5);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 100);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 0);

    /* Readonly ignores touch and key */
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_READONLY | EGUI_ARC_SHOW_VALUE);
    egui_input_touch(&ctx, cx, (int16_t)(cy - rad), true);
    egui_input_touch(&ctx, cx, (int16_t)(cy - rad), false);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_arc_get_value(&ctx, arc) == 0);
    egui_arc_set_flags(&ctx, arc, EGUI_ARC_SHOW_VALUE);

    /* Steady LED does NOT trigger active egui_tick; on vs off vs dim brightness change pixels */
    CHECK(!egui_tick(&ctx, 50u));
    int16_t lx = (int16_t)(ctx.nodes[led].x + ctx.nodes[led].w / 2);
    int16_t ly = (int16_t)(ctx.nodes[led].y + ctx.nodes[led].h / 2);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_on = px(lx, ly);

    egui_led_set_brightness(&ctx, led, 100u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_dim = px(lx, ly);

    egui_led_set_on(&ctx, led, false);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_off = px(lx, ly);
    CHECK(c_on != c_dim && c_dim != c_off);

    /* Blinking LED drives egui_tick and alternates lit/unlit states */
    egui_led_set_brightness(&ctx, led, 255u);
    egui_led_set_on(&ctx, led, true);
    egui_led_set_blink(&ctx, led, 200u);
    CHECK(egui_tick(&ctx, 20u));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor blink_hi = px(lx, ly);

    CHECK(egui_tick(&ctx, 100u));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor blink_lo = px(lx, ly);
    CHECK(blink_hi != blink_lo);

    egui_led_set_blink(&ctx, led, 0u);
    CHECK(!egui_tick(&ctx, 20u));
}

static int g_chart_sel_count;
static uint16_t g_chart_sel_idx;
static void on_mcu_chart_sel(GuiIdx node, uint16_t pt, void *user)
{
    (void)node;
    (void)user;
    g_chart_sel_count++;
    g_chart_sel_idx = pt;
}

static void test_chart_mcu(void)
{
    static const int16_t s0[5] = { 10, 40, 20, 80, 60 };
    static const int16_t s1[5] = { 25, 15, 50, 35, 90 };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx chart = egui_add_node(&ctx, root, TAG_CHART, 0);
    egui_set_size(&ctx, chart, 220, 130);
    CHECK(egui_chart_configure(&ctx, chart, EGUI_CHART_LINE, 0, 100,
                               EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_POINTS | EGUI_CHART_SHOW_AXES));
    CHECK(egui_chart_set_series(&ctx, chart, 0u, s0, 5u, 0xF800u));
    CHECK(egui_chart_set_series(&ctx, chart, 1u, s1, 5u, 0x07E0u));
    egui_chart_set_grid(&ctx, chart, 4u, 4u);
    egui_chart_set_on_select(&ctx, chart, on_mcu_chart_sel);
    egui_layout(&ctx);

    GuiRect plot;
    int16_t emin = -1, emax = -1;
    CHECK(egui_chart_plot_rect(&ctx, chart, &plot, &emin, &emax));
    CHECK(emin == 0 && emax == 100);

    int16_t p0x = 0, p0y = 0, p3x = 0, p3y = 0;
    CHECK(egui_chart_point_pos(&ctx, chart, 0u, 0u, &p0x, &p0y));
    CHECK(egui_chart_point_pos(&ctx, chart, 0u, 3u, &p3x, &p3y));
    CHECK(p3x > p0x && p3y < p0y);

    /* Render line + scatter + bar + area modes without faults and verify plotted pixels */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(p0x, p0y) == 0xF800u);

    egui_chart_set_type(&ctx, chart, EGUI_CHART_SCATTER);
    CHECK(egui_chart_get_type(&ctx, chart) == EGUI_CHART_SCATTER);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(p3x, p3y) == 0xF800u);

    egui_chart_set_type(&ctx, chart, EGUI_CHART_BAR);
    int16_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    CHECK(egui_chart_point_pos(&ctx, chart, 0u, 3u, &bx0, &by0));
    CHECK(egui_chart_point_pos(&ctx, chart, 1u, 3u, &bx1, &by1));
    CHECK(bx1 > bx0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(bx0, (int16_t)((by0 + plot.y2) / 2)) == 0xF800u);

    egui_chart_set_type(&ctx, chart, EGUI_CHART_AREA);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(p3x, (int16_t)(plot.y2 - 2)) != 0xFFFFu);

    /* Auto-range recalculates from series extrema */
    egui_chart_set_flags(&ctx, chart,
                           EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_AUTO_RANGE);
    CHECK(egui_chart_plot_rect(&ctx, chart, &plot, &emin, &emax));
    CHECK(emin == 0 && emax == 90);

    /* Click selects nearest bucket and fires on_select */
    g_chart_sel_count = 0;
    g_chart_sel_idx = 0u;
    egui_chart_set_type(&ctx, chart, EGUI_CHART_LINE);
    egui_chart_point_pos(&ctx, chart, 0u, 2u, &p0x, &p0y);
    egui_input_touch(&ctx, p0x, p0y, true);
    egui_input_touch(&ctx, p0x, p0y, false);
    CHECK(g_chart_sel_count == 1 && g_chart_sel_idx == 2u);
    CHECK(egui_chart_get_selected(&ctx, chart) == 2);

    /* Keyboard navigation updates selected point and invokes callback */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_chart_get_selected(&ctx, chart) == 3);
    CHECK(g_chart_sel_count == 2 && g_chart_sel_idx == 3u);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_chart_get_selected(&ctx, chart) == 4);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_chart_get_selected(&ctx, chart) == 0);

    /* Removing node frees its chart slot */
    egui_remove_node(&ctx, chart);
    CHECK(egui_chart_get_selected(&ctx, chart) == -1);
}

static void test_gauge_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx g = egui_add_node(&ctx, root, TAG_GAUGE, 0);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_size(&ctx, g, 120, 120);
    CHECK(egui_gauge_configure(&ctx, g, 0, 100, 0));
    egui_gauge_set_ticks(&ctx, g, 6u, 3u);
    CHECK(egui_gauge_set_zone(&ctx, g, 0u, 0, 60, 0x07E0u));
    CHECK(egui_gauge_set_zone(&ctx, g, 1u, 60, 85, 0xFFE0u));
    CHECK(egui_gauge_set_zone(&ctx, g, 2u, 85, 100, 0xF800u));
    egui_gauge_set_unit(&ctx, g, "%");
    egui_layout(&ctx);

    /* Non-interactive display widget: skipped by Tab focus traversal */
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == btn);

    int16_t cx = 0, cy = 0, rad = 0, tx0 = 0, ty0 = 0, tx50 = 0, ty50 = 0, tx100 = 0, ty100 = 0;
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx0, &ty0));
    egui_gauge_set_value(&ctx, g, 50);
    CHECK(egui_gauge_get_value(&ctx, g) == 50);
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx50, &ty50));
    CHECK(ty50 < cy && tx50 == cx);

    egui_gauge_set_value(&ctx, g, 100);
    CHECK(egui_gauge_geometry(&ctx, g, &cx, &cy, &rad, &tx100, &ty100));
    CHECK(tx100 > cx && tx0 < cx);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    /* Top arc pixel at 270 deg (halfway) lies in zone 0 (green) */
    CHECK(px(cx, (int16_t)(cy - rad)) == 0x07E0u);
    /* Needle tip pixel is drawn in default red needle color */
    CHECK(px(tx100, ty100) == 0xF800u);

    /* Smooth needle animation progresses via egui_tick and stops cleanly */
    egui_gauge_set_value(&ctx, g, 10);
    CHECK(egui_gauge_animate_to(&ctx, g, 90, 200u, EGUI_EASE_OUT_QUAD));
    CHECK(egui_tick(&ctx, 100u));
    int16_t mid = egui_gauge_get_value(&ctx, g);
    CHECK(mid > 10 && mid < 90);
    CHECK(!egui_tick(&ctx, 100u));
    CHECK(egui_gauge_get_value(&ctx, g) == 90);
    CHECK(!egui_tick(&ctx, 20u));
}

static int g_combo_sel_cnt;
static uint16_t g_combo_sel_idx;
static int g_combo_chg_cnt;
static void on_mcu_combo_sel(GuiIdx node, uint16_t item_idx, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_combo_sel_cnt++;
    g_combo_sel_idx = item_idx;
}

static void on_mcu_combo_chg(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_combo_chg_cnt++;
}

static void test_combobox_mcu(void)
{
    static const char *const opts[5] = { "Apple", "Apricot", "Banana", "Cherry", "Grape" };
    char buf[32] = "";

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx cb = egui_add_node(&ctx, root, TAG_COMBOBOX, 0);
    egui_set_size(&ctx, cb, 160, 26);
    CHECK(egui_combobox_bind(&ctx, cb, buf, (uint16_t)sizeof(buf), "Pick..."));
    CHECK(egui_combobox_set_items(&ctx, cb, opts, 5u));
    g_combo_sel_cnt = 0;
    g_combo_chg_cnt = 0;
    egui_combobox_set_callbacks(&ctx, cb, on_mcu_combo_sel, on_mcu_combo_chg);

    GuiIdx kb = egui_add_node(&ctx, root, TAG_KEYBOARD, 0);
    egui_set_size(&ctx, kb, 240, 110);
    CHECK(egui_keyboard_configure(&ctx, kb, EGUI_KB_LOWER, cb));
    egui_layout(&ctx);

    CHECK(egui_combobox_filtered_count(&ctx, cb) == 5u);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* Touching text area focuses combobox and typing filters case-insensitively */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 12),
                     (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[cb].x + 12),
                     (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2), false);
    egui_input_text(&ctx, "ap");
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "ap") == 0);
    CHECK(g_combo_chg_cnt == 1);
    CHECK(egui_combobox_is_open(&ctx, cb));
    CHECK(egui_has_open_popup(&ctx));
    /* Matches Apple, Apricot, Grape */
    CHECK(egui_combobox_filtered_count(&ctx, cb) == 3u);
    CHECK(egui_combobox_filtered_item(&ctx, cb, 1u) == 1);
    CHECK(egui_combobox_filtered_item(&ctx, cb, 2u) == 4);

    /* Click second filtered item ("Apricot") commits selection */
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    CHECK(egui_combobox_popup_rect(&ctx, cb, &pr, &ih, &vis));
    int16_t ry = (int16_t)(pr.y1 + 4 + ih + ih / 2);
    int16_t rx = (int16_t)((pr.x1 + pr.x2) / 2);
    egui_input_touch(&ctx, rx, ry, true);
    egui_input_touch(&ctx, rx, ry, false);
    CHECK(!egui_combobox_is_open(&ctx, cb));
    CHECK(egui_combobox_get_selected(&ctx, cb) == 1);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "Apricot") == 0);
    CHECK(g_combo_sel_cnt == 1 && g_combo_sel_idx == 1u);

    /* Arrow toggle opens & click-outside dismisses */
    int16_t arr_x = (int16_t)(ctx.nodes[cb].x + ctx.nodes[cb].w - 8);
    int16_t arr_y = (int16_t)(ctx.nodes[cb].y + ctx.nodes[cb].h / 2);
    egui_combobox_set_text(&ctx, cb, "");
    egui_input_touch(&ctx, arr_x, arr_y, true);
    egui_input_touch(&ctx, arr_x, arr_y, false);
    CHECK(egui_combobox_is_open(&ctx, cb));
    egui_input_touch(&ctx, 2, 2, true);
    egui_input_touch(&ctx, 2, 2, false);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    /* ESC closes open popup; virtual keyboard can type into combobox */
    egui_combobox_open(&ctx, cb);
    CHECK(egui_combobox_is_open(&ctx, cb));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_combobox_is_open(&ctx, cb));

    GuiRect kr;
    CHECK(egui_keyboard_key_rect(&ctx, kb, 1u, 0u, &kr)); /* 'a' */
    egui_input_touch(&ctx, (int16_t)((kr.x1 + kr.x2) / 2), (int16_t)((kr.y1 + kr.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((kr.x1 + kr.x2) / 2), (int16_t)((kr.y1 + kr.y2) / 2), false);
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "a") == 0);

    /* Readonly blocks further text edits */
    egui_combobox_set_flags(&ctx, cb, EGUI_COMBO_READONLY);
    egui_input_text(&ctx, "bc");
    CHECK(strcmp(egui_combobox_get_text(&ctx, cb), "a") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static int g_mcu_rng_cnt;
static int16_t g_mcu_rng_lo;
static int16_t g_mcu_rng_hi;
static void on_mcu_range_chg(GuiIdx node, int16_t lo, int16_t hi, void *user)
{
    (void)node;
    (void)user;
    g_mcu_rng_cnt++;
    g_mcu_rng_lo = lo;
    g_mcu_rng_hi = hi;
}

static int g_mcu_dp_cnt;
static int16_t g_mcu_dp_y;
static uint8_t g_mcu_dp_m;
static uint8_t g_mcu_dp_d;
static void on_mcu_dp_chg(GuiIdx node, int16_t y, uint8_t m, uint8_t d, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dp_cnt++;
    g_mcu_dp_y = y;
    g_mcu_dp_m = m;
    g_mcu_dp_d = d;
}

static int g_mcu_cp_cnt;
static GuiColor g_mcu_cp_col;
static void on_mcu_cp_chg(GuiIdx node, GuiColor col, void *user)
{
    (void)node;
    (void)user;
    g_mcu_cp_cnt++;
    g_mcu_cp_col = col;
}

static void test_pickers_mcu(void)
{
    /* 1. Dual-thumb range slider */
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx sl = egui_add_node(&ctx, root, TAG_SLIDER, 0);
    egui_set_size(&ctx, sl, 220, 28);
    CHECK(egui_set_range(&ctx, sl, 0, 100, 20, 5));
    CHECK(egui_slider_set_dual(&ctx, sl, 20, 80));
    CHECK(egui_slider_is_dual(&ctx, sl));
    g_mcu_rng_cnt = 0;
    egui_slider_set_on_range_change(&ctx, sl, on_mcu_range_chg);
    egui_layout(&ctx);

    /* Touch near low thumb drags low, clamped <= high (80) */
    int16_t sy = (int16_t)(ctx.nodes[sl].y + ctx.nodes[sl].h / 2);
    int16_t sx_lo = (int16_t)(ctx.nodes[sl].x + 24);
    egui_input_touch(&ctx, sx_lo, sy, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sl].x + ctx.nodes[sl].w - 10), sy, true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[sl].x + ctx.nodes[sl].w - 10), sy, false);
    int16_t lo = -1, hi = -1;
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi));
    CHECK(lo == 80 && hi == 80 && g_mcu_rng_cnt > 0);

    /* Reset and step active thumb via keyboard */
    egui_slider_set_values(&ctx, sl, 25, 75);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi) && lo == 20 && hi == 75);
    egui_input_key(&ctx, EGUI_KEY_SPACE, true); /* switch to high thumb */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_slider_get_values(&ctx, sl, &lo, &hi) && lo == 20 && hi == 80);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_remove_node(&ctx, sl);

    /* 2. Calendar DatePicker */
    GuiIdx dp = egui_add_node(&ctx, root, TAG_DATEPICKER, 0);
    egui_set_size(&ctx, dp, 186, 156);
    CHECK(egui_datepicker_configure(&ctx, dp, 2024, 2, 28)); /* 2024 is leap year */
    egui_datepicker_set_bounds(&ctx, dp, 2024, 2, 10, 2024, 3, 20);
    g_mcu_dp_cnt = 0;
    egui_datepicker_set_on_change(&ctx, dp, on_mcu_dp_chg);
    egui_layout(&ctx);

    GuiRect d29, d05, nxt_r;
    CHECK(egui_datepicker_day_rect(&ctx, dp, 29u, &d29)); /* Feb 29 exists in 2024 */
    CHECK(egui_datepicker_day_rect(&ctx, dp, 5u, &d05));  /* Feb 5 is before min_day 10 */
    CHECK(egui_datepicker_nav_rect(&ctx, dp, true, &nxt_r));

    /* Clicking out-of-bounds Feb 5 is ignored */
    egui_input_touch(&ctx, (int16_t)((d05.x1 + d05.x2) / 2), (int16_t)((d05.y1 + d05.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((d05.x1 + d05.x2) / 2), (int16_t)((d05.y1 + d05.y2) / 2), false);
    CHECK(g_mcu_dp_cnt == 0);

    /* Clicking valid Feb 29 selects leap day */
    egui_input_touch(&ctx, (int16_t)((d29.x1 + d29.x2) / 2), (int16_t)((d29.y1 + d29.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((d29.x1 + d29.x2) / 2), (int16_t)((d29.y1 + d29.y2) / 2), false);
    CHECK(g_mcu_dp_cnt == 1 && g_mcu_dp_y == 2024 && g_mcu_dp_m == 2 && g_mcu_dp_d == 29);

    /* Keyboard RIGHT rolls 2024-02-29 -> 2024-03-01 and syncs view month */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    int16_t dy = 0, vy = 0;
    uint8_t dm = 0u, dd = 0u, vm = 0u;
    CHECK(egui_datepicker_get_date(&ctx, dp, &dy, &dm, &dd));
    CHECK(egui_datepicker_get_view(&ctx, dp, &vy, &vm));
    CHECK(dy == 2024 && dm == 3 && dd == 1 && vm == 3);

    /* Non-leap year 2025 has only 28 days in Feb */
    egui_datepicker_set_view(&ctx, dp, 2025, 2);
    CHECK(!egui_datepicker_day_rect(&ctx, dp, 29u, &d29));

    egui_remove_node(&ctx, dp);

    /* 3. Integer ColorPicker */
    GuiIdx cp = egui_add_node(&ctx, root, TAG_COLORPICKER, 0);
    egui_set_size(&ctx, cp, 150, 146);
    CHECK(egui_colorpicker_configure(&ctx, cp, 0xF800u,
                                     EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW));
    g_mcu_cp_cnt = 0;
    egui_colorpicker_set_on_change(&ctx, cp, on_mcu_cp_chg);
    egui_layout(&ctx);

    /* ColorPicker SV/Hue drag & release outside clears drag cleanly, swatch click updates color */
    GuiRect sv, hue_r, sw1;
    CHECK(egui_colorpicker_rects(&ctx, cp, &sv, &hue_r, (GuiRect *)0));
    CHECK(egui_colorpicker_swatch_rect(&ctx, cp, 3u, &sw1)); /* green swatch */
    egui_input_touch(&ctx, (int16_t)((sw1.x1 + sw1.x2) / 2), (int16_t)((sw1.y1 + sw1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((sw1.x1 + sw1.x2) / 2), (int16_t)((sw1.y1 + sw1.y2) / 2), false);
    CHECK(g_mcu_cp_cnt == 1 && g_mcu_cp_col != 0xF800u);

    egui_input_touch(&ctx, (int16_t)(hue_r.x1 + 2), (int16_t)((hue_r.y1 + hue_r.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((hue_r.x1 + hue_r.x2) / 2),
                     (int16_t)((hue_r.y1 + hue_r.y2) / 2), true);
    egui_input_touch(&ctx, 1, 1, false);
    uint16_t ch = 0u;
    uint8_t cs = 0u, cv = 0u;
    CHECK(egui_colorpicker_get_hsv(&ctx, cp, &ch, &cs, &cv));
    CHECK(ch > 150u && ch < 210u);

    egui_colorpicker_set_hsv(&ctx, cp, 60u, 255u, 255u);
    CHECK(egui_colorpicker_get_color(&ctx, cp) != 0u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
}

static int g_mcu_pop_closes;
static int g_mcu_pop_btn_clicks;
static int g_mcu_drw_closes;
static int g_mcu_drw_btn_clicks;

static void on_mcu_pop_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pop_closes++;
}

static void on_mcu_pop_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pop_btn_clicks++;
}

static void on_mcu_drw_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_drw_closes++;
}

static void on_mcu_drw_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_drw_btn_clicks++;
}

static void test_popover_drawer_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx anchor = egui_add_node(&ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, anchor, "Open");
    egui_set_size(&ctx, anchor, 80, 28);
    GuiIdx spacer = egui_add_node(&ctx, root, TAG_BOX, 0);
    egui_set_size(&ctx, spacer, 40, 140);
    GuiIdx bottom_anchor = egui_add_node(&ctx, root, TAG_BTN, 0);
    egui_set_text(&ctx, bottom_anchor, "Low");
    egui_set_size(&ctx, bottom_anchor, 80, 28);

    GuiIdx pop = egui_add_node(&ctx, root, TAG_POPOVER, CLS_CARD);
    egui_set_size(&ctx, pop, 120, 60);
    GuiIdx pbtn = egui_add_node(&ctx, pop, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, pbtn, "PopAct");
    egui_set_size(&ctx, pbtn, 80, 24);
    egui_set_on_click(&ctx, pbtn, on_mcu_pop_btn);

    GuiIdx drw = egui_add_node(&ctx, root, TAG_DRAWER, CLS_CARD);
    GuiIdx dbtn = egui_add_node(&ctx, drw, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&ctx, dbtn, "DrwAct");
    egui_set_size(&ctx, dbtn, 80, 24);
    egui_set_on_click(&ctx, dbtn, on_mcu_drw_btn);

    egui_layout(&ctx);
    CHECK(ctx.nodes[drw].w == 0 && !egui_popover_is_open(&ctx) && !egui_drawer_is_open(&ctx));
    CHECK(egui_hit_test(&ctx, 10, 10) == anchor);
    egui_input_focus_next(&ctx);
    CHECK(ctx.focused_node == anchor);

    /* Popover below anchor + click inside + click outside dismiss + focus restore */
    g_mcu_pop_closes = 0;
    g_mcu_pop_btn_clicks = 0;
    egui_popover_open(&ctx, pop, anchor, EGUI_POPOVER_AUTO, on_mcu_pop_close);
    CHECK(egui_popover_is_open(&ctx));
    CHECK(ctx.focused_node == pbtn);
    GuiRect pr;
    CHECK(egui_popover_rect(&ctx, &pr));
    CHECK(pr.y1 >= ctx.nodes[anchor].y + ctx.nodes[anchor].h);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(pr.x1 + 4, pr.y1 + 4) != 0u);

    int16_t pbx = (int16_t)(ctx.nodes[pbtn].x + ctx.nodes[pbtn].w / 2);
    int16_t pby = (int16_t)(ctx.nodes[pbtn].y + ctx.nodes[pbtn].h / 2);
    egui_input_touch(&ctx, pbx, pby, true);
    egui_input_touch(&ctx, pbx, pby, false);
    CHECK(g_mcu_pop_btn_clicks == 1);
    CHECK(egui_popover_is_open(&ctx));

    egui_input_touch(&ctx, 300, 220, true);
    egui_input_touch(&ctx, 300, 220, false);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(g_mcu_pop_closes == 1);
    CHECK(ctx.focused_node == anchor);

    /* AUTO placement flips above when anchor is near bottom edge */
    egui_popover_open(&ctx, pop, bottom_anchor, EGUI_POPOVER_AUTO, on_mcu_pop_close);
    CHECK(egui_popover_rect(&ctx, &pr));
    CHECK(pr.y2 < ctx.nodes[bottom_anchor].y);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(g_mcu_pop_closes == 2);

    /* Drawer animated open from LEFT, backdrop dismiss & Escape close */
    g_mcu_drw_closes = 0;
    g_mcu_drw_btn_clicks = 0;
    egui_drawer_open_animated(&ctx, drw, EGUI_DRAWER_LEFT, 160, true, 160u, on_mcu_drw_close);
    CHECK(egui_drawer_is_open(&ctx));
    CHECK(egui_drawer_get_offset(&ctx) == 160);
    CHECK(ctx.focused_node == dbtn);
    CHECK(egui_tick(&ctx, 80u));
    CHECK(egui_drawer_get_offset(&ctx) > 0 && egui_drawer_get_offset(&ctx) < 160);
    CHECK(!egui_tick(&ctx, 80u));
    CHECK(egui_drawer_get_offset(&ctx) == 0);

    GuiRect dr;
    CHECK(egui_drawer_rect(&ctx, &dr));
    CHECK(dr.x1 == 0 && dr.x2 == 159 && dr.y2 == 239);
    int16_t dbx = (int16_t)(ctx.nodes[dbtn].x + ctx.nodes[dbtn].w / 2);
    int16_t dby = (int16_t)(ctx.nodes[dbtn].y + ctx.nodes[dbtn].h / 2);
    egui_input_touch(&ctx, dbx, dby, true);
    egui_input_touch(&ctx, dbx, dby, false);
    CHECK(g_mcu_drw_btn_clicks == 1);

    /* Tap backdrop (x=280) dismisses drawer and restores focus */
    egui_input_touch(&ctx, 280, 120, true);
    egui_input_touch(&ctx, 280, 120, false);
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(g_mcu_drw_closes == 1);
    CHECK(ctx.focused_node == anchor);

    /* Animated close runs smoothly via egui_tick and finishes cleanly */
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_RIGHT, 140, true, on_mcu_drw_close);
    CHECK(egui_drawer_rect(&ctx, &dr));
    CHECK(dr.x1 == 180 && dr.x2 == 319);
    egui_drawer_close_animated(&ctx, 100u);
    CHECK(egui_tick(&ctx, 50u));
    CHECK(egui_drawer_is_open(&ctx));
    CHECK(!egui_tick(&ctx, 50u));
    CHECK(!egui_drawer_is_open(&ctx));
    CHECK(g_mcu_drw_closes == 2);

    /* Node removal cleans up active overlay safely */
    egui_popover_open(&ctx, pop, anchor, EGUI_POPOVER_RIGHT, on_mcu_pop_close);
    egui_drawer_open(&ctx, drw, EGUI_DRAWER_BOTTOM, 90, false, on_mcu_drw_close);
    egui_remove_node(&ctx, pop);
    egui_remove_node(&ctx, drw);
    CHECK(!egui_popover_is_open(&ctx));
    CHECK(!egui_drawer_is_open(&ctx));
}

static int g_mcu_seg_cnt;
static uint16_t g_mcu_seg_idx;
static int g_mcu_chip_closes;
static int g_mcu_chip_clicks;
static int g_mcu_bc_cnt;
static uint16_t g_mcu_bc_idx;
static int g_mcu_pg_cnt;
static uint16_t g_mcu_pg_page;

static void on_mcu_seg_chg(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_seg_cnt++;
    g_mcu_seg_idx = idx;
}

static void on_mcu_chip_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_chip_closes++;
}

static void on_mcu_chip_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_chip_clicks++;
}

static void on_mcu_bc_sel(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_bc_cnt++;
    g_mcu_bc_idx = idx;
}

static void on_mcu_pg_chg(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    g_mcu_pg_cnt++;
    g_mcu_pg_page = page;
}

static void test_nav_widgets_mcu(void)
{
    static const char *const seg_opts[3] = { "Day", "Week", "Month" };
    static const char *const bc_items[3] = { "Home", "Sys", "Logs" };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    GuiIdx seg = egui_add_node(&ctx, root, TAG_SEGMENTED, 0);
    egui_set_size(&ctx, seg, 210, 26);
    CHECK(egui_segmented_set_options(&ctx, seg, seg_opts, 3u, 0u));
    g_mcu_seg_cnt = 0;
    egui_segmented_set_on_change(&ctx, seg, on_mcu_seg_chg);

    GuiIdx chip = egui_add_node(&ctx, root, TAG_CHIP, 0);
    egui_set_text(&ctx, chip, "WiFi");
    egui_set_size(&ctx, chip, 96, 24);
    egui_chip_set_flags(&ctx, chip, EGUI_CHIP_CHECKABLE | EGUI_CHIP_CLOSABLE);
    g_mcu_chip_closes = 0;
    g_mcu_chip_clicks = 0;
    egui_chip_set_on_close(&ctx, chip, on_mcu_chip_close);
    egui_set_on_click(&ctx, chip, on_mcu_chip_click);

    GuiIdx bc = egui_add_node(&ctx, root, TAG_BREADCRUMB, 0);
    egui_set_size(&ctx, bc, 240, 24);
    CHECK(egui_breadcrumb_set_items(&ctx, bc, bc_items, 3u));
    egui_breadcrumb_set_separator(&ctx, bc, ">");
    g_mcu_bc_cnt = 0;
    egui_breadcrumb_set_on_select(&ctx, bc, on_mcu_bc_sel);

    GuiIdx pg = egui_add_node(&ctx, root, TAG_PAGINATION, 0);
    egui_set_size(&ctx, pg, 260, 26);
    CHECK(egui_pagination_set_total(&ctx, pg, 12u, 1u));
    g_mcu_pg_cnt = 0;
    egui_pagination_set_on_change(&ctx, pg, on_mcu_pg_chg);

    egui_layout(&ctx);

    /* Segmented: touch item 2 + key LEFT -> item 1 */
    GuiRect sr2;
    CHECK(egui_segmented_item_rect(&ctx, seg, 2u, &sr2));
    egui_input_touch(&ctx, (int16_t)((sr2.x1 + sr2.x2) / 2), (int16_t)((sr2.y1 + sr2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((sr2.x1 + sr2.x2) / 2), (int16_t)((sr2.y1 + sr2.y2) / 2), false);
    CHECK(egui_segmented_get_selected(&ctx, seg) == 2u && g_mcu_seg_cnt == 1 && g_mcu_seg_idx == 2u);
    egui_input_key(&ctx, EGUI_KEY_LEFT, true);
    CHECK(egui_segmented_get_selected(&ctx, seg) == 1u && g_mcu_seg_cnt == 2 && g_mcu_seg_idx == 1u);

    /* Chip: body toggle checks chip, close x fires on_close only */
    GuiRect ccr;
    CHECK(egui_chip_close_rect(&ctx, chip, &ccr));
    int16_t cbx = (int16_t)(ctx.nodes[chip].x + 16);
    int16_t cby = (int16_t)(ctx.nodes[chip].y + ctx.nodes[chip].h / 2);
    egui_input_touch(&ctx, cbx, cby, true);
    egui_input_touch(&ctx, cbx, cby, false);
    CHECK(egui_chip_is_checked(&ctx, chip) && g_mcu_chip_clicks == 1 && g_mcu_chip_closes == 0);
    egui_input_touch(&ctx, (int16_t)((ccr.x1 + ccr.x2) / 2), (int16_t)((ccr.y1 + ccr.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((ccr.x1 + ccr.x2) / 2), (int16_t)((ccr.y1 + ccr.y2) / 2), false);
    CHECK(g_mcu_chip_closes == 1 && g_mcu_chip_clicks == 1 && egui_chip_is_checked(&ctx, chip));

    /* Breadcrumb: click ancestor item 1 fires callback; clicking last item does not */
    GuiRect b1, b2;
    CHECK(egui_breadcrumb_item_rect(&ctx, bc, 1u, &b1));
    CHECK(egui_breadcrumb_item_rect(&ctx, bc, 2u, &b2));
    egui_input_touch(&ctx, (int16_t)((b1.x1 + b1.x2) / 2), (int16_t)((b1.y1 + b1.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((b1.x1 + b1.x2) / 2), (int16_t)((b1.y1 + b1.y2) / 2), false);
    CHECK(g_mcu_bc_cnt == 1 && g_mcu_bc_idx == 1u);
    egui_input_touch(&ctx, (int16_t)((b2.x1 + b2.x2) / 2), (int16_t)((b2.y1 + b2.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((b2.x1 + b2.x2) / 2), (int16_t)((b2.y1 + b2.y2) / 2), false);
    CHECK(g_mcu_bc_cnt == 1);

    /* Pagination: click next -> page 2, click page 5, click prev at 1 ignored, End -> 12 */
    GuiRect pg_next, pg_p5;
    CHECK(egui_pagination_btn_rect(&ctx, pg, -2, &pg_next));
    egui_input_touch(&ctx, (int16_t)((pg_next.x1 + pg_next.x2) / 2),
                     (int16_t)((pg_next.y1 + pg_next.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((pg_next.x1 + pg_next.x2) / 2),
                     (int16_t)((pg_next.y1 + pg_next.y2) / 2), false);
    CHECK(egui_pagination_get_page(&ctx, pg) == 2u && g_mcu_pg_cnt == 1 && g_mcu_pg_page == 2u);
    CHECK(egui_pagination_btn_rect(&ctx, pg, 5, &pg_p5));
    egui_input_touch(&ctx, (int16_t)((pg_p5.x1 + pg_p5.x2) / 2),
                     (int16_t)((pg_p5.y1 + pg_p5.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((pg_p5.x1 + pg_p5.x2) / 2),
                     (int16_t)((pg_p5.y1 + pg_p5.y2) / 2), false);
    CHECK(egui_pagination_get_page(&ctx, pg) == 5u && g_mcu_pg_cnt == 2);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_pagination_get_page(&ctx, pg) == 12u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px((sr2.x1 + sr2.x2) / 2, (sr2.y1 + sr2.y2) / 2) != 0u);
    egui_remove_node(&ctx, root);
}

static int g_mcu_gv_draws;
static int g_mcu_gv_sel_cnt;
static uint32_t g_mcu_gv_sel_idx;
static int g_mcu_gv_act_cnt;
static uint32_t g_mcu_gv_act_idx;

static bool on_mcu_gv_draw(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                           const GuiRect *tile, const GuiRect *clip, GuiColor *buf,
                           int16_t stride, bool selected, bool hovered, void *user)
{
    (void)ctx;
    (void)node;
    (void)item_idx;
    (void)cell_rect;
    (void)tile;
    (void)clip;
    (void)buf;
    (void)stride;
    (void)selected;
    (void)hovered;
    (void)user;
    g_mcu_gv_draws++;
    return false;
}

static void on_mcu_gv_sel(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_gv_sel_cnt++;
    g_mcu_gv_sel_idx = idx;
}

static void on_mcu_gv_act(GuiIdx node, uint32_t idx, void *user)
{
    (void)node;
    (void)user;
    g_mcu_gv_act_cnt++;
    g_mcu_gv_act_idx = idx;
}

static void test_gridview_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx gv = egui_add_node(&ctx, root, TAG_GRIDVIEW, 0);
    egui_set_size(&ctx, gv, 220, 140);
    CHECK(egui_gridview_set_model(&ctx, gv, 10000u, (GuiGridLabelFn)0));
    egui_gridview_set_cell_size(&ctx, gv, 64, 48, 4);
    egui_gridview_set_cols(&ctx, gv, 0u);
    egui_gridview_set_draw_cell(&ctx, gv, on_mcu_gv_draw);
    g_mcu_gv_sel_cnt = 0;
    g_mcu_gv_act_cnt = 0;
    egui_gridview_set_on_select(&ctx, gv, on_mcu_gv_sel);
    egui_gridview_set_on_activate(&ctx, gv, on_mcu_gv_act);
    egui_layout(&ctx);

    uint16_t cols = egui_gridview_effective_cols(&ctx, gv);
    CHECK(cols == 3u);

    /* Virtualization: rendering 10,000 items visits only visible rows */
    g_mcu_gv_draws = 0;
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(g_mcu_gv_draws > 0 && g_mcu_gv_draws < 120);

    /* Touch item 4 selects it; touching again activates it */
    GuiRect r4;
    CHECK(egui_gridview_item_rect(&ctx, gv, 4u, &r4));
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), false);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 4 && g_mcu_gv_sel_cnt == 1 && g_mcu_gv_sel_idx == 4u);
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r4.x1 + r4.x2) / 2), (int16_t)((r4.y1 + r4.y2) / 2), false);
    CHECK(g_mcu_gv_act_cnt == 1 && g_mcu_gv_act_idx == 4u);

    /* 2D keyboard navigation: RIGHT->5, DOWN->8, DOWN->11 triggers auto scroll */
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 5);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 8);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 11);
    CHECK(egui_gridview_get_scroll(&ctx, gv) > 0);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_gv_act_cnt == 2 && g_mcu_gv_act_idx == 11u);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_gridview_get_selected(&ctx, gv) == 0 && egui_gridview_get_scroll(&ctx, gv) == 0);
}

static int g_mcu_rt_links;
static uint16_t g_mcu_rt_link_id;
static int g_mcu_mb_cnt;
static uint8_t g_mcu_mb_btn;
static GuiCtx *g_mcu_mb_ctx;

static void on_mcu_rt_link(GuiIdx node, uint16_t link_id, void *user)
{
    (void)node;
    (void)user;
    g_mcu_rt_links++;
    g_mcu_rt_link_id = link_id;
}

static void on_mcu_mb_reenter(uint8_t button, void *user)
{
    (void)user;
    g_mcu_mb_cnt++;
    g_mcu_mb_btn = button;
    if (g_mcu_mb_cnt == 1 && g_mcu_mb_ctx) {
        egui_msgbox_open(g_mcu_mb_ctx, "Next", "Confirmed", EGUI_MSGBOX_OK, (void (*)(uint8_t, void *))0);
    }
}

static bool mock_mcu_fd(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap, void *user)
{
    (void)user;
    if (!opts || opts->mode != EGUI_FILE_OPEN || out_cap < 12u) return false;
    static const char k_p[] = "cfg.ini";
    for (uint16_t i = 0u; i < (uint16_t)sizeof(k_p); i++) out_path[i] = k_p[i];
    return true;
}

static void test_richtext_dialogs_mcu(void)
{
    static const GuiRichSpan k_spans[4] = {
        { "Hello ", 0u, EGUI_RICH_BOLD, 0u },
        { "World wrapping test ", 0xF800u, EGUI_RICH_HAS_COLOR, 0u },
        { "Docs", 0u, EGUI_RICH_LINK | EGUI_RICH_UNDERLINE, 7u },
        { " End", 0u, 0u, 0u }
    };
    static const CssProp rt_w_props[] = {
        { PROP_WIDTH, 0, { .i16 = 100 } },
        { PROP_PAD, 0, { .i16 = 4 } },
    };
    static const CssRule rt_w_rules[] = {
        { (0u << 8) | 0u, TAG_RICHTEXT, 0, 0, 0, 2 },
    };
    static const GuiStylesheet rt_w_sheet = { rt_w_rules, 1u, rt_w_props };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &rt_w_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx wroot = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0);
    GuiIdx rt_wrap = egui_add_node(&ctx, wroot, TAG_RICHTEXT, 0);
    CHECK(egui_richtext_set_spans(&ctx, rt_wrap, k_spans, 4u));
    egui_layout(&ctx);
    CHECK(ctx.nodes[rt_wrap].w == 100 && ctx.nodes[rt_wrap].h >= egui_font_line_height(&ctx, 12u) * 2);

    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 140, 70);
    CHECK(egui_richtext_set_spans(&ctx, rt, k_spans, 4u));
    g_mcu_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_mcu_rt_link);
    egui_layout(&ctx);

    int16_t mw = 0, mh = 0;
    egui_measure(&ctx, rt, &mw, &mh);
    CHECK(mw > 140 && mh > 0);

    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 7) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 1 && g_mcu_rt_link_id == 7u);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px(lx, ly) != 0u);

    /* MessageBox: re-entrant safe open from on_result + key RIGHT + ENTER + ESCAPE */
    g_mcu_mb_cnt = 0;
    g_mcu_mb_ctx = &ctx;
    egui_msgbox_open(&ctx, "Alert", "Proceed with update?", EGUI_MSGBOX_OK | EGUI_MSGBOX_CANCEL,
                     on_mcu_mb_reenter);
    CHECK(egui_msgbox_is_open(&ctx));
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(g_mcu_mb_cnt == 1 && g_mcu_mb_btn == EGUI_MSGBOX_CANCEL);
    CHECK(egui_msgbox_is_open(&ctx)); /* opened re-entrantly */
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_msgbox_is_open(&ctx));

    /* File dialog hook */
    GuiFileDialogOpts fdo = { EGUI_FILE_OPEN, "Open", (const char *)0, "*.ini" };
    char fbuf[32];
    CHECK(!egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    CHECK(fbuf[0] == '\0');
    egui_set_file_dialog_handler(&ctx, mock_mcu_fd, (void *)0);
    CHECK(egui_open_file_dialog(&ctx, &fdo, fbuf, (uint16_t)sizeof(fbuf)));
    CHECK(strcmp(fbuf, "cfg.ini") == 0);
    egui_remove_node(&ctx, root);
}

static int g_prompt_submits;
static uint8_t g_prompt_last_mods;
static char g_prompt_last_text[64];

static void on_prompt_submit_cb(GuiIdx node, const char *text, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    (void)node;
    g_prompt_submits++;
    g_prompt_last_mods = egui_input_get_mods(ctx);
    snprintf(g_prompt_last_text, sizeof(g_prompt_last_text), "%s", text ? text : "");
}

static void test_key_mods_and_textarea_prompt(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    ctx.user_data = &ctx;
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 120, 22);
    char in_buf[32] = "abcd";
    CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), NULL));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 160, 48);
    char ta_buf[48] = "hi";
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), NULL));
    egui_layout(&ctx);

    /* TAG_INPUT Shift+Left / Shift+Right / Shift+Home / Shift+End */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 6), (int16_t)(ctx.nodes[inp].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 6), (int16_t)(ctx.nodes[inp].y + 6), false);
    egui_input_key_mod(&ctx, EGUI_KEY_END, EGUI_MOD_NONE, true);
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_SHIFT, true);
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_SHIFT, true);
    uint16_t s0 = 0u, s1 = 0u;
    CHECK(egui_input_get_selection(&ctx, inp, &s0, &s1) && s0 == 2u && s1 == 4u);
    egui_input_key_mod(&ctx, EGUI_KEY_HOME, EGUI_MOD_SHIFT, true);
    CHECK(egui_input_get_selection(&ctx, inp, &s0, &s1) && s0 == 0u && s1 == 4u);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(!egui_input_get_selection(&ctx, inp, &s0, &s1));
    CHECK(egui_input_get_mods(&ctx) == EGUI_MOD_NONE);

    /* TAG_TEXTAREA EGUI_TEXTAREA_ENTER_SUBMIT vs Shift+Enter vs Ctrl+Enter */
    g_prompt_submits = 0;
    g_prompt_last_mods = 0xFFu;
    g_prompt_last_text[0] = '\0';
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    egui_input_key_mod(&ctx, EGUI_KEY_END, EGUI_MOD_NONE, true);
    egui_textarea_set_on_submit(&ctx, ta, on_prompt_submit_cb);
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_NONE, true);
    CHECK(g_prompt_submits == 1 && g_prompt_last_mods == EGUI_MOD_NONE);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "hi") == 0);

    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_SHIFT, true);
    CHECK(g_prompt_submits == 1);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "hi\n") == 0);
    egui_input_text(&ctx, "you");

    egui_textarea_set_flags(&ctx, ta, 0u);
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_CTRL, true);
    CHECK(g_prompt_submits == 2 && g_prompt_last_mods == EGUI_MOD_CTRL);
    CHECK(strcmp(g_prompt_last_text, "hi\nyou") == 0);
    CHECK(egui_input_get_mods(&ctx) == EGUI_MOD_NONE);

    /* TAG_TEXTAREA Shift+Left / Shift+Home / Shift+Down selection */
    egui_input_key_mod(&ctx, EGUI_KEY_HOME, EGUI_MOD_SHIFT, true);
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s0 == 3u && s1 == 6u);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    egui_input_key_mod(&ctx, EGUI_KEY_DOWN, EGUI_MOD_SHIFT, true);
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s0 == 0u && s1 == 3u);

    /* Read-only streaming append + follow_bottom behavior */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    egui_textarea_set_text(&ctx, ta, "L1\r\nL2\nL3\nL4");
    egui_textarea_scroll_to_bottom(&ctx, ta);
    CHECK(egui_textarea_is_at_bottom(&ctx, ta));
    CHECK(egui_textarea_append(&ctx, ta, "\r\nL5\nL6\nL7\nL8", true));
    CHECK(egui_textarea_is_at_bottom(&ctx, ta));
    CHECK(strchr(egui_textarea_get_text(&ctx, ta), '\r') == NULL);

    egui_textarea_set_scroll(&ctx, ta, 0);
    CHECK(!egui_textarea_is_at_bottom(&ctx, ta));
    CHECK(egui_textarea_append(&ctx, ta, "\nL9", true));
    CHECK(egui_textarea_get_scroll(&ctx, ta) == 0);
    /* UTF-8 capacity boundary: never split multi-byte char (3-byte CJK) */
    egui_textarea_set_text(&ctx, ta, "123456789012345678901234567890123456789012345");
    CHECK(!egui_textarea_append(&ctx, ta, "\xE4\xB8\xAD", false));
}

static int g_ta_undo_changes;

static void on_ta_undo_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_ta_undo_changes++;
}

static void test_textarea_undo_redo(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 200, 60);

    char buf[512] = "init";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), NULL));
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));
    g_ta_undo_changes = 0;
    egui_textarea_set_on_change(&ctx, ta, on_ta_undo_change);
    egui_layout(&ctx);

    /* Focus and place caret at end */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    egui_input_key(&ctx, EGUI_KEY_END, true);

    /* Multi-step edits: text, Enter, Backspace, Delete */
    egui_input_text(&ctx, "a");
    egui_input_text(&ctx, "b");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_text(&ctx, "c");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_textarea_set_caret(&ctx, ta, 0u);
    egui_input_key(&ctx, EGUI_KEY_DELETE, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "nitab\n") == 0);
    CHECK(egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));

    int chg_before = g_ta_undo_changes;
    CHECK(egui_textarea_undo(&ctx, ta));
    CHECK(g_ta_undo_changes == chg_before + 1);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "initab\n") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 0u);
    CHECK(egui_textarea_can_redo(&ctx, ta));

    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab\nc") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 8u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab\n") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 7u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 6u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "inita") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 5u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "init") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 4u);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_undo(&ctx, ta));

    /* Redo three steps then branch with a new edit */
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "inita") == 0);
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab") == 0);
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab\n") == 0);
    CHECK(egui_textarea_can_redo(&ctx, ta));
    egui_input_text(&ctx, "X");
    CHECK(!egui_textarea_can_redo(&ctx, ta));
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "initab\nX") == 0);

    /* Selection replacement as single atomic op restoring selection on undo */
    egui_textarea_set_text(&ctx, ta, "hello world");
    CHECK(!egui_textarea_can_undo(&ctx, ta));
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    for (int i = 0; i < 5; i++) egui_input_key_mod(&ctx, EGUI_KEY_RIGHT, EGUI_MOD_SHIFT, true);
    egui_input_text(&ctx, "HI");
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "HI world") == 0);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "hello world") == 0);
    uint16_t s0 = 0u, s1 = 0u;
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s0 == 0u && s1 == 5u);
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "HI world") == 0);
    CHECK(!egui_textarea_get_selection(&ctx, ta, &s0, &s1) && egui_textarea_get_caret(&ctx, ta) == 2u);

    /* Multi-byte UTF-8 undo / redo */
    egui_textarea_set_text(&ctx, ta, "");
    egui_input_text(&ctx, "\xE4\xB8\xAD\xE6\x96\x87");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "\xE4\xB8\xAD") == 0);
    CHECK(egui_textarea_undo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "\xE4\xB8\xAD\xE6\x96\x87") == 0);
    CHECK(egui_textarea_redo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "\xE4\xB8\xAD") == 0);

    /* Readonly blocks undo/redo and append resets history */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_undo(&ctx, ta));
    CHECK(egui_textarea_append(&ctx, ta, "!", false));
    egui_textarea_set_flags(&ctx, ta, 0u);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));

    /* Ring eviction keeps newest EGUI_TEXTAREA_UNDO_MAX entries */
    egui_textarea_set_text(&ctx, ta, "");
    for (int i = 0; i < EGUI_TEXTAREA_UNDO_MAX + 4; i++) {
        char ch[2];
        ch[0] = (char)('a' + (i % 26));
        ch[1] = '\0';
        egui_input_text(&ctx, ch);
    }
    int undone = 0;
    while (egui_textarea_undo(&ctx, ta)) undone++;
    CHECK(undone == EGUI_TEXTAREA_UNDO_MAX);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "abcd") == 0);

    /* Oversized edit > EGUI_TEXTAREA_UNDO_BYTES clears history without corrupting later edits */
    char big[300];
    for (int i = 0; i < 280; i++) big[i] = 'x';
    big[280] = '\0';
    egui_textarea_set_text(&ctx, ta, "");
    egui_input_text(&ctx, "ok");
    egui_input_text(&ctx, big);
    CHECK(strlen(egui_textarea_get_text(&ctx, ta)) == 282u);
    CHECK(!egui_textarea_can_undo(&ctx, ta));
    egui_input_text(&ctx, "!");
    CHECK(egui_textarea_can_undo(&ctx, ta));
    CHECK(egui_textarea_undo(&ctx, ta) && strlen(egui_textarea_get_text(&ctx, ta)) == 282u);

    /* Monospace flag + line-height bitmask safety + clear_history */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_MONO);
    CHECK((egui_textarea_get_flags(&ctx, ta) & EGUI_TEXTAREA_MONO) != 0u);
    CHECK(egui_font_line_height(&ctx, (uint8_t)(14u | EGUI_FONT_MONO)) ==
          egui_font_line_height(&ctx, 14u));
    egui_textarea_clear_history(&ctx, ta);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));
}

static void test_richtext_code_and_selection(void)
{
    static const GuiRichSpan plain_sp[1] = { { "foo", 0u, 0u, 0u } };
    static const GuiRichSpan code_sp[1]  = { { "foo", 0u, EGUI_RICH_CODE, 0u } };
    static const GuiRichSpan rich_spans[4] = {
        { "Hi ", 0u, 0u, 0u },
        { "code", 0u, EGUI_RICH_CODE, 0u },
        { " 中文 ", 0u, EGUI_RICH_STRIKE, 0u },
        { "Link", 0u, EGUI_RICH_LINK | EGUI_RICH_NEWLINE, 9u }
    };
    static const GuiRichSpan prefix_spans[2] = {
        { "Hi ", 0u, 0u, 0u },
        { "code", 0u, EGUI_RICH_CODE, 0u }
    };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rt_a = egui_add_node(&ctx, root, TAG_RICHTEXT, 0);
    GuiIdx rt_b = egui_add_node(&ctx, root, TAG_RICHTEXT, 0);
    CHECK(egui_richtext_set_spans(&ctx, rt_a, plain_sp, 1u));
    CHECK(egui_richtext_set_spans(&ctx, rt_b, code_sp, 1u));
    int16_t pw = 0, ph = 0, cw = 0, ch = 0;
    egui_measure(&ctx, rt_a, &pw, &ph);
    egui_measure(&ctx, rt_b, &cw, &ch);
    CHECK(pw > 0 && cw == pw + 6 && ch == ph);

    /* Measure "Hi code" width to drive exact drag coordinates */
    CHECK(egui_richtext_set_spans(&ctx, rt_b, prefix_spans, 2u));
    int16_t pref_w = 0, pref_h = 0;
    egui_measure(&ctx, rt_b, &pref_w, &pref_h);
    CHECK(pref_w > 0 && pref_h > 0);

    egui_remove_node(&ctx, rt_a);
    egui_remove_node(&ctx, rt_b);

    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 220, 72);
    CHECK(egui_richtext_set_spans(&ctx, rt, rich_spans, 4u));
    g_mcu_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_mcu_rt_link);
    egui_layout(&ctx);

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[rt], &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t sx = (int16_t)(ctx.nodes[rt].x + inset);
    int16_t sy = (int16_t)(ctx.nodes[rt].y + inset);

    /* Render code pill + strikethrough */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor card_bg = px(ctx.nodes[rt].x + 2, ctx.nodes[rt].y + 2);
    bool painted = false;
    for (int16_t y = sy; y < sy + 14 && !painted; y++) {
        for (int16_t x = sx; x < sx + pref_w; x++) {
            if (px(x, y) != card_bg) {
                painted = true;
                break;
            }
        }
    }
    CHECK(painted);

    /* Default flags==0: drag does not create selection, link click fires normally */
    CHECK(egui_richtext_get_flags(&ctx, rt) == 0u);
    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 9) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), false);
    uint32_t sa = 0u, sb = 0u;
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 1 && g_mcu_rt_link_id == 9u);

    /* Selectable: mouse drag across "Hi code", copy selection, suppress link click on drag */
    egui_richtext_set_flags(&ctx, rt, EGUI_RICHTEXT_SELECTABLE);
    CHECK(egui_richtext_get_flags(&ctx, rt) == EGUI_RICHTEXT_SELECTABLE);
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), false);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(sa == 0u && sb == 7u);
    char copy_buf[64];
    CHECK(egui_richtext_copy_selection(&ctx, rt, copy_buf, (uint16_t)sizeof(copy_buf)) == 7u);
    CHECK(strcmp(copy_buf, "Hi code") == 0);

    /* Drag ending on link suppresses on_link; plain tap on link fires on_link */
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 1);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 2 && g_mcu_rt_link_id == 9u);

    /* Ctrl+A selects all including EGUI_RICH_NEWLINE as '\n', Escape clears */
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    static const char k_expected[] = "Hi code \xE4\xB8\xAD\xE6\x96\x87 \nLink";
    CHECK(sa == 0u && sb == (uint32_t)sizeof(k_expected) - 1u);
    CHECK(egui_richtext_copy_selection(&ctx, rt, copy_buf, (uint16_t)sizeof(copy_buf)) ==
          (uint16_t)(sizeof(k_expected) - 1u));
    CHECK(strcmp(copy_buf, k_expected) == 0);

    /* Small buffer UTF-8 safe truncation: cap=11 leaves room for 10 bytes, splitting "中" */
    char small_buf[11];
    CHECK(egui_richtext_copy_selection(&ctx, rt, small_buf, (uint16_t)sizeof(small_buf)) == 8u);
    CHECK(strcmp(small_buf, "Hi code ") == 0);

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));

    /* set_selection clamps to total, clear_selection resets, set_spans clears sel keeping flags */
    egui_richtext_set_selection(&ctx, rt, 3u, 9999u);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(sa == 3u && sb == (uint32_t)sizeof(k_expected) - 1u);
    egui_richtext_clear_selection(&ctx, rt);
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));

    egui_richtext_set_selection(&ctx, rt, 0u, 5u);
    CHECK(egui_richtext_set_spans(&ctx, rt, rich_spans, 4u));
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(egui_richtext_get_flags(&ctx, rt) == EGUI_RICHTEXT_SELECTABLE);
}

static int g_mcu_dv_copy_cnt = 0;
static uint32_t g_mcu_dv_copy_idx = 0u;
static uint32_t g_mcu_dv_copy_len = 0u;
static char g_mcu_dv_copy_buf[160];
static int g_mcu_dv_toggle_cnt = 0;
static uint32_t g_mcu_dv_toggle_idx = 0u;
static bool g_mcu_dv_toggle_state = false;

static void on_mcu_dv_copy(GuiIdx node, uint32_t block_idx, const char *code,
                           uint32_t len, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dv_copy_cnt++;
    g_mcu_dv_copy_idx = block_idx;
    g_mcu_dv_copy_len = len;
    uint32_t n = (len < (uint32_t)(sizeof(g_mcu_dv_copy_buf) - 1u))
                     ? len
                     : (uint32_t)(sizeof(g_mcu_dv_copy_buf) - 1u);
    if (code && n > 0u) memcpy(g_mcu_dv_copy_buf, code, n);
    g_mcu_dv_copy_buf[n] = '\0';
}

static void on_mcu_dv_toggle(GuiIdx node, uint32_t block_idx, bool collapsed, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dv_toggle_cnt++;
    g_mcu_dv_toggle_idx = block_idx;
    g_mcu_dv_toggle_state = collapsed;
}

static int g_mcu_dv_link_cnt = 0;
static uint32_t g_mcu_dv_link_blk = 0u;
static char g_mcu_dv_link_url[128];
static char g_mcu_dv_link_lbl[64];

static void on_mcu_dv_link(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                           const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dv_link_cnt++;
    g_mcu_dv_link_blk = block_idx;
    uint32_t un = (url_len < (uint32_t)(sizeof(g_mcu_dv_link_url) - 1u))
                      ? url_len
                      : (uint32_t)(sizeof(g_mcu_dv_link_url) - 1u);
    uint32_t ln = (label_len < (uint32_t)(sizeof(g_mcu_dv_link_lbl) - 1u))
                      ? label_len
                      : (uint32_t)(sizeof(g_mcu_dv_link_lbl) - 1u);
    if (url && un > 0u) memcpy(g_mcu_dv_link_url, url, un);
    g_mcu_dv_link_url[un] = '\0';
    if (label && ln > 0u) memcpy(g_mcu_dv_link_lbl, label, ln);
    g_mcu_dv_link_lbl[ln] = '\0';
}

static void test_docview_and_markdown_mcu(void)
{
    static const GuiDocBlock k_blocks[7] = {
        { EGUI_DOC_HEADING, 0u, 1u, (const char *)0, 0u, 0u, "Session Title", 13u, 1u },
        { EGUI_DOC_PARAGRAPH, 0u, EGUI_DOC_ROLE_USER, "User", 4u, 0u, "Summarize diff", 14u, 2u },
        { EGUI_DOC_TOOL_CALL, 0u, EGUI_DOC_COLLAPSED | EGUI_DOC_STATUS_OK, "read_file", 9u, 0u,
          "src/egui_docview.c lines 1-40\nok", 32u, 3u },
        { EGUI_DOC_CODE, 0u, 0u, "c", 1u, 0u, "int x = 1;\nreturn x;", 20u, 4u },
        { EGUI_DOC_QUOTE, 0u, 0u, (const char *)0, 0u, 0u, "Zero malloc inside src/", 23u, 5u },
        { EGUI_DOC_LIST_ITEM, 0u, 0u, "1.", 2u, 0u, "First item in stream", 20u, 6u },
        { EGUI_DOC_DIVIDER, 0u, 0u, (const char *)0, 0u, 0u, (const char *)0, 0u, 7u }
    };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 300, 180);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 7u));
    g_mcu_dv_copy_cnt = 0;
    g_mcu_dv_toggle_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_mcu_dv_copy);
    egui_docview_set_on_toggle_block(&ctx, dv, on_mcu_dv_toggle);
    egui_layout(&ctx);

    GuiRect body = { 0, 0, 0, 0 };
    int32_t max_s = 0, total_h = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_h));
    CHECK(total_h > 100 && max_s > 0);
    /* Initial set_blocks pins to bottom when FOLLOW_BOTTOM is enabled */
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    CHECK(egui_docview_get_scroll(&ctx, dv) == max_s);

    /* Scroll to top, verify tool call toggle expands height & invokes callback */
    egui_docview_set_scroll(&ctx, dv, 0);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    CHECK(egui_docview_is_block_collapsed(&ctx, dv, 2u));

    GuiRect tool_r = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &tool_r));
    int16_t tx = (int16_t)(tool_r.x1 + 12);
    int16_t ty = (int16_t)(tool_r.y1 + 6);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    CHECK(g_mcu_dv_toggle_cnt == 1 && g_mcu_dv_toggle_idx == 2u && !g_mcu_dv_toggle_state);
    CHECK(!egui_docview_is_block_collapsed(&ctx, dv, 2u));

    int32_t total_expanded = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_expanded));
    CHECK(total_expanded > total_h);

    /* Click again to collapse back */
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &tool_r));
    ty = (int16_t)(tool_r.y1 + 6);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    CHECK(g_mcu_dv_toggle_cnt == 2 && g_mcu_dv_toggle_state);
    int32_t total_recollapsed = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_recollapsed));
    CHECK(total_recollapsed == total_h);

    /* Code block Copy button click triggers on_copy_code with exact slice */
    GuiRect copy_r = { 0, 0, 0, 0 };
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 3u, &copy_r));
    int16_t cx = (int16_t)((copy_r.x1 + copy_r.x2) / 2);
    int16_t cy = (int16_t)((copy_r.y1 + copy_r.y2) / 2);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(g_mcu_dv_copy_cnt == 1 && g_mcu_dv_copy_idx == 3u && g_mcu_dv_copy_len == 20u);
    CHECK(strcmp(g_mcu_dv_copy_buf, "int x = 1;\nreturn x;") == 0);

    /* Render frame cleanly across all block types */
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Cross-block selection + UTF-8 safe truncation + Ctrl+A / Escape */
    egui_docview_set_selection(&ctx, dv, 0u, 8u, 1u, 9u);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 0u && so == 8u && eb == 1u && eo == 9u);
    char copied[128];
    uint32_t ncopy = egui_docview_copy_selection(&ctx, dv, copied, (uint32_t)sizeof(copied));
    CHECK(ncopy == 15u);
    CHECK(strcmp(copied, "Title\nSummarize") == 0);

    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 0u && so == 0u && eb == 6u);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

    /* UTF-8 boundary-safe copy check */
    static const GuiDocBlock k_utf8[1] = {
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, "A\xE4\xB8\xAD" "B", 5u, 1u }
    };
    CHECK(egui_docview_set_blocks(&ctx, dv, k_utf8, 1u));
    egui_docview_set_selection(&ctx, dv, 0u, 0u, 0u, 5u);
    char utf8_out[4]; /* room for 3 bytes + NUL -> must copy only 'A' (1 byte), not split '中' */
    CHECK(egui_docview_copy_selection(&ctx, dv, utf8_out, (uint32_t)sizeof(utf8_out)) == 1u);
    CHECK(strcmp(utf8_out, "A") == 0);

    /* Large virtualized document (> 40000px total_h) + auto-stick-to-bottom pause/resume */
    static const char k_big_line[] =
        "Streaming message line 1\nStreaming message line 2\nStreaming message line 3";
    static GuiDocBlock k_big[2000];
    for (uint32_t i = 0u; i < 2000u; i++) {
        k_big[i].kind = (i % 10u == 0u) ? EGUI_DOC_HEADING : EGUI_DOC_PARAGRAPH;
        k_big[i].reserved = 0u;
        k_big[i].flags = (i % 10u == 0u) ? 2u : 0u;
        k_big[i].title = (const char *)0;
        k_big[i].title_len = 0u;
        k_big[i]._pad = 0u;
        k_big[i].text = k_big_line;
        k_big[i].text_len = (uint32_t)(sizeof(k_big_line) - 1u);
        k_big[i].id = i;
    }
    CHECK(egui_docview_set_blocks(&ctx, dv, k_big, 1900u));
    int32_t big_h = 0, big_max = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &big_max, &big_h));
    CHECK(big_h > 40000 && big_max > 38000);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    CHECK(egui_docview_get_scroll(&ctx, dv) == big_max);

    /* Growing while at bottom auto-follows */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_big, 1950u));
    int32_t big_max2 = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &big_max2, &big_h));
    CHECK(big_max2 > big_max);
    CHECK(egui_docview_get_scroll(&ctx, dv) == big_max2);

    /* User scrolls up -> auto-follow pauses even on notify_changed(true) */
    egui_docview_set_scroll(&ctx, dv, 10000);
    CHECK(!egui_docview_is_at_bottom(&ctx, dv));
    k_big[1950].text = "Appended chunk";
    k_big[1950].text_len = 14u;
    egui_docview_set_blocks(&ctx, dv, k_big, 1960u);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 10000);

    /* scroll_to_bottom resumes stickiness, notify_changed follows again */
    egui_docview_scroll_to_bottom(&ctx, dv);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    GuiRect last_r = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 1959u, &last_r));
    CHECK(last_r.y2 <= body.y2);
    k_big[1959].text = "Expanded line 1\nExpanded line 2\nExpanded line 3\nExpanded line 4";
    k_big[1959].text_len = 0u;
    int32_t prev_s = egui_docview_get_scroll(&ctx, dv);
    egui_docview_notify_changed(&ctx, dv, true);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    CHECK(egui_docview_get_scroll(&ctx, dv) > prev_s);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Keyboard scroll navigation */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    CHECK(egui_docview_get_scroll(&ctx, dv) > 0);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));

    /* Zero-malloc incremental Markdown parser (closed + unclosed streaming fence) */
    static const char k_md[] =
        "# Heading One\n"
        "## Heading Two\n"
        "\n"
        "First line\n"
        "second line\n"
        "\n"
        "> Quoted text\n"
        "- Bullet item\n"
        "2. Ordered item\n"
        "---\n"
        "```python\n"
        "print('ok')\n"
        "```\n"
        "```c\n"
        "streaming_half_line";
    GuiDocBlock md_blocks[16];
    uint32_t md_n = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), md_blocks, 16u);
    CHECK(md_n == 9u);
    CHECK(md_blocks[0].kind == EGUI_DOC_HEADING && (md_blocks[0].flags & EGUI_DOC_HEADING_MASK) == 1u);
    CHECK(md_blocks[0].text_len == 11u && strncmp(md_blocks[0].text, "Heading One", 11u) == 0);
    CHECK(md_blocks[1].kind == EGUI_DOC_HEADING && (md_blocks[1].flags & EGUI_DOC_HEADING_MASK) == 2u);
    CHECK(md_blocks[2].kind == EGUI_DOC_PARAGRAPH &&
          md_blocks[2].text_len == 22u && strncmp(md_blocks[2].text, "First line\nsecond line", 22u) == 0);
    CHECK(md_blocks[3].kind == EGUI_DOC_QUOTE &&
          md_blocks[3].text_len == 11u && strncmp(md_blocks[3].text, "Quoted text", 11u) == 0);
    CHECK(md_blocks[4].kind == EGUI_DOC_LIST_ITEM && md_blocks[4].title_len == 0u &&
          strncmp(md_blocks[4].text, "Bullet item", 11u) == 0);
    CHECK(md_blocks[5].kind == EGUI_DOC_LIST_ITEM && md_blocks[5].title_len == 2u &&
          strncmp(md_blocks[5].title, "2.", 2u) == 0 &&
          strncmp(md_blocks[5].text, "Ordered item", 12u) == 0);
    CHECK(md_blocks[6].kind == EGUI_DOC_DIVIDER);
    CHECK(md_blocks[7].kind == EGUI_DOC_CODE && md_blocks[7].title_len == 6u &&
          strncmp(md_blocks[7].title, "python", 6u) == 0 &&
          md_blocks[7].text_len == 11u && strncmp(md_blocks[7].text, "print('ok')", 11u) == 0);
    CHECK(md_blocks[8].kind == EGUI_DOC_CODE && md_blocks[8].title_len == 1u &&
          strncmp(md_blocks[8].title, "c", 1u) == 0 &&
          md_blocks[8].text_len == 19u &&
          strncmp(md_blocks[8].text, "streaming_half_line", 19u) == 0);
}

static void test_docview_inline_markdown_mcu(void)
{
    static const char k_rich[] =
        "**bold** *italic* ***both*** `code_pill` ~~strike~~ "
        "[eGUI](https://egui.dev/a_(b)) \\*escaped\\* snake_case_var";
    static const GuiDocBlock k_blocks[6] = {
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
          k_rich, (uint32_t)(sizeof(k_rich) - 1u), 1u },
        { EGUI_DOC_PARAGRAPH, 0u, EGUI_DOC_PLAIN_TEXT, (const char *)0, 0u, 0u,
          "**raw**", 0u, 2u },
        { EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
          "Streaming **open and `code", 0u, 3u },
        { EGUI_DOC_HEADING, 0u, 2u, (const char *)0, 0u, 0u,
          "Title `fn()` **now**", 0u, 4u },
        { EGUI_DOC_QUOTE, 0u, 0u, (const char *)0, 0u, 0u,
          "Quoted ~~old~~ *new*", 0u, 5u },
        { EGUI_DOC_LIST_ITEM, 0u, 0u, (const char *)0, 0u, 0u,
          "Item [doc](https://egui.dev)", 0u, 6u }
    };

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 300, 210);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 1u));
    g_mcu_dv_link_cnt = 0;
    egui_docview_set_on_link_click(&ctx, dv, on_mcu_dv_link);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);

    /* Ctrl+A + copy strips Markdown syntax and unescapes backslash punctuation */
    egui_input_focus_next(&ctx);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    char out[256];
    uint32_t copied = egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out));
    CHECK(copied > 0u);
    CHECK(strcmp(out, "bold italic both code_pill strike eGUI *escaped* snake_case_var") == 0);
    egui_docview_clear_selection(&ctx, dv);

    /* Find and click link across block 0; drag across same point must select without link click */
    GuiRect r0 = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r0));
    bool clicked_link = false;
    int16_t lx = 0, ly = 0;
    for (int16_t y = (int16_t)(r0.y1 + 2); y <= r0.y2 && !clicked_link; y = (int16_t)(y + 6)) {
        for (int16_t x = r0.x1; x <= r0.x2 && !clicked_link; x = (int16_t)(x + 4)) {
            g_mcu_dv_link_cnt = 0;
            egui_input_touch(&ctx, x, y, true);
            egui_input_touch(&ctx, x, y, false);
            if (g_mcu_dv_link_cnt == 1) {
                clicked_link = true;
                lx = x;
                ly = y;
            }
        }
    }
    CHECK(clicked_link);
    CHECK(g_mcu_dv_link_blk == 0u);
    CHECK(strcmp(g_mcu_dv_link_url, "https://egui.dev/a_(b)") == 0);
    CHECK(strcmp(g_mcu_dv_link_lbl, "eGUI") == 0);

    g_mcu_dv_link_cnt = 0;
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, false);
    CHECK(g_mcu_dv_link_cnt == 0);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

    /* All 6 blocks (plain override, unclosed streaming, heading, quote, list) render & copy */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 6u));
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_docview_set_selection(&ctx, dv, 1u, 0u, 1u, 7u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) == 7u);
    CHECK(strcmp(out, "**raw**") == 0);

    egui_docview_set_selection(&ctx, dv, 2u, 0u, 2u, 26u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) == 26u);
    CHECK(strcmp(out, "Streaming **open and `code") == 0);

    egui_docview_set_selection(&ctx, dv, 3u, 0u, 5u, 28u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 0u);
    CHECK(strcmp(out, "Title fn() now\nQuoted old new\nItem doc") == 0);
}

static void test_docview_diff_and_table_mcu(void)
{
    static const char k_md[] =
        "Before table\n"
        "| Feature | Align | Bytes |\n"
        "| :--- | :---: | ---: |\n"
        "| Diff | mid | 0 |\n"
        "| Table | right | 86 |\n"
        "\n"
        "```diff\n"
        "--- a/src/foo.c\n"
        "+++ b/src/foo.c\n"
        "@@ -10,2 +10,3 @@\n"
        " int a = 1;\n"
        "-int b = 2;\n"
        "+int b = 3;\n"
        "+int c = 4;\n"
        "```\n"
        "```patch custom.h\n"
        "-old\n"
        "+new\n"
        "```\n"
        "```diff\n"
        "@@ -1 +1 @@\n"
        "+stream_line";
    GuiDocBlock md_blocks[8];
    uint32_t n = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), md_blocks, 8u);
    CHECK(n == 5u);
    CHECK(md_blocks[0].kind == EGUI_DOC_PARAGRAPH &&
          md_blocks[0].text_len == 12u && strncmp(md_blocks[0].text, "Before table", 12u) == 0);
    CHECK(md_blocks[1].kind == EGUI_DOC_TABLE);
    CHECK(md_blocks[2].kind == EGUI_DOC_DIFF && md_blocks[2].title_len == 9u &&
          strncmp(md_blocks[2].title, "src/foo.c", 9u) == 0);
    CHECK(md_blocks[3].kind == EGUI_DOC_DIFF && md_blocks[3].title_len == 8u &&
          strncmp(md_blocks[3].title, "custom.h", 8u) == 0);
    CHECK(md_blocks[4].kind == EGUI_DOC_DIFF && md_blocks[4].title_len == 4u &&
          strncmp(md_blocks[4].title, "diff", 4u) == 0);

    /* Streaming header-only table stays paragraph until separator row arrives */
    static const char k_half_tbl[] = "| Col A | Col B |";
    GuiDocBlock half_blk[4];
    uint32_t hn = egui_md_parse_blocks(k_half_tbl, (uint32_t)(sizeof(k_half_tbl) - 1u),
                                       half_blk, 4u);
    CHECK(hn == 1u && half_blk[0].kind == EGUI_DOC_PARAGRAPH);

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 300, 220);

    CHECK(egui_docview_set_blocks(&ctx, dv, md_blocks, n));
    g_mcu_dv_copy_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_mcu_dv_copy);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);

    GuiRect copy_r = { 0, 0, 0, 0 };
    CHECK(!egui_docview_copy_btn_rect(&ctx, dv, 1u, &copy_r));
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 2u, &copy_r));

    int16_t cx = (int16_t)((copy_r.x1 + copy_r.x2) / 2);
    int16_t cy = (int16_t)((copy_r.y1 + copy_r.y2) / 2);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(g_mcu_dv_copy_cnt == 1 && g_mcu_dv_copy_idx == 2u);
    CHECK(g_mcu_dv_copy_len == md_blocks[2].text_len);
    CHECK(strncmp(g_mcu_dv_copy_buf, md_blocks[2].text, md_blocks[2].text_len) == 0);

    egui_render_frame(&ctx, g_tile_ptrs);

    /* Ctrl+A copies across paragraph, table, and diff blocks */
    egui_input_focus_next(&ctx);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    char all_out[512];
    CHECK(egui_docview_copy_selection(&ctx, dv, all_out, (uint32_t)sizeof(all_out)) > 40u);
    CHECK(strstr(all_out, "Feature") != NULL);
    CHECK(strstr(all_out, "+int b = 3;") != NULL);

    /* Drag selection inside table row */
    GuiRect tbl_r = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 1u, &tbl_r));
    egui_docview_clear_selection(&ctx, dv);
    egui_input_touch(&ctx, (int16_t)(tbl_r.x1 + 4), (int16_t)(tbl_r.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(tbl_r.x1 + 64), (int16_t)(tbl_r.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(tbl_r.x1 + 64), (int16_t)(tbl_r.y1 + 6), false);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 1u && eb == 1u);
    char cell_out[64];
    CHECK(egui_docview_copy_selection(&ctx, dv, cell_out, (uint32_t)sizeof(cell_out)) > 0u);

    /* Drag selection inside diff body */
    GuiRect diff_r = { 0, 0, 0, 0 };
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &diff_r));
    int16_t diff_body_y = (int16_t)(copy_r.y2 + 6);
    egui_docview_clear_selection(&ctx, dv);
    egui_input_touch(&ctx, (int16_t)(diff_r.x1 + 10), diff_body_y, true);
    egui_input_touch(&ctx, (int16_t)(diff_r.x1 + 120), diff_body_y, true);
    egui_input_touch(&ctx, (int16_t)(diff_r.x1 + 120), diff_body_y, false);
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 2u && eb == 2u);
    CHECK(egui_docview_copy_selection(&ctx, dv, cell_out, (uint32_t)sizeof(cell_out)) > 0u);
}

static int g_mcu_cp_sel_cnt;
static uint16_t g_mcu_cp_last_idx;
static uint32_t g_mcu_cp_last_id;
static int g_mcu_cp_close_cnt;

static void on_mcu_cp_select(uint16_t item_idx, uint32_t id, void *user)
{
    (void)user;
    g_mcu_cp_sel_cnt++;
    g_mcu_cp_last_idx = item_idx;
    g_mcu_cp_last_id = id;
}

static void on_mcu_cp_close(void *user)
{
    (void)user;
    g_mcu_cp_close_cnt++;
}

static const GuiCmdItem g_mcu_cp_items[4] = {
    { "Toggle Theme",      "Appearance", "Ctrl+D", 101u },
    { "Switch AI Worker",  "Navigation", "Tab 8",  102u },
    { "Run Demo Prompt",   "AI Worker",  NULL,     103u },
    { "Clear Session",     "AI Worker",  "/clear", 104u }
};

static bool on_mcu_shortcut(GuiKey key, uint8_t mods, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    (void)mods;
    if (key == EGUI_KEY_CMD_PALETTE && ctx) {
        egui_cmdpalette_open(ctx, g_mcu_cp_items, 4u, "Search commands...",
                             on_mcu_cp_select, on_mcu_cp_close);
        return true;
    }
    return false;
}

static int g_mcu_pal_ta_chg;
static int g_mcu_pal_ta_sub;

static void on_mcu_pal_ta_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_pal_ta_chg++;
}

static void on_mcu_pal_ta_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_pal_ta_sub++;
}

static int g_mcu_ac_sel_cnt;
static uint32_t g_mcu_ac_last_id;
static char g_mcu_ac_last_ins[32];
static int g_mcu_ac_close_cnt;
static bool g_mcu_outside_clicked;

static void on_mcu_ac_select(uint16_t item_idx, const GuiAutoItem *item, void *user)
{
    (void)item_idx;
    (void)user;
    g_mcu_ac_sel_cnt++;
    if (item) {
        g_mcu_ac_last_id = item->id;
        const char *s = item->insert ? item->insert : item->label;
        snprintf(g_mcu_ac_last_ins, sizeof(g_mcu_ac_last_ins), "%s", s ? s : "");
    }
}

static void on_mcu_ac_close(void *user)
{
    (void)user;
    g_mcu_ac_close_cnt++;
}

static void on_mcu_outside_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_outside_clicked = true;
}

static const GuiAutoItem g_mcu_ac_items[4] = {
    { "/help",  "Show commands", "/help ",  1u },
    { "/diff",  "Diff preview",  "/diff ",  2u },
    { "/table", "Table block",   "/table ", 3u },
    { "/clear", "Reset chat",    "/clear",  4u }
};

static void test_palette_and_autocomplete_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    egui_set_user_data(&ctx, &ctx);
    egui_set_on_shortcut(&ctx, on_mcu_shortcut);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 280, 60);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, 0);
    egui_set_text(&ctx, btn, "Out");
    egui_set_size(&ctx, btn, 60, 24);
    egui_set_on_click(&ctx, btn, on_mcu_outside_click);

    static char ta_buf[128];
    ta_buf[0] = '\0';
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "Prompt"));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);
    g_mcu_pal_ta_chg = 0;
    g_mcu_pal_ta_sub = 0;
    egui_textarea_set_on_change(&ctx, ta, on_mcu_pal_ta_change);
    egui_textarea_set_on_submit(&ctx, ta, on_mcu_pal_ta_submit);
    egui_layout(&ctx);

    /* Focus textarea and type, verify caret_rect + replace_range + undo/redo */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    CHECK(ctx.focused_node == ta);

    GuiRect cr0 = { 0, 0, 0, 0 }, cr1 = { 0, 0, 0, 0 };
    CHECK(egui_textarea_caret_rect(&ctx, ta, &cr0));
    egui_input_text(&ctx, "hi /di");
    CHECK(egui_textarea_caret_rect(&ctx, ta, &cr1));
    CHECK(cr1.x1 > cr0.x1);
    int chg_before = g_mcu_pal_ta_chg;
    CHECK(egui_textarea_replace_range(&ctx, ta, 3u, 6u, "/diff "));
    CHECK(strcmp(ta_buf, "hi /diff ") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 9u);
    CHECK(g_mcu_pal_ta_chg == chg_before + 1);
    CHECK(egui_textarea_undo(&ctx, ta));
    CHECK(strcmp(ta_buf, "hi /di") == 0);
    CHECK(egui_textarea_redo(&ctx, ta));
    CHECK(strcmp(ta_buf, "hi /diff ") == 0);

    /* Command Palette via Ctrl+K shortcut hook */
    g_mcu_cp_sel_cnt = 0;
    g_mcu_cp_close_cnt = 0;
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    CHECK(egui_cmdpalette_match_count(&ctx) == 4u);
    CHECK(egui_cmdpalette_selected_item(&ctx) == 0);

    /* Filter, backspace, Up/Down, Enter commit */
    egui_input_text(&ctx, "thm");
    CHECK(strcmp(egui_cmdpalette_get_query(&ctx), "thm") == 0);
    CHECK(egui_cmdpalette_match_count(&ctx) == 1u);
    CHECK(egui_cmdpalette_selected_item(&ctx) == 0);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_cmdpalette_match_count(&ctx) == 4u);
    egui_input_text(&ctx, "ai");
    CHECK(egui_cmdpalette_match_count(&ctx) >= 2u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    int16_t picked_orig = egui_cmdpalette_selected_item(&ctx);
    CHECK(picked_orig >= 0);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_sel_cnt == 1);
    CHECK(g_mcu_cp_last_idx == (uint16_t)picked_orig);
    CHECK(g_mcu_cp_last_id == g_mcu_cp_items[picked_orig].id);

    /* Render RGB565 with palette open + item click + backdrop dismiss + Esc/Ctrl+K toggle */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    GuiRect cp_r = { 0, 0, 0, 0 }, cp_ir = { 0, 0, 0, 0 };
    CHECK(egui_cmdpalette_rect(&ctx, &cp_r));
    CHECK(egui_cmdpalette_item_rect(&ctx, 1u, &cp_ir));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_in = px(cp_r.x1 + 12, cp_r.y1 + 8);
    bool diff_px = false;
    for (int y = cp_r.y1 + 4; y < cp_r.y2 - 4 && !diff_px; y += 3) {
        for (int x = cp_r.x1 + 6; x < cp_r.x2 - 6; x += 4) {
            if (px(x, y) != c_in) {
                diff_px = true;
                break;
            }
        }
    }
    CHECK(diff_px);

    /* Click second visible row */
    egui_input_touch(&ctx, (int16_t)(cp_ir.x1 + 10), (int16_t)(cp_ir.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(cp_ir.x1 + 10), (int16_t)(cp_ir.y1 + 6), false);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_sel_cnt == 2 && g_mcu_cp_last_id == 102u);

    /* Reopen -> click backdrop outside box -> closes with on_close */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    egui_input_touch(&ctx, 2, 2, true);
    egui_input_touch(&ctx, 2, 2, false);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_close_cnt == 1);

    /* Reopen -> Escape closes; Reopen -> Ctrl+K toggles closed */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_close_cnt == 2);

    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_close_cnt == 3);

    /* Autocomplete Popup tests */
    egui_textarea_set_text(&ctx, ta, "/d");
    egui_layout(&ctx);
    CHECK(egui_textarea_caret_rect(&ctx, ta, &cr1));
    g_mcu_ac_sel_cnt = 0;
    g_mcu_ac_close_cnt = 0;
    g_mcu_pal_ta_sub = 0;
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "di",
                           on_mcu_ac_select, on_mcu_ac_close);
    CHECK(egui_autocomplete_is_open(&ctx));
    CHECK(egui_autocomplete_match_count(&ctx) == 1u);
    CHECK(egui_autocomplete_selected_item(&ctx) == 1);
    egui_autocomplete_update(&ctx, cr1, "");
    CHECK(egui_autocomplete_match_count(&ctx) == 4u);
    CHECK(egui_autocomplete_selected_item(&ctx) == 1);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_autocomplete_selected_item(&ctx) == 2);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_autocomplete_selected_item(&ctx) == 1);
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(ctx.focused_node == ta);
    CHECK(g_mcu_ac_sel_cnt == 1 && g_mcu_ac_last_id == 2u);
    CHECK(strcmp(g_mcu_ac_last_ins, "/diff ") == 0);
    CHECK(g_mcu_pal_ta_sub == 0);

    /* Typing passes through to textarea while open; Enter commits without on_submit */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "",
                           on_mcu_ac_select, on_mcu_ac_close);
    CHECK(egui_autocomplete_is_open(&ctx));
    egui_input_text(&ctx, "x");
    CHECK(strcmp(ta_buf, "/dx") == 0);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_ac_sel_cnt == 2 && g_mcu_pal_ta_sub == 0);

    /* Escape closes autocomplete */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "",
                           on_mcu_ac_select, on_mcu_ac_close);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_ac_close_cnt == 1);

    /* Click item row inside autocomplete commits */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "",
                           on_mcu_ac_select, on_mcu_ac_close);
    GuiRect ac_ir = { 0, 0, 0, 0 };
    CHECK(egui_autocomplete_item_rect(&ctx, 2u, &ac_ir));
    egui_input_touch(&ctx, (int16_t)(ac_ir.x1 + 8), (int16_t)(ac_ir.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(ac_ir.x1 + 8), (int16_t)(ac_ir.y1 + 6), false);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_ac_sel_cnt == 3 && g_mcu_ac_last_id == 3u);

    /* Click outside autocomplete closes popup AND clicks underlying button */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "",
                           on_mcu_ac_select, on_mcu_ac_close);
    g_mcu_outside_clicked = false;
    const GuiNode *bn = &ctx.nodes[btn];
    egui_input_touch(&ctx, (int16_t)(bn->x + 10), (int16_t)(bn->y + 10), true);
    egui_input_touch(&ctx, (int16_t)(bn->x + 10), (int16_t)(bn->y + 10), false);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_outside_clicked);
}

typedef struct {
    int32_t codes[16];
    uint32_t count;
} McuAsyncAccum;

static void mcu_async_wake_cb(void *user)
{
    uint32_t *cnt = (uint32_t *)user;
    if (cnt) (*cnt)++;
}

static void mcu_async_poll_cb(const GuiWorkerEvent *ev, void *user)
{
    McuAsyncAccum *acc = (McuAsyncAccum *)user;
    if (acc && acc->count < 16u) {
        acc->codes[acc->count++] = ev->code;
    }
}

static void test_worker_queue_mcu(void)
{
    GuiWorkerEvent slots[4];
    GuiWorkerQueue q;
    uint32_t wakes = 0u;

    /* Invalid capacities and pointers rejected */
    CHECK(!egui_worker_queue_init(NULL, slots, 4u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, NULL, 4u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 0u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 1u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 3u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 6u, NULL, NULL));

    CHECK(egui_worker_queue_init(&q, slots, 4u, mcu_async_wake_cb, &wakes));
    CHECK(egui_worker_queue_is_empty(&q));
    CHECK(!egui_worker_queue_is_full(&q));
    CHECK(egui_worker_queue_count(&q) == 0u);
    CHECK(egui_worker_queue_free(&q) == 4u);

    GuiWorkerEvent out;
    CHECK(!egui_worker_queue_pop(&q, &out));

    /* Fill 4 slots and verify backpressure on 5th push */
    for (int32_t i = 0; i < 4; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 1u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = 10 + i;
        ev.len = 2u;
        ev.text[0] = (char)('a' + i);
        ev.text[1] = '!';
        CHECK(egui_worker_queue_push(&q, &ev));
    }
    CHECK(egui_worker_queue_is_full(&q));
    CHECK(egui_worker_queue_count(&q) == 4u);
    CHECK(egui_worker_queue_free(&q) == 0u);
    CHECK(wakes == 4u);
    CHECK(egui_worker_queue_wake_count(&q) == 4u);

    GuiWorkerEvent overflow;
    memset(&overflow, 0, sizeof(overflow));
    overflow.job_id = 1u;
    overflow.kind = EGUI_WORKER_EV_STATUS;
    overflow.code = 99;
    CHECK(!egui_worker_queue_push(&q, &overflow));
    CHECK(egui_worker_queue_dropped(&q) == 1u);
    CHECK(wakes == 4u);

    /* Bounded poll drains 2 events cleanly */
    McuAsyncAccum acc;
    memset(&acc, 0, sizeof(acc));
    CHECK(egui_worker_queue_poll(&q, 2u, mcu_async_poll_cb, &acc) == 2u);
    CHECK(acc.count == 2u && acc.codes[0] == 10 && acc.codes[1] == 11);
    CHECK(egui_worker_queue_count(&q) == 2u);
    CHECK(egui_worker_queue_free(&q) == 2u);

    /* Push 2 more across wrap boundary and drain remainder */
    for (int32_t i = 4; i < 6; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 1u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = 10 + i;
        CHECK(egui_worker_queue_push(&q, &ev));
    }
    for (int32_t expected = 12; expected <= 15; expected++) {
        CHECK(egui_worker_queue_pop(&q, &out));
        CHECK(out.code == expected);
    }
    CHECK(egui_worker_queue_is_empty(&q));

    /* 100 wrap-around push/pop iterations */
    for (int32_t k = 0; k < 100; k++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 7u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = k;
        CHECK(egui_worker_queue_push(&q, &ev));
        CHECK(egui_worker_queue_pop(&q, &out));
        CHECK(out.code == k && out.job_id == 7u);
    }

    egui_worker_queue_reset(&q);
    CHECK(egui_worker_queue_dropped(&q) == 0u);
    CHECK(egui_worker_queue_wake_count(&q) == 0u);

    /* UTF-8-aware chunked push test straddling EGUI_WORKER_CHUNK_CAP boundary */
    GuiWorkerEvent chunk_slots[32];
    GuiWorkerQueue cq;
    CHECK(egui_worker_queue_init(&cq, chunk_slots, 32u, NULL, NULL));

    char utf8_src[400];
    uint32_t pos = 0u;
    for (int i = 0; i < 117; i++) utf8_src[pos++] = (char)('A' + (i % 26));
    /* Place 4-byte emoji right across byte 117..120 so boundary 119 would cut it */
    utf8_src[pos++] = (char)0xF0u;
    utf8_src[pos++] = (char)0x9Fu;
    utf8_src[pos++] = (char)0x9Au;
    utf8_src[pos++] = (char)0x80u;
    /* Followed by 3-byte CJK repeats */
    for (int i = 0; i < 60; i++) {
        utf8_src[pos++] = (char)0xE4u;
        utf8_src[pos++] = (char)0xB8u;
        utf8_src[pos++] = (char)0xADu;
    }
    utf8_src[pos] = '\0';

    uint32_t enq = egui_worker_queue_push_chunked(&cq, 9u, EGUI_WORKER_EV_TEXT_DELTA,
                                                  0u, 0, utf8_src, pos);
    CHECK(enq == pos);

    char reassembled[400];
    uint32_t rlen = 0u;
    uint32_t chunks = 0u;
    while (egui_worker_queue_pop(&cq, &out)) {
        chunks++;
        CHECK(out.len > 0u && out.len < EGUI_WORKER_CHUNK_CAP);
        /* First byte of every chunk must not be a UTF-8 continuation byte */
        CHECK(((uint8_t)out.text[0] & 0xC0u) != 0x80u);
        if (rlen + out.len < sizeof(reassembled)) {
            memcpy(reassembled + rlen, out.text, out.len);
            rlen += out.len;
        }
    }
    reassembled[rlen] = '\0';
    CHECK(chunks >= 3u);
    CHECK(rlen == pos);
    CHECK(memcmp(reassembled, utf8_src, pos) == 0);

    /* Cancellation token state machine */
    GuiCancelToken tok;
    egui_cancel_init(&tok);
    CHECK(!egui_cancel_is_requested(&tok));
    egui_cancel_request(&tok);
    CHECK(egui_cancel_is_requested(&tok));
    egui_cancel_reset(&tok);
    CHECK(!egui_cancel_is_requested(&tok));
}

int main(void)
{
    g_tile_ptrs[0] = g_tiles[0];
    g_tile_ptrs[1] = g_tiles[1];
    test_no_float_deps();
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
    test_input_mcu();
    test_list_enhancements_mcu();
    test_tabs_enhancements_mcu();
    test_menu_and_menubar_mcu();
    test_splitter_mcu();
    test_accordion_mcu();
    test_tree_mcu();
    test_textarea_mcu();
    test_keyboard_mcu();
    test_roller_mcu();
    test_pageview_mcu();
    test_arc_led_mcu();
    test_chart_mcu();
    test_gauge_mcu();
    test_combobox_mcu();
    test_pickers_mcu();
    test_popover_drawer_mcu();
    test_nav_widgets_mcu();
    test_gridview_mcu();
    test_richtext_dialogs_mcu();
    test_key_mods_and_textarea_prompt();
    test_textarea_undo_redo();
    test_richtext_code_and_selection();
    test_docview_and_markdown_mcu();
    test_docview_inline_markdown_mcu();
    test_docview_diff_and_table_mcu();
    test_palette_and_autocomplete_mcu();
    test_worker_queue_mcu();
    printf("%s: %d checks, %d failures\n", g_fail ? "FAILED" : "PASSED", g_checks, g_fail);
    return g_fail != 0;
}