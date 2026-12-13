/*
 * egui_draw.c - tile rendering, rectangle/rounded-rect rasterizer, borders.
 *
 * Two entry points share the rasterizer:
 *   egui_render_frame - every dirty tile, then clears the dirty flag
 *   egui_render_rect  - only the given rect's tiles (used by tests and ports
 *                       that want a deterministic surface)
 * Both write into caller-supplied tile buffers and hand finished tiles to
 * hal.flush_cb, so nothing is ever buffered for the whole screen.
 */
#include "egui.h"

/* ----------------------------------------------------------- HAL helpers */

void egui_hal_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c)
{
    if (r.x1 > r.x2 || r.y1 > r.y2 || !buf) return;
    for (int16_t y = r.y1; y <= r.y2; y++) {
        GuiColor *row = buf + (int32_t)y * stride + r.x1;
        for (int16_t x = r.x1; x <= r.x2; x++) *row++ = c;
    }
}

void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y, GuiColor c)
{
    if (!buf || x1 > x2) return;
    GuiColor *row = buf + (int32_t)y * stride + x1;
    for (int16_t x = x1; x <= x2; x++) *row++ = c;
}

/* ------------------------------------------------------------- geometry */

static bool rect_intersect(GuiRect a, GuiRect b, GuiRect *out)
{
    out->x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    out->y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    out->x2 = a.x2 < b.x2 ? a.x2 : b.x2;
    out->y2 = a.y2 < b.y2 ? a.y2 : b.y2;
    return out->x1 <= out->x2 && out->y1 <= out->y2;
}

/*
 * How many pixels a rounded corner hides on row `dy` (0 = the box's outer
 * row) of a corner with radius `radius`. A pixel is covered when its centre
 * lies inside the circle centred `radius` px in from both edges; everything is
 * done in doubled integer coordinates so pixel centres stay exact.
 */
static int16_t corner_inset(int16_t radius, int16_t dy)
{
    if (radius <= 0 || dy < 0 || dy >= radius) return 0;
    int32_t r2x4 = 4 * (int32_t)radius * radius;
    int32_t v = 2 * (int32_t)(radius - dy) - 1;       /* doubled vertical distance */
    int16_t dx = 0;
    while (dx < radius) {
        int32_t u = 2 * (int32_t)(radius - dx) - 1;   /* doubled horizontal distance */
        if (u * u + v * v <= r2x4) break;
        dx++;
    }
    return dx;
}

/* inset of row y inside a box spanning [top, bottom] with corner radius r */
static int16_t row_inset(int16_t y, int16_t top, int16_t bottom, int16_t r)
{
    int16_t dt = (int16_t)(y - top), db = (int16_t)(bottom - y);
    if (dt < r) return corner_inset(r, dt);
    if (db < r) return corner_inset(r, db);
    return 0;
}

static void fill_run(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                     int16_t lx, int16_t rx, GuiColor c)
{
    if (x2 < lx || x1 > rx) return;
    if (x1 < lx) x1 = lx;
    if (x2 > rx) x2 = rx;
    if (x1 > x2) return;
    egui_hal_draw_hline(buf, stride, x1, x2, y, c);
}

static int16_t clamp_radius(int16_t radius, int16_t bw, int16_t bh)
{
    int16_t max_r = (int16_t)((bw < bh ? bw : bh) / 2);
    if (radius > max_r) radius = max_r;
    return radius < 0 ? 0 : radius;
}

/* Software rounded-rectangle fill. Everything is tile-local: `clip` bounds the
 * writes, `box` is the node's full border box. */
static void fill_rounded_rect(GuiColor *buf, int16_t stride, GuiRect clip, GuiRect box,
                              int16_t radius, GuiColor c)
{
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2) return;
    radius = clamp_radius(radius, (int16_t)(box.x2 - box.x1 + 1), (int16_t)(box.y2 - box.y1 + 1));
    for (int16_t y = clip.y1; y <= clip.y2; y++) {
        int16_t inset = row_inset(y, box.y1, box.y2, radius);
        fill_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(box.x1 + inset),
                 (int16_t)(box.x2 - inset), c);
    }
}

/* Border ring: the outer rounded box minus the inner one (inset by bw, radius
 * shrunk by bw), so the stroke follows the corners instead of squaring them. */
static void fill_rounded_ring(GuiColor *buf, int16_t stride, GuiRect clip, GuiRect box,
                              int16_t radius, int16_t bw, GuiColor c)
{
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2 || bw <= 0) return;
    radius = clamp_radius(radius, (int16_t)(box.x2 - box.x1 + 1), (int16_t)(box.y2 - box.y1 + 1));
    GuiRect in = { (int16_t)(box.x1 + bw), (int16_t)(box.y1 + bw),
                   (int16_t)(box.x2 - bw), (int16_t)(box.y2 - bw) };
    int16_t in_r = (int16_t)(radius - bw);
    if (in_r < 0) in_r = 0;
    for (int16_t y = clip.y1; y <= clip.y2; y++) {
        int16_t o = row_inset(y, box.y1, box.y2, radius);
        int16_t ol = (int16_t)(box.x1 + o), orr = (int16_t)(box.x2 - o);
        if (in.x1 > in.x2 || y < in.y1 || y > in.y2) { /* top/bottom band: full run */
            fill_run(buf, stride, clip.x1, clip.x2, y, ol, orr, c);
            continue;
        }
        int16_t i = row_inset(y, in.y1, in.y2, in_r);
        int16_t il = (int16_t)(in.x1 + i), ir = (int16_t)(in.x2 - i);
        fill_run(buf, stride, clip.x1, clip.x2, y, ol, (int16_t)(il - 1), c);
        fill_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(ir + 1), orr, c);
    }
}

