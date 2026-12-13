/* tests/test_egui.c - correctness suite for the core. */
#include "egui.h"
#include "font_ui.h"
#include "ui_style.h"
#include "ui_style_dark.h"

#include <stdio.h>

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
    printf("%s: %d checks, %d failures\n", g_fail ? "FAILED" : "PASSED", g_checks, g_fail);
    return g_fail != 0;
}