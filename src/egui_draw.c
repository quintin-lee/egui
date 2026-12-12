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
 * Integer midpoint circle: how far the corner arc has moved inwards at row dy.
 * Returns the x offset (0..radius) of the run start relative to the box edge.
 */
static int16_t corner_offset(int16_t radius, int16_t dy)
{
    if (radius <= 0) return 0;
    if (dy >= radius) return radius;
    int32_t dx = (int32_t)radius - 1;
    /* walk down from the widest point; 8 rows max for radius <= 255 */
    for (;;) {
        int32_t sq = dx * dx + (int32_t)dy * dy;
        if (sq >= (int32_t)radius * radius) break;
        if (dx == 0) break;
        dx--;
    }
    int32_t d = dx * dx + (int32_t)dy * dy;
    int32_t r2 = (int32_t)radius * radius;
    if (dx + 1 <= radius - 1) {
        int32_t d2 = (dx + 1) * (dx + 1) + (int32_t)dy * dy;
        if (d2 - r2 > r2 - d) dx++; /* snap to the nearer column */
    }
    return (int16_t)dx;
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

/* software rounded-rectangle fill, clipped to the tile-local rect r.  bw/bh are
 * the node's full box size; r is already expressed in tile-local pixels. */
static void fill_rounded_rect(GuiColor *buf, int16_t stride, GuiRect r, int16_t bw, int16_t bh,
                              int16_t radius, GuiColor c, int16_t ox, int16_t oy)
{
    if (r.x1 > r.x2 || r.y1 > r.y2) return;
    int16_t max_r = (int16_t)((bw < bh ? bw : bh) / 2);
    if (radius > max_r) radius = max_r;

    /* left/top/right/bottom are the node's own box expressed tile-locally */
    int16_t left = ox, top = oy;
    int16_t right = (int16_t)(ox + bw - 1), bottom = (int16_t)(oy + bh - 1);

    for (int16_t y = r.y1; y <= r.y2; y++) {
        int16_t dy_t = (int16_t)(y - top);              /* distance from top edge */
        int16_t dy_b = (int16_t)(bottom - y);           /* distance from bottom edge */
        int16_t inset = 0;
        if (radius > 0 && dy_t >= 0 && dy_t < radius) {
            inset = (int16_t)(radius - corner_offset(radius, dy_t));
        } else if (radius > 0 && dy_b >= 0 && dy_b < radius) {
            inset = (int16_t)(radius - corner_offset(radius, dy_b));
        }
        int16_t lx = (int16_t)(left + inset);
        int16_t rx = (int16_t)(right - inset);
        fill_run(buf, stride, r.x1, r.x2, y, lx, rx, c);
    }
}

/* -------------------------------------------------------------- painting */

static void paint_background(GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *clip,
                             const GuiNode *n, const CssComputed *st, const GuiRect *tile)
{
    GuiHal *hal = &ctx->hal;
    /* tile-local: the painters address buf + y*stride + x */
    /* node origin expressed in tile-local pixels (the painters' space) */
    int16_t ox = (int16_t)(n->x - tile->x1);
    int16_t oy = (int16_t)(n->y - tile->y1);
    GuiRect r = { (int16_t)(clip->x1 - tile->x1), (int16_t)(clip->y1 - tile->y1),
                  (int16_t)(clip->x2 - tile->x1), (int16_t)(clip->y2 - tile->y1) };
    if (hal->fill_rect_cb && st->radius == 0) {
        hal->fill_rect_cb(buf, stride, &r, st->bg_color);
    } else if (st->radius == 0) {
        egui_hal_fill_rect(buf, stride, r, st->bg_color);
    } else {
        fill_rounded_rect(buf, stride, r, n->w, n->h, st->radius, st->bg_color, ox, oy);
    }
}

static void paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip,
                         const GuiNode *n, const CssComputed *st, const GuiRect *tile)
{
    if (st->border_w == 0) return;
    int16_t w = st->border_w;
    GuiRect edge = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiRect c;
    if (!rect_intersect(edge, *clip, &c)) return;
    GuiColor col = st->border_color;
    /* convert to tile-local once; every primitive below addresses buf directly */
    c.x1 = (int16_t)(c.x1 - tile->x1);
    c.y1 = (int16_t)(c.y1 - tile->y1);
    c.x2 = (int16_t)(c.x2 - tile->x1);
    c.y2 = (int16_t)(c.y2 - tile->y1);

    /* straight segments only: rounded corners keep the diagonal un-fillable in
     * the integer-only subset, which the spec accepts. */
    for (int16_t y = c.y1; y <= c.y2; y++) {
        bool top = (y >= edge.y1 && y < edge.y1 + w);
        bool bot = (y <= edge.y2 && y > edge.y2 - w);
        if (!top && !bot) continue;
        /* every painter works in tile-local coordinates; clip is already the
         * intersection, so converting both axes keeps the fill inside `buf`. */
        int16_t inset = (y == c.y1 && st->radius > 0) ? st->radius : 0;
        int16_t x1 = (int16_t)(c.x1 + inset);
        int16_t x2 = (int16_t)(c.x2 - inset);
        egui_hal_draw_hline(buf, stride, x1, x2, y, col);
    }
    for (int16_t x = c.x1; x <= c.x2; x++) {
        bool lft = (x >= edge.x1 && x < edge.x1 + w);
        bool rgt = (x <= edge.x2 && x > edge.x2 - w);
        if (!lft && !rgt) continue;
        for (int16_t y = c.y1; y <= c.y2; y++) {
            if (y >= edge.y1 + w && y <= edge.y2 - w) continue;
            GuiColor *px = buf + (int32_t)y * stride + x;
            *px = col;
        }
    }
}

static void paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    GuiNode *n = &ctx->nodes[idx];
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiRect clip;
    if (!rect_intersect(nb, tile, &clip)) return;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return;

    if (st.has_bg) paint_background(ctx, buf, stride, &clip, n, &st, &tile);
    if (st.border_w) paint_border(buf, stride, &clip, n, &st, &tile);
    if (n->text) egui_paint_text(buf, stride, &clip, n, &st, ctx->font);

    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        paint_node(ctx, c, tile, buf, stride);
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

    int16_t stride = (int16_t)(r.x2 - r.x1 + 1);
    int buf_idx = 0;
    for (int16_t ty = r.y1; ty <= r.y2; ty += EGUI_TILE_H) {
        int16_t ty2 = (int16_t)(ty + EGUI_TILE_H - 1);
        if (ty2 > r.y2) ty2 = r.y2;
        GuiRect tile = { r.x1, ty, r.x2, ty2 };
        paint_node(ctx, ctx->root, tile, tile_bufs[buf_idx], stride);
        ctx->hal.flush_cb(&tile, tile_bufs[buf_idx]);
        buf_idx ^= 1;
    }
}

void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2])
{
    if (!ctx->has_dirty) return;
    GuiRect d = ctx->dirty_rect;
    egui_render_rect(ctx, d, tile_bufs);
    ctx->has_dirty = false;
}