/* -------------------------------------------------------------- painting */

static GuiRect to_local(GuiRect r, const GuiRect *tile)
{
    GuiRect o = { (int16_t)(r.x1 - tile->x1), (int16_t)(r.y1 - tile->y1),
                  (int16_t)(r.x2 - tile->x1), (int16_t)(r.y2 - tile->y1) };
    return o;
}

static void paint_background(GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *clip,
                             const GuiRect *box, const CssComputed *st, const GuiRect *tile)
{
    GuiHal *hal = &ctx->hal;
    GuiRect r = to_local(*clip, tile);
    if (st->radius == 0 && hal->fill_rect_cb) {
        hal->fill_rect_cb(buf, stride, &r, st->bg_color);
    } else if (st->radius == 0) {
        egui_hal_fill_rect(buf, stride, r, st->bg_color);
    } else {
        fill_rounded_rect(buf, stride, r, to_local(*box, tile), st->radius, st->bg_color);
    }
}

static void paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip,
                         const GuiRect *box, const CssComputed *st, const GuiRect *tile)
{
    if (st->border_w == 0) return;
    fill_rounded_ring(buf, stride, to_local(*clip, tile), to_local(*box, tile),
                      st->radius, st->border_w, st->border_color);
}

static void paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return; /* hidden (display:none) or unsized */
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiRect clip;
    bool visible = rect_intersect(nb, tile, &clip);

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return;

    if (visible) {
        if (st.has_bg) paint_background(ctx, buf, stride, &clip, &nb, &st, &tile);
        if (st.border_w) paint_border(buf, stride, &clip, &nb, &st, &tile);
        if (n->text) egui_paint_text(buf, stride, &tile, &clip, n, &st, ctx->font);
    }

    /* in-flow children first, then absolutely positioned overlays on top */
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display != 1 && cst.position != POS_ABSOLUTE) paint_node(ctx, c, tile, buf, stride);
    }
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display != 1 && cst.position == POS_ABSOLUTE) paint_node(ctx, c, tile, buf, stride);
    }
}

void egui_render_rect(GuiCtx *ctx, GuiRect r, GuiColor *tile_bufs[2])
{
    if (ctx->root == EGUI_NULL_IDX) return;
    if (ctx->relayout) egui_layout(ctx);
    if (r.x1 < 0) r.x1 = 0;
    if (r.y1 < 0) r.y1 = 0;
    if (r.x2 >= ctx->hal.screen_w) r.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (r.y2 >= ctx->hal.screen_h) r.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (r.x1 > r.x2 || r.y1 > r.y2) return;

    const GuiNode *rnode = &ctx->nodes[ctx->root];
    CssComputed root_st;
    egui_resolve_style(ctx, rnode, &root_st);
    bool root_opaque_full = (root_st.display == 0 && root_st.has_bg && root_st.radius == 0 &&
                             rnode->x <= r.x1 && rnode->y <= r.y1 &&
                             rnode->x + rnode->w - 1 >= r.x2 && rnode->y + rnode->h - 1 >= r.y2);

    int16_t stride = (int16_t)(r.x2 - r.x1 + 1);
    int buf_idx = 0;
    for (int16_t ty = r.y1; ty <= r.y2; ty += EGUI_TILE_H) {
        int16_t ty2 = (int16_t)(ty + EGUI_TILE_H - 1);
        if (ty2 > r.y2) ty2 = r.y2;
        GuiRect tile = { r.x1, ty, r.x2, ty2 };
        if (!root_opaque_full) {
            GuiRect local_tile = { 0, 0, (int16_t)(stride - 1), (int16_t)(ty2 - ty) };
            egui_hal_fill_rect(tile_bufs[buf_idx], stride, local_tile, 0x0000u);
        }
        paint_node(ctx, ctx->root, tile, tile_bufs[buf_idx], stride);
        ctx->hal.flush_cb(&tile, tile_bufs[buf_idx]);
        buf_idx ^= 1;
    }
}

void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2])
{
    if (ctx->relayout && ctx->root != EGUI_NULL_IDX) {
        /* geometry may move anywhere: the pre-layout dirty rect cannot know
         * where nodes used to be, so repaint the whole screen once. */
        egui_layout(ctx);
        egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                         (int16_t)(ctx->hal.screen_h - 1) });
    }
    if (!ctx->has_dirty) return;
    GuiRect d = ctx->dirty_rect;
    egui_render_rect(ctx, d, tile_bufs);
    ctx->has_dirty = false;
}