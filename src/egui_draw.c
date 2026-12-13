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
#include "egui_internal.h"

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

#if EGUI_COLOR_DEPTH != 32
static uint16_t blend_rgb565(uint16_t dst, uint16_t src, uint8_t a)
{
    if (a == 0u) return dst;
    if (a == 255u) return src;
    uint32_t dr = (uint32_t)((dst >> 11) & 0x1Fu);
    uint32_t dg = (uint32_t)((dst >> 5) & 0x3Fu);
    uint32_t db = (uint32_t)(dst & 0x1Fu);
    uint32_t sr = (uint32_t)((src >> 11) & 0x1Fu);
    uint32_t sg = (uint32_t)((src >> 5) & 0x3Fu);
    uint32_t sb = (uint32_t)(src & 0x1Fu);
    uint32_t inv = 255u - (uint32_t)a;
    uint32_t r = (sr * (uint32_t)a + dr * inv + 127u) / 255u;
    uint32_t g = (sg * (uint32_t)a + dg * inv + 127u) / 255u;
    uint32_t b = (sb * (uint32_t)a + db * inv + 127u) / 255u;
    return (uint16_t)((r << 11) | (g << 5) | b);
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
#endif

static void fill_run(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                     int16_t lx, int16_t rx, GuiColor c)
{
    if (x2 < lx || x1 > rx) return;
    if (x1 < lx) x1 = lx;
    if (x2 > rx) x2 = rx;
    if (x1 > x2) return;
    egui_hal_draw_hline(buf, stride, x1, x2, y, c);
}

#if EGUI_COLOR_DEPTH == 32
static GuiColor blend_argb(GuiColor dst, GuiColor src, uint8_t cov)
{
    uint32_t src_a = (src >> 24) & 0xFFu;
    uint32_t eff_a = (src_a * (uint32_t)cov + 127u) / 255u;
    if (eff_a == 0u) return dst;
    if (eff_a >= 255u) return src | 0xFF000000u;
    uint32_t inv_a = 255u - eff_a;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    uint32_t r = (sr * eff_a + dr * inv_a + 127u) / 255u;
    uint32_t g = (sg * eff_a + dg * inv_a + 127u) / 255u;
    uint32_t b = (sb * eff_a + db * inv_a + 127u) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void blend_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                        GuiColor c)
{
    uint32_t a = (c >> 24) & 0xFFu;
    if (!buf || x1 > x2 || a == 0u) return;
    if (a == 255u) {
        egui_hal_draw_hline(buf, stride, x1, x2, y, c);
        return;
    }
    GuiColor *row = buf + (int32_t)y * stride;
    for (int16_t x = x1; x <= x2; x++) row[x] = blend_argb(row[x], c, 255u);
}

static void blend_run(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                      int16_t lx, int16_t rx, GuiColor c)
{
    if (x2 < lx || x1 > rx) return;
    if (x1 < lx) x1 = lx;
    if (x2 > rx) x2 = rx;
    blend_hline(buf, stride, x1, x2, y, c);
}

static void blend_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c)
{
    uint32_t a = (c >> 24) & 0xFFu;
    if (r.x1 > r.x2 || r.y1 > r.y2 || !buf || a == 0u) return;
    if (a == 255u) {
        egui_hal_fill_rect(buf, stride, r, c);
        return;
    }
    for (int16_t y = r.y1; y <= r.y2; y++) blend_hline(buf, stride, r.x1, r.x2, y, c);
}

static bool subpixel_in_rrect(int32_t px8, int32_t py8, int32_t w8, int32_t h8, int32_t r8)
{
    if (px8 < 0 || px8 > w8 || py8 < 0 || py8 > h8) return false;
    if (r8 <= 0) return true;
    int32_t dx8 = (px8 < r8) ? (r8 - px8) : (px8 > w8 - r8 ? px8 - (w8 - r8) : 0);
    int32_t dy8 = (py8 < r8) ? (r8 - py8) : (py8 > h8 - r8 ? py8 - (h8 - r8) : 0);
    if (dx8 > 0 && dy8 > 0) return dx8 * dx8 + dy8 * dy8 <= r8 * r8;
    return true;
}

static uint8_t rrect_pixel_cov(int16_t lx, int16_t ly, int32_t w8, int32_t h8, int32_t r8)
{
    int32_t hits = 0;
    int32_t bx8 = (int32_t)lx * 8;
    int32_t by8 = (int32_t)ly * 8;
    for (int32_t sy = 0; sy < 4; sy++) {
        int32_t py8 = by8 + 2 * sy + 1;
        for (int32_t sx = 0; sx < 4; sx++) {
            if (subpixel_in_rrect(bx8 + 2 * sx + 1, py8, w8, h8, r8)) hits++;
        }
    }
    return (uint8_t)((hits * 255 + 8) / 16);
}

static uint8_t rring_pixel_cov(int16_t lx, int16_t ly, int32_t w8, int32_t h8, int32_t r8,
                               int32_t bw8, int32_t iw8, int32_t ih8, int32_t ir8)
{
    int32_t hits = 0;
    int32_t bx8 = (int32_t)lx * 8;
    int32_t by8 = (int32_t)ly * 8;
    bool has_in = (iw8 > 0 && ih8 > 0);
    for (int32_t sy = 0; sy < 4; sy++) {
        int32_t py8 = by8 + 2 * sy + 1;
        for (int32_t sx = 0; sx < 4; sx++) {
            int32_t px8 = bx8 + 2 * sx + 1;
            if (subpixel_in_rrect(px8, py8, w8, h8, r8) &&
                (!has_in || !subpixel_in_rrect(px8 - bw8, py8 - bw8, iw8, ih8, ir8))) {
                hits++;
            }
        }
    }
    return (uint8_t)((hits * 255 + 8) / 16);
}
#endif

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
    int16_t bw = (int16_t)(box.x2 - box.x1 + 1);
    int16_t bh = (int16_t)(box.y2 - box.y1 + 1);
    radius = clamp_radius(radius, bw, bh);
#if EGUI_COLOR_DEPTH == 32
    if (((c >> 24) & 0xFFu) == 0u) return;
    int32_t w8 = (int32_t)bw * 8, h8 = (int32_t)bh * 8, r8 = (int32_t)radius * 8;
    int16_t lc_end = (int16_t)(box.x1 + radius - 1);
    int16_t rc_beg = (int16_t)(box.x2 - radius + 1);
    for (int16_t y = clip.y1; y <= clip.y2; y++) {
        bool in_corner_y = (y < box.y1 + radius) || (y > box.y2 - radius);
        if (!in_corner_y) {
            blend_run(buf, stride, clip.x1, clip.x2, y, box.x1, box.x2, c);
            continue;
        }
        GuiColor *row = buf + (int32_t)y * stride;
        int16_t ly = (int16_t)(y - box.y1);
        int16_t lx_end = clip.x2 < lc_end ? clip.x2 : lc_end;
        for (int16_t x = clip.x1 > box.x1 ? clip.x1 : box.x1; x <= lx_end; x++) {
            uint8_t cov = rrect_pixel_cov((int16_t)(x - box.x1), ly, w8, h8, r8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
        blend_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(box.x1 + radius),
                  (int16_t)(box.x2 - radius), c);
        int16_t rx_beg = clip.x1 > rc_beg ? clip.x1 : rc_beg;
        int16_t rx_end = clip.x2 < box.x2 ? clip.x2 : box.x2;
        if (rx_beg <= lc_end) rx_beg = (int16_t)(lc_end + 1);
        for (int16_t x = rx_beg; x <= rx_end; x++) {
            uint8_t cov = rrect_pixel_cov((int16_t)(x - box.x1), ly, w8, h8, r8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
    }
#else
    for (int16_t y = clip.y1; y <= clip.y2; y++) {
        int16_t inset = row_inset(y, box.y1, box.y2, radius);
        fill_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(box.x1 + inset),
                 (int16_t)(box.x2 - inset), c);
    }
#endif
}

/* Border ring: the outer rounded box minus the inner one (inset by bw, radius
 * shrunk by bw), so the stroke follows the corners instead of squaring them. */
static void fill_rounded_ring(GuiColor *buf, int16_t stride, GuiRect clip, GuiRect box,
                              int16_t radius, int16_t bw, GuiColor c)
{
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2 || bw <= 0) return;
    int16_t box_w = (int16_t)(box.x2 - box.x1 + 1);
    int16_t box_h = (int16_t)(box.y2 - box.y1 + 1);
    radius = clamp_radius(radius, box_w, box_h);
    GuiRect in = { (int16_t)(box.x1 + bw), (int16_t)(box.y1 + bw),
                   (int16_t)(box.x2 - bw), (int16_t)(box.y2 - bw) };
    int16_t in_r = (int16_t)(radius - bw);
    if (in_r < 0) in_r = 0;
#if EGUI_COLOR_DEPTH == 32
    if (((c >> 24) & 0xFFu) == 0u) return;
    if (radius == 0 && ((c >> 24) & 0xFFu) == 0xFFu) {
        /* fast crisp path when radius is 0 */
        for (int16_t y = clip.y1; y <= clip.y2; y++) {
            if (in.x1 > in.x2 || y < in.y1 || y > in.y2) {
                fill_run(buf, stride, clip.x1, clip.x2, y, box.x1, box.x2, c);
            } else {
                fill_run(buf, stride, clip.x1, clip.x2, y, box.x1, (int16_t)(in.x1 - 1), c);
                fill_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(in.x2 + 1), box.x2, c);
            }
        }
        return;
    }
    int32_t w8 = (int32_t)box_w * 8, h8 = (int32_t)box_h * 8, r8 = (int32_t)radius * 8;
    int32_t bw8 = (int32_t)bw * 8;
    int32_t iw8 = w8 - 2 * bw8, ih8 = h8 - 2 * bw8, ir8 = (int32_t)in_r * 8;
    int16_t cspan = radius > bw ? radius : bw;
    for (int16_t y = clip.y1; y <= clip.y2; y++) {
        bool top_bot_band = (in.x1 > in.x2 || y < in.y1 || y > in.y2);
        bool in_corner_y = (y < box.y1 + cspan) || (y > box.y2 - cspan);
        if (!in_corner_y) {
            if (top_bot_band) {
                blend_run(buf, stride, clip.x1, clip.x2, y, box.x1, box.x2, c);
            } else {
                blend_run(buf, stride, clip.x1, clip.x2, y, box.x1, (int16_t)(in.x1 - 1), c);
                blend_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(in.x2 + 1), box.x2, c);
            }
            continue;
        }
        GuiColor *row = buf + (int32_t)y * stride;
        int16_t ly = (int16_t)(y - box.y1);
        int16_t lc_end = (int16_t)(box.x1 + cspan - 1);
        int16_t rc_beg = (int16_t)(box.x2 - cspan + 1);
        int16_t lx_beg = clip.x1 > box.x1 ? clip.x1 : box.x1;
        int16_t lx_end = clip.x2 < lc_end ? clip.x2 : lc_end;
        for (int16_t x = lx_beg; x <= lx_end; x++) {
            uint8_t cov = rring_pixel_cov((int16_t)(x - box.x1), ly, w8, h8, r8,
                                          bw8, iw8, ih8, ir8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
        if (top_bot_band) {
            blend_run(buf, stride, clip.x1, clip.x2, y, (int16_t)(box.x1 + cspan),
                      (int16_t)(box.x2 - cspan), c);
        }
        int16_t rx_beg = clip.x1 > rc_beg ? clip.x1 : rc_beg;
        int16_t rx_end = clip.x2 < box.x2 ? clip.x2 : box.x2;
        if (rx_beg <= lc_end) rx_beg = (int16_t)(lc_end + 1);
        for (int16_t x = rx_beg; x <= rx_end; x++) {
            uint8_t cov = rring_pixel_cov((int16_t)(x - box.x1), ly, w8, h8, r8,
                                          bw8, iw8, ih8, ir8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
    }
#else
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
#endif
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
#if EGUI_COLOR_DEPTH == 32
    uint32_t alpha = (st->bg_color >> 24) & 0xFFu;
    if (alpha == 0u) return;
    if (st->radius == 0) {
        if (alpha == 255u && hal->fill_rect_cb) {
            hal->fill_rect_cb(buf, stride, &r, st->bg_color);
        } else {
            blend_fill_rect(buf, stride, r, st->bg_color);
        }
    } else {
        fill_rounded_rect(buf, stride, r, to_local(*box, tile), st->radius, st->bg_color);
    }
#else
    if (st->radius == 0 && hal->fill_rect_cb) {
        hal->fill_rect_cb(buf, stride, &r, st->bg_color);
    } else if (st->radius == 0) {
        egui_hal_fill_rect(buf, stride, r, st->bg_color);
    } else {
        fill_rounded_rect(buf, stride, r, to_local(*box, tile), st->radius, st->bg_color);
    }
#endif
}

static void paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip,
                         const GuiRect *box, const CssComputed *st, const GuiRect *tile)
{
    if (st->border_w == 0) return;
    fill_rounded_ring(buf, stride, to_local(*clip, tile), to_local(*box, tile),
                      st->radius, st->border_w, st->border_color);
}

static void draw_box_with_border(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                 const GuiRect *clip, GuiRect box, int16_t radius,
                                 GuiColor fill_c, bool draw_fill, int16_t bw, GuiColor border_c)
{
    GuiRect c;
    if (!rect_intersect(box, *clip, &c)) return;
    if (draw_fill) {
#if EGUI_COLOR_DEPTH == 32
        if (radius == 0) blend_fill_rect(buf, stride, to_local(c, tile), fill_c);
        else fill_rounded_rect(buf, stride, to_local(c, tile), to_local(box, tile), radius, fill_c);
#else
        if (radius == 0) egui_hal_fill_rect(buf, stride, to_local(c, tile), fill_c);
        else fill_rounded_rect(buf, stride, to_local(c, tile), to_local(box, tile), radius, fill_c);
#endif
    }
    if (bw > 0) {
        fill_rounded_ring(buf, stride, to_local(c, tile), to_local(box, tile), radius, bw, border_c);
    }
}

static void put_px_clipped(GuiColor *buf, int16_t stride, const GuiRect *tile,
                           const GuiRect *clip, int16_t x, int16_t y, GuiColor c)
{
    if (x < clip->x1 || x > clip->x2 || y < clip->y1 || y > clip->y2) return;
    GuiColor *dst = buf + (int32_t)(y - tile->y1) * stride + (x - tile->x1);
#if EGUI_COLOR_DEPTH == 32
    *dst = blend_argb(*dst, c, 255u);
#else
    *dst = c;
#endif
}

#if EGUI_COLOR_DEPTH == 32
static void put_px_cov(GuiColor *buf, int16_t stride, const GuiRect *tile,
                       const GuiRect *clip, int16_t x, int16_t y, GuiColor c, uint8_t cov)
{
    if (cov == 0u || x < clip->x1 || x > clip->x2 || y < clip->y1 || y > clip->y2) return;
    GuiColor *dst = buf + (int32_t)(y - tile->y1) * stride + (x - tile->x1);
    *dst = blend_argb(*dst, c, cov);
}
#endif

static void draw_disk(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t r, GuiColor c)
{
    if (r <= 0) {
        put_px_clipped(buf, stride, tile, clip, cx, cy, c);
        return;
    }
    int16_t x1 = (int16_t)(cx - r);
    int16_t y1 = (int16_t)(cy - r);
    int16_t x2 = (int16_t)(cx + r);
    int16_t y2 = (int16_t)(cy + r);
    if (x1 < clip->x1) x1 = clip->x1;
    if (y1 < clip->y1) y1 = clip->y1;
    if (x2 > clip->x2) x2 = clip->x2;
    if (y2 > clip->y2) y2 = clip->y2;
    int32_t r2 = (int32_t)r * r;
    for (int16_t y = y1; y <= y2; y++) {
        int32_t dy = (int32_t)y - cy;
        for (int16_t x = x1; x <= x2; x++) {
            int32_t dx = (int32_t)x - cx;
            if (dx * dx + dy * dy <= r2) {
                put_px_clipped(buf, stride, tile, clip, x, y, c);
            }
        }
    }
}

void egui_draw_rect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    GuiRect r, GuiColor color)
{
    if (!buf || !tile || !clip) return;
    GuiRect c;
    if (!rect_intersect(r, *clip, &c) || !rect_intersect(c, *tile, &c)) return;
#if EGUI_COLOR_DEPTH == 32
    blend_fill_rect(buf, stride, to_local(c, tile), color);
#else
    egui_hal_fill_rect(buf, stride, to_local(c, tile), color);
#endif
}

void egui_draw_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     GuiRect r, uint8_t radius, GuiColor color)
{
    if (!buf || !tile || !clip) return;
    GuiRect c;
    if (!rect_intersect(r, *clip, &c) || !rect_intersect(c, *tile, &c)) return;
    if (radius == 0u) {
        egui_draw_rect(buf, stride, tile, &c, r, color);
        return;
    }
    fill_rounded_rect(buf, stride, to_local(c, tile), to_local(r, tile), (int16_t)radius, color);
}

void egui_draw_rrect_border(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            GuiRect r, uint8_t radius, uint8_t border_w, GuiColor color)
{
    if (!buf || !tile || !clip || border_w == 0u) return;
    GuiRect c;
    if (!rect_intersect(r, *clip, &c) || !rect_intersect(c, *tile, &c)) return;
    fill_rounded_ring(buf, stride, to_local(c, tile), to_local(r, tile), (int16_t)radius,
                      (int16_t)border_w, color);
}

void egui_draw_line(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t thickness,
                    GuiColor color)
{
    if (!buf || !tile || !clip || thickness == 0u) return;
    GuiRect eff;
    if (!rect_intersect(*clip, *tile, &eff)) return;

    int16_t r_brush = (thickness > 1u) ? (int16_t)(thickness / 2u) : 0;
    int32_t dx = (x1 >= x0) ? ((int32_t)x1 - x0) : ((int32_t)x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = (y1 >= y0) ? -((int32_t)y1 - y0) : -((int32_t)y0 - y1);
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;
    int32_t cx = x0, cy = y0;

    for (;;) {
        if (r_brush == 0) {
            put_px_clipped(buf, stride, tile, &eff, (int16_t)cx, (int16_t)cy, color);
        } else {
            draw_disk(buf, stride, tile, &eff, (int16_t)cx, (int16_t)cy, r_brush, color);
        }
        if (cx == x1 && cy == y1) break;
        int32_t e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            cx += sx;
        }
        if (e2 <= dx) {
            err += dx;
            cy += sy;
        }
    }
}

void egui_draw_circle(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t radius, GuiColor color, bool filled)
{
    if (!buf || !tile || !clip || radius < 0) return;
    GuiRect eff;
    if (!rect_intersect(*clip, *tile, &eff)) return;

    int16_t x1 = (int16_t)(cx - radius);
    int16_t y1 = (int16_t)(cy - radius);
    int16_t x2 = (int16_t)(cx + radius);
    int16_t y2 = (int16_t)(cy + radius);
    if (x1 < eff.x1) x1 = eff.x1;
    if (y1 < eff.y1) y1 = eff.y1;
    if (x2 > eff.x2) x2 = eff.x2;
    if (y2 > eff.y2) y2 = eff.y2;
    if (x1 > x2 || y1 > y2) return;

#if EGUI_COLOR_DEPTH == 32
    int32_t r8 = (int32_t)radius * 8 + 4;
    int32_t r2 = r8 * r8;
    int32_t ir8 = (radius > 0) ? ((int32_t)(radius - 1) * 8 + 4) : 0;
    int32_t ir2 = ir8 * ir8;
    for (int16_t y = y1; y <= y2; y++) {
        int32_t by8 = ((int32_t)y - cy) * 8;
        for (int16_t x = x1; x <= x2; x++) {
            int32_t bx8 = ((int32_t)x - cx) * 8;
            int32_t hits = 0;
            for (int32_t sy = 0; sy < 4; sy++) {
                int32_t dy8 = by8 + 2 * sy - 3;
                for (int32_t sx = 0; sx < 4; sx++) {
                    int32_t dx8 = bx8 + 2 * sx - 3;
                    int32_t d2 = dx8 * dx8 + dy8 * dy8;
                    if (d2 <= r2 && (filled || radius == 0 || d2 > ir2)) hits++;
                }
            }
            if (hits > 0) {
                uint8_t cov = (uint8_t)((hits * 255 + 8) / 16);
                put_px_cov(buf, stride, tile, &eff, x, y, color, cov);
            }
        }
    }
#else
    int32_t r2 = (int32_t)radius * radius;
    int32_t ir = (radius > 0) ? (int32_t)(radius - 1) : 0;
    int32_t ir2 = ir * ir;
    for (int16_t y = y1; y <= y2; y++) {
        int32_t dy = (int32_t)y - cy;
        for (int16_t x = x1; x <= x2; x++) {
            int32_t dx = (int32_t)x - cx;
            int32_t d2 = dx * dx + dy * dy;
            if (d2 <= r2 && (filled || radius == 0 || d2 > ir2)) {
                put_px_clipped(buf, stride, tile, &eff, x, y, color);
            }
        }
    }
#endif
}

static int32_t sin_q12(int32_t deg)
{
    static const int16_t k_sin_q12[91] = {
           0,   71,  143,  214,  286,  357,  428,  499,  570,  641,
         711,  782,  852,  921,  991, 1060, 1129, 1198, 1266, 1334,
        1401, 1468, 1534, 1600, 1666, 1731, 1796, 1860, 1923, 1986,
        2048, 2110, 2171, 2231, 2290, 2349, 2408, 2465, 2522, 2578,
        2633, 2687, 2741, 2793, 2845, 2896, 2946, 2996, 3044, 3091,
        3138, 3183, 3228, 3271, 3314, 3355, 3396, 3435, 3474, 3511,
        3547, 3582, 3617, 3650, 3681, 3712, 3742, 3770, 3798, 3824,
        3849, 3873, 3896, 3917, 3937, 3956, 3974, 3991, 4006, 4021,
        4034, 4046, 4056, 4065, 4074, 4080, 4086, 4090, 4094, 4095,
        4096
    };
    deg %= 360;
    if (deg < 0) deg += 360;
    if (deg <= 90) return k_sin_q12[deg];
    if (deg <= 180) return k_sin_q12[180 - deg];
    if (deg <= 270) return -k_sin_q12[deg - 180];
    return -k_sin_q12[360 - deg];
}

static int32_t cos_q12(int32_t deg)
{
    return sin_q12(deg + 90);
}

static void arc_pt(int16_t cx, int16_t cy, int16_t r, int32_t deg, int16_t *ox, int16_t *oy)
{
    int32_t cv = cos_q12(deg);
    int32_t sv = sin_q12(deg);
    int32_t dx = ((int32_t)r * cv + (cv >= 0 ? 2048 : -2048)) / 4096;
    int32_t dy = ((int32_t)r * sv + (sv >= 0 ? 2048 : -2048)) / 4096;
    *ox = (int16_t)(cx + dx);
    *oy = (int16_t)(cy + dy);
}

void egui__arc_pt(int16_t cx, int16_t cy, int16_t r, int32_t deg, int16_t *ox, int16_t *oy)
{
    arc_pt(cx, cy, r, deg, ox, oy);
}

void egui_draw_arc(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                   int16_t cx, int16_t cy, int16_t radius, uint8_t thickness,
                   int16_t start_deg, int16_t sweep_deg, GuiColor color)
{
    if (!buf || !tile || !clip || radius <= 0 || thickness == 0u || sweep_deg == 0) return;
    int32_t sw = sweep_deg;
    if (sw > 360) sw = 360;
    if (sw < -360) sw = -360;
    int32_t dir = (sw > 0) ? 3 : -3;
    int32_t end_deg = (int32_t)start_deg + sw;
    int32_t cur = start_deg;
    int16_t px, py;
    arc_pt(cx, cy, radius, cur, &px, &py);
    while (cur != end_deg) {
        int32_t next = cur + dir;
        if ((dir > 0 && next > end_deg) || (dir < 0 && next < end_deg)) next = end_deg;
        int16_t nx, ny;
        arc_pt(cx, cy, radius, next, &nx, &ny);
        egui_draw_line(buf, stride, tile, clip, px, py, nx, ny, thickness, color);
        px = nx;
        py = ny;
        cur = next;
    }
}

static void draw_seg_2px(GuiColor *buf, int16_t stride, const GuiRect *tile,
                         const GuiRect *clip, int16_t x0, int16_t y0,
                         int16_t x1, int16_t y1, GuiColor c)
{
    int16_t dx = (int16_t)(x1 - x0);
    int16_t dy = (int16_t)(y1 - y0);
    int16_t adx = dx < 0 ? (int16_t)(-dx) : dx;
    int16_t ady = dy < 0 ? (int16_t)(-dy) : dy;
    int16_t steps = adx > ady ? adx : ady;
    if (steps <= 0) {
        put_px_clipped(buf, stride, tile, clip, x0, y0, c);
        return;
    }
    for (int16_t i = 0; i <= steps; i++) {
        int16_t px = (int16_t)(x0 + (int32_t)dx * i / steps);
        int16_t py = (int16_t)(y0 + (int32_t)dy * i / steps);
        put_px_clipped(buf, stride, tile, clip, px, py, c);
        put_px_clipped(buf, stride, tile, clip, px, (int16_t)(py + 1), c);
    }
}

static void paint_divider(GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                          const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    (void)ctx;
    GuiColor c = st->has_bg ? st->bg_color
                            : (st->border_w ? st->border_color
                                            : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB));
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    draw_box_with_border(buf, stride, tile, clip, nb, st->radius, c, true, 0, c);
}

void egui_draw_image(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     int16_t dst_x, int16_t dst_y, const GuiImage *img, GuiColor tint)
{
    if (!buf || !tile || !clip || !img || !img->pixels || img->w == 0 || img->h == 0) return;
    int32_t x1 = (int32_t)dst_x;
    int32_t y1 = (int32_t)dst_y;
    int32_t x2 = x1 + (int32_t)img->w - 1;
    int32_t y2 = y1 + (int32_t)img->h - 1;
    if ((int32_t)clip->x1 > x1) x1 = clip->x1;
    if ((int32_t)clip->y1 > y1) y1 = clip->y1;
    if ((int32_t)clip->x2 < x2) x2 = clip->x2;
    if ((int32_t)clip->y2 < y2) y2 = clip->y2;
    if ((int32_t)tile->x1 > x1) x1 = tile->x1;
    if ((int32_t)tile->y1 > y1) y1 = tile->y1;
    if ((int32_t)tile->x2 < x2) x2 = tile->x2;
    if ((int32_t)tile->y2 < y2) y2 = tile->y2;
    if (x1 > x2 || y1 > y2) return;

    int32_t src_x0 = x1 - (int32_t)dst_x;
    int32_t count = x2 - x1 + 1;
    int32_t lx0 = x1 - (int32_t)tile->x1;

    for (int32_t y = y1; y <= y2; y++) {
        int32_t src_y = y - (int32_t)dst_y;
        int32_t src_off = src_y * (int32_t)img->w + src_x0;
        GuiColor *dst_row = buf + (y - (int32_t)tile->y1) * (int32_t)stride + lx0;

        if (img->format == EGUI_IMG_ARGB8888) {
            const uint32_t *src = (const uint32_t *)img->pixels + src_off;
            for (int32_t i = 0; i < count; i++) {
                uint32_t p = src[i];
                uint32_t a = (p >> 24) & 0xFFu;
                if (a == 0u) continue;
#if EGUI_COLOR_DEPTH == 32
                if (a == 255u) dst_row[i] = p;
                else dst_row[i] = blend_argb(dst_row[i], p, 255u);
#else
                uint16_t c565 = (uint16_t)(((p >> 8) & 0xF800u) | ((p >> 5) & 0x07E0u) |
                                           ((p >> 3) & 0x001Fu));
                dst_row[i] = blend_rgb565(dst_row[i], c565, (uint8_t)a);
#endif
            }
        } else if (img->format == EGUI_IMG_RGB565) {
            const uint16_t *src = (const uint16_t *)img->pixels + src_off;
            for (int32_t i = 0; i < count; i++) {
                uint16_t p = src[i];
#if EGUI_COLOR_DEPTH == 32
                uint32_t r5 = (uint32_t)((p >> 11) & 0x1Fu);
                uint32_t g6 = (uint32_t)((p >> 5) & 0x3Fu);
                uint32_t b5 = (uint32_t)(p & 0x1Fu);
                uint32_t r8 = (r5 << 3) | (r5 >> 2);
                uint32_t g8 = (g6 << 2) | (g6 >> 4);
                uint32_t b8 = (b5 << 3) | (b5 >> 2);
                dst_row[i] = 0xFF000000u | (r8 << 16) | (g8 << 8) | b8;
#else
                dst_row[i] = p;
#endif
            }
        } else if (img->format == EGUI_IMG_A8) {
            const uint8_t *src = (const uint8_t *)img->pixels + src_off;
            for (int32_t i = 0; i < count; i++) {
                uint8_t a = src[i];
                if (a == 0u) continue;
#if EGUI_COLOR_DEPTH == 32
                dst_row[i] = blend_argb(dst_row[i], tint, a);
#else
                dst_row[i] = blend_rgb565(dst_row[i], tint, a);
#endif
            }
        }
    }
}

static void paint_image(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) paint_border(buf, stride, clip, &nb, st, tile);

    const GuiImage *img = egui_image_get(ctx, idx);
    if (!img) return;

    int16_t inset = (int16_t)(st->pad + st->border_w);
    GuiRect inner = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect iclip;
    if (!rect_intersect(*clip, inner, &iclip)) return;

    int16_t iw = (int16_t)(inner.x2 - inner.x1 + 1);
    int16_t ih = (int16_t)(inner.y2 - inner.y1 + 1);
    int16_t dx = inner.x1;
    int16_t dy = inner.y1;
    if ((int32_t)img->w < (int32_t)iw) dx = (int16_t)(inner.x1 + (iw - (int16_t)img->w) / 2);
    if ((int32_t)img->h < (int32_t)ih) dy = (int16_t)(inner.y1 + (ih - (int16_t)img->h) / 2);
    egui_draw_image(buf, stride, tile, &iclip, dx, dy, img, st->text_color);
}

static void paint_checkbox(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                           const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t ind = (lh >= 16) ? 18 : 14;
    if (n->h > 4 && ind > n->h) ind = n->h;
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + (n->h - ind) / 2);
    GuiRect ibox = { ix1, iy1, (int16_t)(ix1 + ind - 1), (int16_t)(iy1 + ind - 1) };

    bool checked = (n->state & ST_CHECKED) != 0;
    GuiColor def_accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor def_edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x632Cu);
    GuiColor fill_c = st->has_bg ? st->bg_color : (checked ? def_accent : EGUI_COLOR_WHITE);
    GuiColor edge_c = st->border_w ? st->border_color : (checked ? fill_c : def_edge);
    int16_t bw = st->border_w ? st->border_w : 1;
    int16_t rad = st->radius ? st->radius : 4;
    draw_box_with_border(buf, stride, tile, clip, ibox, rad, fill_c, true, bw, edge_c);

    if (checked) {
        int16_t x0 = (int16_t)(ibox.x1 + ind * 22 / 100);
        int16_t y0 = (int16_t)(ibox.y1 + ind * 50 / 100);
        int16_t x1 = (int16_t)(ibox.x1 + ind * 42 / 100);
        int16_t y1 = (int16_t)(ibox.y1 + ind * 72 / 100);
        int16_t x2 = (int16_t)(ibox.x1 + ind * 76 / 100);
        int16_t y2 = (int16_t)(ibox.y1 + ind * 28 / 100);
        draw_seg_2px(buf, stride, tile, clip, x0, y0, x1, y1, EGUI_COLOR_WHITE);
        draw_seg_2px(buf, stride, tile, clip, x1, y1, x2, y2, EGUI_COLOR_WHITE);
    }

    if (n->text && n->text[0]) {
        GuiRect tb = { (int16_t)(ibox.x2 + 8), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text,
                               st->font_size, st->text_color, TEXT_ALIGN_LEFT);
    }
}

static void paint_radio(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t ind = (lh >= 16) ? 18 : 14;
    if (n->h > 4 && ind > n->h) ind = n->h;
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + (n->h - ind) / 2);
    GuiRect ibox = { ix1, iy1, (int16_t)(ix1 + ind - 1), (int16_t)(iy1 + ind - 1) };

    bool checked = (n->state & ST_CHECKED) != 0;
    GuiColor def_accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor def_edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x632Cu);
    GuiColor fill_c = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge_c = st->border_w ? st->border_color : (checked ? def_accent : def_edge);
    int16_t bw = st->border_w ? st->border_w : 2;
    draw_box_with_border(buf, stride, tile, clip, ibox, (int16_t)(ind / 2), fill_c, true, bw, edge_c);

    if (checked && ind >= 8) {
        int16_t dot = (int16_t)(ind - 8);
        if (dot < 4) dot = 4;
        int16_t dx1 = (int16_t)(ibox.x1 + (ind - dot) / 2);
        int16_t dy1 = (int16_t)(ibox.y1 + (ind - dot) / 2);
        GuiRect dbox = { dx1, dy1, (int16_t)(dx1 + dot - 1), (int16_t)(dy1 + dot - 1) };
        GuiColor dot_c = st->border_w ? st->border_color : def_accent;
        draw_box_with_border(buf, stride, tile, clip, dbox, (int16_t)(dot / 2), dot_c, true, 0, dot_c);
    }

    if (n->text && n->text[0]) {
        GuiRect tb = { (int16_t)(ibox.x2 + 8), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text,
                               st->font_size, st->text_color, TEXT_ALIGN_LEFT);
    }
}

static void paint_switch(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                         const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t sw = (lh >= 16) ? 38 : 28;
    int16_t sh = (lh >= 16) ? 20 : 16;
    if (n->h > 4 && sh > n->h) sh = n->h;
    int16_t sx1 = (int16_t)(n->x + inset);
    int16_t sy1 = (int16_t)(n->y + (n->h - sh) / 2);
    GuiRect track = { sx1, sy1, (int16_t)(sx1 + sw - 1), (int16_t)(sy1 + sh - 1) };

    bool checked = (n->state & ST_CHECKED) != 0;
    GuiColor def_on = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF16A34Au : 0x1407u);
    GuiColor def_off = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x9517u);
    GuiColor track_c = st->has_bg ? st->bg_color : (checked ? def_on : def_off);
    draw_box_with_border(buf, stride, tile, clip, track, (int16_t)(sh / 2),
                         track_c, true, st->border_w, st->border_color);

    int16_t knob = (int16_t)(sh - 4);
    if (knob >= 4) {
        int16_t kx = checked ? (int16_t)(track.x2 - 2 - knob + 1) : (int16_t)(track.x1 + 2);
        GuiRect kbox = { kx, (int16_t)(sy1 + 2),
                         (int16_t)(kx + knob - 1), (int16_t)(sy1 + 2 + knob - 1) };
        draw_box_with_border(buf, stride, tile, clip, kbox, (int16_t)(knob / 2),
                             EGUI_COLOR_WHITE, true, 0, EGUI_COLOR_WHITE);
    }

    if (n->text && n->text[0]) {
        GuiRect tb = { (int16_t)(track.x2 + 8), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text,
                               st->font_size, st->text_color, TEXT_ALIGN_LEFT);
    }
}

static const GuiRangeSlot *find_draw_range(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (const GuiRangeSlot *)0;
}

static const GuiSelectSlot *find_draw_select(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (const GuiSelectSlot *)0;
}

static void paint_progress(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                           const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    int16_t rad = st->radius ? st->radius : (int16_t)(n->h / 2);
    GuiColor def_track = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    GuiColor track_c = st->has_bg ? st->bg_color : def_track;
    draw_box_with_border(buf, stride, tile, clip, nb, rad, track_c, true,
                         st->border_w, st->border_color);

    const GuiRangeSlot *rs = find_draw_range(ctx, idx);
    int32_t min_v = rs ? rs->min_val : 0;
    int32_t max_v = rs ? rs->max_val : 100;
    int32_t val = rs ? rs->value : 0;
    if (max_v > min_v && val > min_v) {
        if (val > max_v) val = max_v;
        int16_t bw = st->border_w;
        int16_t ix1 = (int16_t)(n->x + bw);
        int16_t iy1 = (int16_t)(n->y + bw);
        int16_t ix2 = (int16_t)(n->x + n->w - 1 - bw);
        int16_t iy2 = (int16_t)(n->y + n->h - 1 - bw);
        int32_t iw = (int32_t)ix2 - ix1 + 1;
        int32_t fw = iw * (val - min_v) / (max_v - min_v);
        if (fw > 0 && iy1 <= iy2) {
            if (fw > iw) fw = iw;
            GuiRect fbox = { ix1, iy1, (int16_t)(ix1 + fw - 1), iy2 };
            int16_t frad = (int16_t)(rad - bw);
            if (frad < 0) frad = 0;
            GuiColor def_fill = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
            GuiColor fill_c = (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : def_fill;
            draw_box_with_border(buf, stride, tile, clip, fbox, frad, fill_c, true, 0, fill_c);
        }
    }
    if (n->text && n->text[0]) {
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, nb, n->text,
                               st->font_size, EGUI_COLOR_WHITE, TEXT_ALIGN_CENTER);
    }
}

static void paint_slider(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t tr = 8;
    int16_t rail_x1 = (int16_t)(n->x + inset + tr);
    int16_t rail_x2 = (int16_t)(n->x + n->w - 1 - inset - tr);
    if (rail_x2 <= rail_x1) {
        rail_x1 = (int16_t)(n->x + inset);
        rail_x2 = (int16_t)(n->x + n->w - 1 - inset);
    }
    if (rail_x2 < rail_x1) return;

    int16_t cy = (int16_t)(n->y + n->h / 2);
    int16_t rail_h = 6;
    int16_t ry1 = (int16_t)(cy - rail_h / 2);
    int16_t ry2 = (int16_t)(ry1 + rail_h - 1);
    GuiRect rail = { rail_x1, ry1, rail_x2, ry2 };

    GuiColor def_track = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    GuiColor def_accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor track_c = st->has_bg ? st->bg_color : def_track;
    GuiColor accent_c = (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : def_accent;
    draw_box_with_border(buf, stride, tile, clip, rail, 3, track_c, true, 0, track_c);

    const GuiRangeSlot *rs = find_draw_range(ctx, idx);
    int32_t min_v = rs ? rs->min_val : 0;
    int32_t max_v = rs ? rs->max_val : 100;
    int32_t val = rs ? rs->value : 0;
    if (val < min_v) val = min_v;
    if (val > max_v) val = max_v;

    int32_t span = (int32_t)rail_x2 - rail_x1;
    if (rs && rs->dual) {
        int32_t lo = rs->value;
        int32_t hi = rs->high_value;
        if (lo < min_v) lo = min_v;
        if (lo > max_v) lo = max_v;
        if (hi < lo) hi = lo;
        if (hi > max_v) hi = max_v;
        int16_t lo_cx = rail_x1;
        int16_t hi_cx = rail_x1;
        if (max_v > min_v && span > 0) {
            lo_cx = (int16_t)(rail_x1 + span * (lo - min_v) / (max_v - min_v));
            hi_cx = (int16_t)(rail_x1 + span * (hi - min_v) / (max_v - min_v));
        }
        if (hi_cx >= lo_cx) {
            GuiRect fill_r = { lo_cx, ry1, hi_cx, ry2 };
            draw_box_with_border(buf, stride, tile, clip, fill_r, 3, accent_c, true, 0, accent_c);
        }
        GuiColor foc_ring = (st->border_w) ? st->border_color
                                           : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF1D4ED8u : 0x1A15u);
        GuiColor r0 = ((n->state & ST_FOCUSED) && rs->active_thumb == 0u) ? foc_ring : accent_c;
        GuiColor r1 = ((n->state & ST_FOCUSED) && rs->active_thumb == 1u) ? foc_ring : accent_c;
        GuiRect k0 = { (int16_t)(lo_cx - tr), (int16_t)(cy - tr),
                       (int16_t)(lo_cx - tr + tr * 2 - 1), (int16_t)(cy - tr + tr * 2 - 1) };
        GuiRect k1 = { (int16_t)(hi_cx - tr), (int16_t)(cy - tr),
                       (int16_t)(hi_cx - tr + tr * 2 - 1), (int16_t)(cy - tr + tr * 2 - 1) };
        draw_box_with_border(buf, stride, tile, clip, k0, tr, EGUI_COLOR_WHITE, true, 2, r0);
        draw_box_with_border(buf, stride, tile, clip, k1, tr, EGUI_COLOR_WHITE, true, 2, r1);
        return;
    }
    int16_t thumb_cx = rail_x1;
    if (max_v > min_v && span > 0) {
        thumb_cx = (int16_t)(rail_x1 + span * (val - min_v) / (max_v - min_v));
    }
    if (thumb_cx > rail_x1) {
        GuiRect fill_r = { rail_x1, ry1, thumb_cx, ry2 };
        draw_box_with_border(buf, stride, tile, clip, fill_r, 3, accent_c, true, 0, accent_c);
    }

    int16_t kx1 = (int16_t)(thumb_cx - tr);
    int16_t ky1 = (int16_t)(cy - tr);
    GuiRect kbox = { kx1, ky1, (int16_t)(kx1 + tr * 2 - 1), (int16_t)(ky1 + tr * 2 - 1) };
    GuiColor ring_c = (n->state & ST_FOCUSED) && st->border_w ? st->border_color : accent_c;
    draw_box_with_border(buf, stride, tile, clip, kbox, tr, EGUI_COLOR_WHITE, true, 2, ring_c);
}

static void paint_select(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) paint_border(buf, stride, clip, &nb, st, tile);

    const GuiSelectSlot *ss = find_draw_select(ctx, idx);
    const char *label = n->text;
    if (ss && ss->options && ss->selected < ss->count) label = ss->options[ss->selected];

    int16_t inset = (int16_t)(st->pad + st->border_w);
    if (label && label[0]) {
        GuiRect tb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset - 18),
                       (int16_t)(n->y + n->h - 1 - inset) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, label,
                               st->font_size, st->text_color, TEXT_ALIGN_LEFT);
    }

    int16_t cx = (int16_t)(n->x + n->w - 1 - inset - 6);
    int16_t cy = (int16_t)(n->y + n->h / 2);
    if (ctx->open_select == idx) {
        draw_seg_2px(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy + 2), cx,
                     (int16_t)(cy - 2), st->text_color);
        draw_seg_2px(buf, stride, tile, clip, cx, (int16_t)(cy - 2), (int16_t)(cx + 4),
                     (int16_t)(cy + 2), st->text_color);
    } else {
        draw_seg_2px(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy - 2), cx,
                     (int16_t)(cy + 2), st->text_color);
        draw_seg_2px(buf, stride, tile, clip, cx, (int16_t)(cy + 2), (int16_t)(cx + 4),
                     (int16_t)(cy - 2), st->text_color);
    }
}

static void paint_select_popup(const GuiCtx *ctx, GuiIdx idx, GuiRect tile,
                               GuiColor *buf, int16_t stride)
{
    GuiRect pr;
    int16_t ih = 0;
    if (!egui_select_popup_rect(ctx, idx, &pr, &ih)) return;
    GuiRect pclip;
    if (!rect_intersect(pr, tile, &pclip)) return;
    const GuiSelectSlot *ss = find_draw_select(ctx, idx);
    if (!ss || !ss->options || ss->count == 0) return;

    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    GuiColor bg = st.has_bg ? st.bg_color : EGUI_COLOR_WHITE;
#if EGUI_COLOR_DEPTH == 32
    if (((bg >> 24) & 0xFFu) < 240u) bg |= 0xFF000000u;
#endif
    GuiColor edge = st.border_w ? st.border_color
                                : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x8C71u);
    int16_t rad = st.radius ? st.radius : 8;
    draw_box_with_border(buf, stride, &tile, &pclip, pr, rad, bg, true, 1, edge);

    int16_t inset = (int16_t)(st.pad > 0 ? st.pad : 8);
    GuiColor hi_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor sel_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x402563EBu : 0xAD5Fu);

    for (uint16_t i = 0; i < ss->count; i++) {
        int16_t ry1 = (int16_t)(pr.y1 + 4 + (int32_t)i * ih);
        int16_t ry2 = (int16_t)(ry1 + ih - 1);
        GuiRect row = { (int16_t)(pr.x1 + 4), ry1, (int16_t)(pr.x2 - 4), ry2 };
        GuiRect rclip;
        if (!rect_intersect(row, pclip, &rclip)) continue;
        if ((int16_t)i == ctx->select_hover_item || i == ss->selected) {
            GuiColor hc = (i == ss->selected) ? sel_c : hi_c;
            draw_box_with_border(buf, stride, &tile, &rclip, row, 4, hc, true, 0, hc);
        }
        GuiRect tb = { (int16_t)(row.x1 + inset), row.y1, (int16_t)(row.x2 - inset), row.y2 };
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, tb, ss->options[i],
                               st.font_size, st.text_color, TEXT_ALIGN_LEFT);
    }
}

#if EGUI_DESKTOP
static void paint_scrollbar(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip_bounds)
{
    GuiRect track, thumb;
    int32_t max_s = 0;
    if (egui_scrollbar_rects(ctx, idx, &track, &thumb, &max_s)) {
        GuiRect tr_clip;
        if (rect_intersect(track, *clip_bounds, &tr_clip)) {
            fill_rounded_rect(buf, stride, to_local(tr_clip, tile), to_local(track, tile),
                              2, 0x2664748Bu);
        }
        GuiRect th_clip;
        if (rect_intersect(thumb, *clip_bounds, &th_clip)) {
            bool hot = ((ctx->sb_hover_node == idx && ctx->sb_hover_axis == 0u) ||
                        (ctx->sb_drag_node == idx && ctx->sb_drag_axis == 0u));
            fill_rounded_rect(buf, stride, to_local(th_clip, tile), to_local(thumb, tile),
                              2, hot ? 0xCC2563EBu : 0x9964748Bu);
        }
    }
    if (egui_scrollbar_h_rects(ctx, idx, &track, &thumb, &max_s)) {
        GuiRect tr_clip;
        if (rect_intersect(track, *clip_bounds, &tr_clip)) {
            fill_rounded_rect(buf, stride, to_local(tr_clip, tile), to_local(track, tile),
                              2, 0x2664748Bu);
        }
        GuiRect th_clip;
        if (rect_intersect(thumb, *clip_bounds, &th_clip)) {
            bool hot = ((ctx->sb_hover_node == idx && ctx->sb_hover_axis == 1u) ||
                        (ctx->sb_drag_node == idx && ctx->sb_drag_axis == 1u));
            fill_rounded_rect(buf, stride, to_local(th_clip, tile), to_local(thumb, tile),
                              2, hot ? 0xCC2563EBu : 0x9964748Bu);
        }
    }
}
#endif

static void paint_menu(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    uint8_t depth = egui_menu_depth(ctx);
    if (depth == 0u) return;

    GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFAFFFFFFu : EGUI_COLOR_WHITE);
    GuiColor edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0x8C71u);
    GuiColor fg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : EGUI_COLOR_BLACK);
    GuiColor muted = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x8410u);
    GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor hi_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor sep_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);

    for (uint8_t lv = 0u; lv < depth; lv++) {
        GuiRect mr;
        if (!egui_menu_level_rect(ctx, lv, &mr)) continue;
        GuiRect mclip;
        if (!rect_intersect(mr, tile, &mclip)) continue;

        const GuiMenuItem *items = (lv == 0u) ? ctx->menu.items : ctx->menu.sub[lv - 1u].items;
        uint16_t count = (lv == 0u) ? ctx->menu.count : ctx->menu.sub[lv - 1u].count;
        int16_t hover_item = (lv == 0u) ? ctx->menu.hover_item : ctx->menu.sub[lv - 1u].hover_item;
        if (!items || count == 0u) continue;

        bool any_check = false;
        bool any_sub = false;
        for (uint16_t i = 0u; i < count; i++) {
            if (items[i].flags & EGUI_MENU_CHECKED) any_check = true;
            if (items[i].submenu && items[i].submenu_count > 0u) any_sub = true;
        }
        int16_t gutter_l = any_check ? 22 : 10;
        int16_t gutter_r = any_sub ? 18 : 10;

        draw_box_with_border(buf, stride, &tile, &mclip, mr, 8, bg, true, 1, edge);

        int16_t cy = (int16_t)(mr.y1 + 4);
        for (uint16_t i = 0u; i < count; i++) {
            const GuiMenuItem *it = &items[i];
            bool is_sep = (it->flags & EGUI_MENU_SEPARATOR) != 0u;
            int16_t ih = is_sep ? 9 : (EGUI_DESKTOP ? 26 : 20);
            GuiRect row = { (int16_t)(mr.x1 + 4), cy, (int16_t)(mr.x2 - 4), (int16_t)(cy + ih - 1) };
            cy = (int16_t)(cy + ih);
            GuiRect rclip;
            if (!rect_intersect(row, mclip, &rclip)) continue;

            if (is_sep) {
                int16_t sy = (int16_t)((row.y1 + row.y2) / 2);
                GuiRect line = { (int16_t)(row.x1 + 6), sy, (int16_t)(row.x2 - 6), sy };
                egui_draw_rect(buf, stride, &tile, &rclip, line, sep_c);
                continue;
            }
            bool disabled = (it->flags & EGUI_MENU_DISABLED) != 0u;
            bool sub_parent = ((uint8_t)(lv + 1u) < depth && ctx->menu.sub[lv].parent_item == i);
            if (!disabled && ((int16_t)i == hover_item || sub_parent)) {
                draw_box_with_border(buf, stride, &tile, &rclip, row, 4, hi_c, true, 0, hi_c);
            }
            if ((it->flags & EGUI_MENU_CHECKED) != 0u) {
                int16_t mid_y = (int16_t)((row.y1 + row.y2) / 2);
                int16_t cx0 = (int16_t)(row.x1 + 6);
                GuiColor cc = disabled ? muted : accent;
                egui_draw_line(buf, stride, &tile, &rclip, cx0, mid_y,
                               (int16_t)(cx0 + 3), (int16_t)(mid_y + 3), 1, cc);
                egui_draw_line(buf, stride, &tile, &rclip, (int16_t)(cx0 + 3),
                               (int16_t)(mid_y + 3), (int16_t)(cx0 + 8), (int16_t)(mid_y - 3), 1,
                               cc);
            }
            int16_t sc_w = 0;
            if (it->shortcut && it->shortcut[0]) {
                int16_t dummy_h = 0;
                egui_measure_text(ctx, it->shortcut, 12, &sc_w, &dummy_h);
                GuiRect sb = { (int16_t)(row.x2 - gutter_r - sc_w), row.y1,
                               (int16_t)(row.x2 - gutter_r), row.y2 };
                if (sb.x1 > row.x1 + gutter_l && sb.x1 <= sb.x2) {
                    egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, sb, it->shortcut,
                                           12, muted, TEXT_ALIGN_RIGHT);
                }
            }
            if (it->label && it->label[0]) {
                int16_t lx2 = (int16_t)(row.x2 - gutter_r - (sc_w > 0 ? sc_w + 8 : 0));
                GuiRect tb = { (int16_t)(row.x1 + gutter_l), row.y1, lx2, row.y2 };
                if (tb.x1 <= tb.x2) {
                    egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, tb, it->label,
                                           13, disabled ? muted : fg, TEXT_ALIGN_LEFT);
                }
            }
            if (it->submenu && it->submenu_count > 0u) {
                int16_t mid_y = (int16_t)((row.y1 + row.y2) / 2);
                int16_t ax = (int16_t)(row.x2 - 11);
                GuiColor ac = disabled ? muted : fg;
                egui_draw_line(buf, stride, &tile, &rclip, ax, (int16_t)(mid_y - 3),
                               (int16_t)(ax + 3), mid_y, 1, ac);
                egui_draw_line(buf, stride, &tile, &rclip, (int16_t)(ax + 3), mid_y,
                               ax, (int16_t)(mid_y + 3), 1, ac);
            }
        }
    }
}

static void paint_menubar(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color
                             : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF8FAFCu : 0xF7BEu);
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
    draw_box_with_border(buf, stride, tile, clip, nb, st->radius, bg, true, st->border_w, edge);
    if (st->border_w == 0) {
        GuiRect line_r = { nb.x1, nb.y2, nb.x2, nb.y2 };
        GuiRect lclip;
        if (rect_intersect(line_r, *clip, &lclip)) {
            egui_draw_rect(buf, stride, tile, &lclip, line_r, edge);
        }
    }

    const GuiMenubarSlot *mb = (const GuiMenubarSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) {
            mb = &ctx->menubars[i];
            break;
        }
    }
    if (!mb || !mb->menus || mb->count == 0u) return;

    GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor act_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor hov_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
    GuiColor def_fg = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : 0x0000u);

    for (uint16_t i = 0u; i < mb->count; i++) {
        GuiRect ir;
        if (!egui_menubar_item_rect(ctx, idx, i, &ir)) continue;
        GuiRect iclip;
        if (!rect_intersect(ir, *clip, &iclip)) continue;
        bool is_open = ((int16_t)i == mb->open_idx && egui_menu_is_open(ctx) &&
                        ctx->menu.owner_menubar == idx);
        bool is_hov = ((int16_t)i == mb->hover_idx && (n->state & ST_HOVERED) != 0);
        if (is_open) {
            draw_box_with_border(buf, stride, tile, &iclip, ir, 4, act_bg, true, 0, act_bg);
        } else if (is_hov) {
            draw_box_with_border(buf, stride, tile, &iclip, ir, 4, hov_bg, true, 0, hov_bg);
        }
        if (mb->menus[i].label && mb->menus[i].label[0]) {
            egui_paint_str_in_rect(ctx, buf, stride, tile, &iclip, ir, mb->menus[i].label,
                                   st->font_size, is_open ? accent : def_fg, TEXT_ALIGN_CENTER);
        }
    }
}

static void paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds,
                       GuiColor *buf, int16_t stride);

void egui__paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds,
                      GuiColor *buf, int16_t stride)
{
    paint_node(ctx, idx, tile, clip_bounds, buf, stride);
}

void egui__paint_backdrop(GuiRect tile, GuiColor *buf, int16_t stride)
{
#if EGUI_COLOR_DEPTH == 32
    GuiRect local = { 0, 0, (int16_t)(tile.x2 - tile.x1), (int16_t)(tile.y2 - tile.y1) };
    blend_fill_rect(buf, stride, local, 0x780F172Au);
#else
    int16_t tw = (int16_t)(tile.x2 - tile.x1 + 1);
    int16_t th = (int16_t)(tile.y2 - tile.y1 + 1);
    for (int16_t y = 0; y < th; y++) {
        GuiColor *row = buf + (int32_t)y * stride;
        for (int16_t x = 0; x < tw; x++) row[x] = (uint16_t)((row[x] >> 1) & 0x7BEFu);
    }
#endif
}

static void paint_modal_overlay(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_modal_is_open(ctx)) return;
    egui__paint_backdrop(tile, buf, stride);
    paint_node(ctx, ctx->modal.node, tile, tile, buf, stride);
}

static void paint_tooltip(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    GuiRect tr;
    if (!egui_tooltip_rect(ctx, &tr)) return;
    GuiRect tclip;
    if (!rect_intersect(tr, tile, &tclip)) return;
    const char *txt = egui_get_tooltip(ctx, ctx->tooltip_node);
    if (!txt || !txt[0]) return;

    GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xF20F172Au : 0x1082u);
    GuiColor edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF334155u : 0x4228u);
    draw_box_with_border(buf, stride, &tile, &tclip, tr, 6, bg, true, 1, edge);
    GuiRect tb = { (int16_t)(tr.x1 + 8), (int16_t)(tr.y1 + 5),
                   (int16_t)(tr.x2 - 8), (int16_t)(tr.y2 - 5) };
    egui_paint_str_wrapped(ctx, buf, stride, &tile, &tclip, tb, txt, 12,
                           EGUI_COLOR_WHITE, TEXT_ALIGN_LEFT);
}

static void paint_toast(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    GuiRect tr;
    if (!egui_toast_rect(ctx, &tr)) return;
    GuiRect tclip;
    if (!rect_intersect(tr, tile, &tclip)) return;

    GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xF21E293Bu : 0x18E4u);
    GuiColor accent;
    switch ((GuiToastKind)ctx->toast.kind) {
    case EGUI_TOAST_SUCCESS: accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF16A34Au : 0x1509u); break;
    case EGUI_TOAST_WARN:    accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFD97706u : 0xDBAAu); break;
    case EGUI_TOAST_ERROR:   accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFDC2626u : 0xD924u); break;
    case EGUI_TOAST_INFO:
    default:                 accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF38BDF8u : 0x3DFEu); break;
    }
    draw_box_with_border(buf, stride, &tile, &tclip, tr, 8, bg, true, 1, accent);

    GuiRect bar = { (int16_t)(tr.x1 + 5), (int16_t)(tr.y1 + 6),
                    (int16_t)(tr.x1 + 8), (int16_t)(tr.y2 - 6) };
    GuiRect bclip;
    if (rect_intersect(bar, tclip, &bclip)) {
        draw_box_with_border(buf, stride, &tile, &bclip, bar, 2, accent, true, 0, accent);
    }
    GuiRect tb = { (int16_t)(tr.x1 + 16), (int16_t)(tr.y1 + 8),
                   (int16_t)(tr.x2 - 12), (int16_t)(tr.y2 - 8) };
    egui_paint_str_wrapped(ctx, buf, stride, &tile, &tclip, tb, ctx->toast.text, 13,
                           EGUI_COLOR_WHITE, TEXT_ALIGN_LEFT);
}

static bool has_bound_input(const GuiCtx *ctx, GuiIdx idx, const GuiNode *n)
{
#if EGUI_DESKTOP
    (void)ctx;
    (void)idx;
    return n->input_slot < EGUI_MAX_INPUTS;
#else
    (void)n;
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx && ctx->inputs[i].buf) return true;
    }
    return false;
#endif
}

static const GuiTabsSlot *find_draw_tabs(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (const GuiTabsSlot *)0;
}

static void i16_to_str(int16_t val, const char *suffix, char *out, uint16_t cap)
{
    if (!out || cap == 0) return;
    char tmp[16];
    uint16_t n = 0;
    uint32_t mag;
    bool neg = (val < 0);
    if (neg) mag = (uint32_t)(-(int32_t)val);
    else mag = (uint32_t)val;
    do {
        tmp[n++] = (char)('0' + (mag % 10u));
        mag /= 10u;
    } while (mag > 0u && n < sizeof(tmp));
    uint16_t pos = 0;
    if (neg && pos + 1u < cap) out[pos++] = '-';
    while (n > 0u && pos + 1u < cap) out[pos++] = tmp[--n];
    if (suffix) {
        for (uint16_t i = 0; suffix[i] && pos + 1u < cap; i++) out[pos++] = suffix[i];
    }
    out[pos] = '\0';
}

static void paint_tabs(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color
                             : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF1F5F9u : 0xEF7Du);
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    int16_t rad = st->radius ? st->radius : 8;
    draw_box_with_border(buf, stride, tile, clip, nb, rad, bg, true, st->border_w, edge);

    if (st->border_w == 0) {
        GuiRect line_r = { nb.x1, nb.y2, nb.x2, nb.y2 };
        GuiRect lclip;
        if (rect_intersect(line_r, *clip, &lclip)) {
            draw_box_with_border(buf, stride, tile, &lclip, line_r, 0, edge, true, 0, edge);
        }
    }

    const GuiTabsSlot *ts = find_draw_tabs(ctx, idx);
    if (!ts || ts->count == 0) return;

    GuiRect vp, prev_r, next_r;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, &prev_r, &next_r, &max_s)) return;
    GuiRect vclip;
    bool vp_vis = rect_intersect(vp, *clip, &vclip);

    GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x231Du);
    GuiColor act_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFFFFFFFu : 0xFFFFu);
    GuiColor hov_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    GuiColor close_hov = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x33EF4444u : 0xFBB2u);
    GuiColor muted = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x5AEBu);
    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    bool closable = (ts->flags & EGUI_TABS_CLOSABLE) != 0u;

    if (vp_vis) {
        for (uint16_t i = 0; i < ts->count; i++) {
            GuiRect seg, close_r;
            if (!egui_tabs_item_rect(ctx, idx, i, &seg, &close_r)) continue;
            GuiRect sclip;
            if (!rect_intersect(seg, vclip, &sclip)) continue;

            bool is_act = (i == ts->active);
            bool is_hov = ((int16_t)i == ts->hover_tab && (n->state & ST_HOVERED) != 0);
            if (is_act) {
                int16_t srad = (rad > 2) ? (int16_t)(rad - 2) : 0;
                draw_box_with_border(buf, stride, tile, &sclip, seg, srad, act_bg, true, 0, act_bg);
                GuiRect bar;
                if (is_vert) {
                    bar = (GuiRect) { (int16_t)(seg.x1 + 2), (int16_t)(seg.y1 + 4),
                                      (int16_t)(seg.x1 + 4), (int16_t)(seg.y2 - 4) };
                } else {
                    bar = (GuiRect) { (int16_t)(seg.x1 + 4), (int16_t)(seg.y2 - 2),
                                      (int16_t)(seg.x2 - 4), seg.y2 };
                }
                if (bar.x1 <= bar.x2 && bar.y1 <= bar.y2) {
                    GuiRect bclip;
                    if (rect_intersect(bar, sclip, &bclip)) {
                        draw_box_with_border(buf, stride, tile, &bclip, bar, 1, accent, true, 0,
                                             accent);
                    }
                }
            } else if (is_hov) {
                int16_t srad = (rad > 2) ? (int16_t)(rad - 2) : 0;
                draw_box_with_border(buf, stride, tile, &sclip, seg, srad, hov_bg, true, 0, hov_bg);
            }
            if (ts->labels && ts->labels[i]) {
                GuiColor tc = is_act ? accent : st->text_color;
                GuiRect lr = seg;
                if (is_vert) lr.x1 = (int16_t)(lr.x1 + 8);
                if (closable && close_r.x1 <= close_r.x2) lr.x2 = (int16_t)(close_r.x1 - 3);
                if (lr.x1 <= lr.x2) {
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &sclip, lr, ts->labels[i],
                                           st->font_size, tc,
                                           is_vert ? TEXT_ALIGN_LEFT : TEXT_ALIGN_CENTER);
                }
            }
            if (closable && close_r.x1 <= close_r.x2) {
                GuiRect cclip;
                if (rect_intersect(close_r, sclip, &cclip)) {
                    bool chov = ((int16_t)i == ts->hover_close && (n->state & ST_HOVERED) != 0);
                    if (chov) {
                        draw_box_with_border(buf, stride, tile, &cclip, close_r, 3, close_hov,
                                             true, 0, close_hov);
                    }
                    int16_t cx1 = (int16_t)(close_r.x1 + 3);
                    int16_t cy1 = (int16_t)(close_r.y1 + 3);
                    int16_t cx2 = (int16_t)(close_r.x2 - 3);
                    int16_t cy2 = (int16_t)(close_r.y2 - 3);
                    GuiColor xc = chov ? accent : muted;
                    if (cx1 < cx2 && cy1 < cy2) {
                        egui_draw_line(buf, stride, tile, &cclip, cx1, cy1, cx2, cy2, 1, xc);
                        egui_draw_line(buf, stride, tile, &cclip, cx1, cy2, cx2, cy1, 1, xc);
                    }
                }
            }
        }
    }
    if (max_s > 0) {
        GuiColor abg = hov_bg;
        GuiColor afg = st->text_color;
        if (prev_r.x1 <= prev_r.x2) {
            GuiRect pclip;
            if (rect_intersect(prev_r, *clip, &pclip)) {
                draw_box_with_border(buf, stride, tile, &pclip, prev_r, 4, abg, true, 0, abg);
                egui_paint_str_in_rect(ctx, buf, stride, tile, &pclip, prev_r,
                                       is_vert ? "^" : "<", st->font_size, afg, TEXT_ALIGN_CENTER);
            }
        }
        if (next_r.x1 <= next_r.x2) {
            GuiRect nclip;
            if (rect_intersect(next_r, *clip, &nclip)) {
                draw_box_with_border(buf, stride, tile, &nclip, next_r, 4, abg, true, 0, abg);
                egui_paint_str_in_rect(ctx, buf, stride, tile, &nclip, next_r,
                                       is_vert ? "v" : ">", st->font_size, afg, TEXT_ALIGN_CENTER);
            }
        }
    }
    if (n->state & ST_FOCUSED) {
        GuiColor fc = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0284C7u : 0x0439u);
        draw_box_with_border(buf, stride, tile, clip, nb, rad, fc, false, 2, fc);
    }
}

static void paint_spinbox(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    int16_t bw = st->border_w ? (int16_t)st->border_w : 1;
    int16_t rad = st->radius ? st->radius : 6;
    draw_box_with_border(buf, stride, tile, clip, nb, rad, bg, true, bw, edge);

    int16_t ix1 = (int16_t)(nb.x1 + bw);
    int16_t iy1 = (int16_t)(nb.y1 + bw);
    int16_t ix2 = (int16_t)(nb.x2 - bw);
    int16_t iy2 = (int16_t)(nb.y2 - bw);
    int16_t iw = (int16_t)(ix2 - ix1 + 1);
    int16_t ih = (int16_t)(iy2 - iy1 + 1);
    if (iw <= 12 || ih <= 6) return;

    int16_t btn_w = ih;
    if (btn_w < 20) btn_w = 20;
    if (btn_w > 32) btn_w = 32;
    if (btn_w > iw / 3) btn_w = (int16_t)(iw / 3);

    GuiRect left_r = { ix1, iy1, (int16_t)(ix1 + btn_w - 1), iy2 };
    GuiRect right_r = { (int16_t)(ix2 - btn_w + 1), iy1, ix2, iy2 };
    GuiRect mid_r = { (int16_t)(left_r.x2 + 1), iy1, (int16_t)(right_r.x1 - 1), iy2 };

    const GuiRangeSlot *rs = find_draw_range(ctx, idx);
    int16_t val = rs ? rs->value : 0;
    bool at_min = rs && (val <= rs->min_val);
    bool at_max = rs && (val >= rs->max_val);

    GuiColor btn_hov = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE0F2FEu : 0xE73Fu);
    GuiColor btn_prs = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFBAE6FDu : 0xAEFFu);
    GuiColor btn_def = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF8FAFCu : 0xF7BEu);

    bool hov_here = ((n->state & ST_HOVERED) != 0);
    bool prs_here = ((n->state & ST_PRESSED) != 0);
    GuiColor lc = (prs_here && ctx->spin_press_part < 0) ? btn_prs
                  : ((hov_here && ctx->spin_hover_part < 0) ? btn_hov : btn_def);
    GuiColor rc = (prs_here && ctx->spin_press_part > 0) ? btn_prs
                  : ((hov_here && ctx->spin_hover_part > 0) ? btn_hov : btn_def);

    GuiRect lclip, rclip;
    if (rect_intersect(left_r, *clip, &lclip)) {
        draw_box_with_border(buf, stride, tile, &lclip, left_r, 0, lc, true, 0, lc);
    }
    if (rect_intersect(right_r, *clip, &rclip)) {
        draw_box_with_border(buf, stride, tile, &rclip, right_r, 0, rc, true, 0, rc);
    }

    GuiColor sep_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    for (int16_t y = iy1; y <= iy2; y++) {
        put_px_clipped(buf, stride, tile, clip, left_r.x2, y, sep_c);
        put_px_clipped(buf, stride, tile, clip, right_r.x1, y, sep_c);
    }

    GuiColor dim_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x94B2u);
    GuiColor mc = at_min ? dim_c : st->text_color;
    GuiColor pc = at_max ? dim_c : st->text_color;
    int16_t lcx = (int16_t)((left_r.x1 + left_r.x2) / 2);
    int16_t rcx = (int16_t)((right_r.x1 + right_r.x2) / 2);
    int16_t cy = (int16_t)((iy1 + iy2) / 2);
    draw_seg_2px(buf, stride, tile, clip, (int16_t)(lcx - 4), cy, (int16_t)(lcx + 4), cy, mc);
    draw_seg_2px(buf, stride, tile, clip, (int16_t)(rcx - 4), cy, (int16_t)(rcx + 4), cy, pc);
    for (int16_t dy = -4; dy <= 4; dy++) {
        put_px_clipped(buf, stride, tile, clip, rcx, (int16_t)(cy + dy), pc);
        put_px_clipped(buf, stride, tile, clip, (int16_t)(rcx + 1), (int16_t)(cy + dy), pc);
    }

    char vbuf[24];
    i16_to_str(val, n->text, vbuf, (uint16_t)sizeof(vbuf));
    if (mid_r.x1 <= mid_r.x2) {
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, mid_r, vbuf,
                               st->font_size, st->text_color, TEXT_ALIGN_CENTER);
    }
}

static void paint_canvas(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) paint_border(buf, stride, clip, &nb, st, tile);

    GuiCanvasDrawFn fn = (GuiCanvasDrawFn)0;
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        if (ctx->canvases[i].node == idx) {
            fn = ctx->canvases[i].on_draw;
            break;
        }
    }
    if (!fn) return;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    GuiRect inner = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect iclip;
    if (!rect_intersect(*clip, inner, &iclip)) return;
    fn(ctx, idx, buf, stride, tile, &iclip, inner, ctx->user_data);
}

static void paint_spinner(GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                          const GuiRect *clip, const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) paint_border(buf, stride, clip, &nb, st, tile);

    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t iw = (int16_t)(n->w - inset * 2);
    int16_t ih = (int16_t)(n->h - inset * 2);
    int16_t size = iw < ih ? iw : ih;
    int16_t rad = (int16_t)(size / 2 - 2);
    if (rad < 4) rad = 4;
    uint8_t thick = (uint8_t)(rad >= 14 ? 3u : 2u);
    int16_t cx = (int16_t)(n->x + n->w / 2);
    int16_t cy = (int16_t)(n->y + n->h / 2);

    GuiColor track_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    GuiColor def_fg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor fg_c = (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : def_fg;
    int16_t start_deg = (int16_t)((ctx->anim_ms * 360u / 900u) % 360u);

    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, 0, 360, track_c);
    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, start_deg, 250, fg_c);
}

static const GuiListSlot *find_draw_list(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (const GuiListSlot *)0;
}

static void paint_list(GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    int16_t bw = st->border_w ? (int16_t)st->border_w : 1;
    draw_box_with_border(buf, stride, tile, clip, nb, st->radius, bg, true, bw, edge);

    const GuiListSlot *ls = find_draw_list(ctx, idx);
    GuiRect body;
    int32_t max_scroll = 0;
    if (!ls || !egui_list_viewport(ctx, idx, &body, &max_scroll)) return;

    int16_t sb_w = (max_scroll > 0) ? 8 : 0;
    int16_t avail_w = (int16_t)((body.x2 - body.x1 + 1) - sb_w);
    if (avail_w <= 4) return;

    int16_t col_x[EGUI_LIST_MAX_COLS];
    int16_t col_w[EGUI_LIST_MAX_COLS];
    uint8_t cols = egui_list_col_rects(ctx, idx, col_x, col_w);
    if (cols == 0u) return;

    int16_t inset = (int16_t)(st->pad + st->border_w);
    if (ls->headers && ls->header_height > 0) {
        GuiRect hbox = { body.x1, (int16_t)(n->y + inset), body.x2,
                         (int16_t)(body.y1 - 1) };
        GuiRect hclip;
        if (rect_intersect(hbox, *clip, &hclip)) {
            GuiColor hbg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF1F5F9u : 0xEF7Du);
            GuiColor hline = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
            GuiColor hfg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF475569u : 0x5AEBu);
            GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
            egui_draw_rect(buf, stride, tile, &hclip, hbox, hbg);
            GuiRect div_r = { hbox.x1, hbox.y2, hbox.x2, hbox.y2 };
            egui_draw_rect(buf, stride, tile, &hclip, div_r, hline);
            for (uint8_t c = 0u; c < cols; c++) {
                bool sorted = (ls->sort_col == (int8_t)c && ls->sort_dir != (uint8_t)EGUI_SORT_NONE);
                int16_t right_pad = (sorted && col_w[c] >= 22) ? 18 : 7;
                if (ls->headers[c] && col_w[c] > (int16_t)(right_pad + 6)) {
                    GuiRect tr = { (int16_t)(col_x[c] + 6), hbox.y1,
                                   (int16_t)(col_x[c] + col_w[c] - right_pad),
                                   (int16_t)(hbox.y2 - 1) };
                    GuiRect tclip;
                    if (rect_intersect(tr, hclip, &tclip)) {
                        egui_paint_str_in_rect(ctx, buf, stride, tile, &tclip, tr, ls->headers[c],
                                               st->font_size, hfg, TEXT_ALIGN_LEFT);
                    }
                }
                if (sorted && col_w[c] >= 22) {
                    int16_t ix = (int16_t)(col_x[c] + col_w[c] - 10);
                    int16_t iy = (int16_t)((hbox.y1 + hbox.y2) / 2);
                    for (int16_t row = 0; row < 4; row++) {
                        int16_t hw = (ls->sort_dir == (uint8_t)EGUI_SORT_ASC)
                                         ? row
                                         : (int16_t)(3 - row);
                        GuiRect sr = { (int16_t)(ix - hw), (int16_t)(iy - 1 + row),
                                       (int16_t)(ix + hw), (int16_t)(iy - 1 + row) };
                        egui_draw_rect(buf, stride, tile, &hclip, sr, accent);
                    }
                }
                if (c + 1u < cols && col_w[c] > 0) {
                    bool hot_div = ((ctx->hovered_node == idx && ctx->list_hover_div == (int8_t)c) ||
                                    (ctx->list_resize_node == idx &&
                                     ctx->list_resize_col == (int8_t)c));
                    int16_t dx = (int16_t)(col_x[c] + col_w[c] - 1);
                    if (dx >= hbox.x1 && dx <= hbox.x2 && hbox.y2 - hbox.y1 >= 8) {
                        GuiRect cdiv = { dx, (int16_t)(hbox.y1 + 4), dx, (int16_t)(hbox.y2 - 4) };
                        egui_draw_rect(buf, stride, tile, &hclip, cdiv, hot_div ? accent : hline);
                    }
                }
            }
        }
    }

    GuiRect bclip;
    if (rect_intersect(body, *clip, &bclip) && ls->row_count > 0u && ls->row_height > 0) {
        int32_t eff_scroll = ls->scroll_y;
        if (eff_scroll < 0) eff_scroll = 0;
        if (eff_scroll > max_scroll) eff_scroll = max_scroll;
        int16_t rh = ls->row_height;
        int64_t r0 = ((int64_t)bclip.y1 - body.y1 + eff_scroll) / rh;
        int64_t r1 = ((int64_t)bclip.y2 - body.y1 + eff_scroll) / rh;
        if (r0 < 0) r0 = 0;
        if (r1 >= (int64_t)ls->row_count) r1 = (int64_t)ls->row_count - 1;

        GuiColor def_fg = (st->text_color != EGUI_COLOR_WHITE)
                              ? st->text_color
                              : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : 0x0000u);
        GuiColor sel_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
        GuiColor sel_fg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF1D4ED8u : 0x1A7Bu);
        GuiColor hov_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x1464748Bu : 0xEF7Du);
        GuiColor row_div = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x1864748Bu : 0xEF7Du);
        char cell_buf[96];

        for (uint32_t row = (uint32_t)r0; (int64_t)row <= r1; row++) {
            int64_t ry1_64 = (int64_t)body.y1 + (int64_t)row * rh - eff_scroll;
            int64_t ry2_64 = ry1_64 + rh - 1;
            GuiRect rbox = { body.x1, (int16_t)ry1_64,
                             (int16_t)(body.x1 + avail_w - 1), (int16_t)ry2_64 };
            GuiRect rclip;
            if (!rect_intersect(rbox, bclip, &rclip)) continue;

            bool is_sel = egui_list_is_row_selected(ctx, idx, row);
            bool is_hov = (!is_sel && (int32_t)row == ls->hover_row);
            if (is_sel) {
                egui_draw_rect(buf, stride, tile, &rclip, rbox, sel_bg);
            } else if (is_hov) {
                egui_draw_rect(buf, stride, tile, &rclip, rbox, hov_bg);
            }
#if EGUI_COLOR_DEPTH == 32
            else if ((row & 1u) != 0u) {
                egui_draw_rect(buf, stride, tile, &rclip, rbox, 0x0864748Bu);
            }
#endif
            if (rbox.y2 >= rclip.y1 && rbox.y2 <= rclip.y2) {
                GuiRect div_r = { rclip.x1, rbox.y2, rclip.x2, rbox.y2 };
                egui_draw_rect(buf, stride, tile, &rclip, div_r, row_div);
            }

            GuiColor row_fg = is_sel ? sel_fg : def_fg;
            for (uint8_t c = 0u; c < cols; c++) {
                if (col_w[c] <= 2) continue;
                GuiRect cell_full = { col_x[c], rbox.y1,
                                      (int16_t)(col_x[c] + col_w[c] - 1),
                                      (int16_t)(rbox.y2 - 1) };
                GuiRect fclip;
                if (cell_full.x1 <= cell_full.x2 && cell_full.y1 <= cell_full.y2 &&
                    rect_intersect(cell_full, rclip, &fclip) && ls->draw_cell &&
                    ls->draw_cell(ctx, idx, row, c, buf, stride, tile, &fclip, cell_full, is_sel,
                                  ctx->user_data)) {
                    continue;
                }
                if (col_w[c] <= 8 || !ls->get_cell) continue;
                cell_buf[0] = '\0';
                ls->get_cell(idx, row, c, cell_buf, (uint16_t)sizeof(cell_buf), ctx->user_data);
                if (!cell_buf[0]) continue;
                GuiRect cr = { (int16_t)(col_x[c] + 6), rbox.y1,
                               (int16_t)(col_x[c] + col_w[c] - 7), (int16_t)(rbox.y2 - 1) };
                GuiRect cclip;
                if (cr.x1 <= cr.x2 && rect_intersect(cr, rclip, &cclip)) {
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &cclip, cr, cell_buf,
                                           st->font_size, row_fg, TEXT_ALIGN_LEFT);
                }
            }
        }
    }

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
        GuiRect tclip;
        if (rect_intersect(sb_tr, *clip, &tclip)) {
            GuiColor tr_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x2664748Bu : 0xDEFBu);
            bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
            GuiColor th_c = hot
                                ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xCC2563EBu : 0x1A7Bu)
                                : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x9964748Bu : 0x7BEFu);
            fill_rounded_rect(buf, stride, to_local(tclip, tile), to_local(sb_tr, tile), 2, tr_c);
            GuiRect hclip;
            if (rect_intersect(sb_th, *clip, &hclip)) {
                fill_rounded_rect(buf, stride, to_local(hclip, tile), to_local(sb_th, tile),
                                  2, th_c);
            }
        }
    }
}

static void paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds,
                       GuiColor *buf, int16_t stride)
{
    GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return; /* hidden (display:none) or unsized */
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiRect clip;
    bool visible = rect_intersect(nb, clip_bounds, &clip);

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return;

    if (visible) {
        if (n->tag == TAG_DIVIDER) {
            paint_divider(ctx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_CHECKBOX) {
            paint_checkbox(ctx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_RADIO) {
            paint_radio(ctx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SWITCH) {
            paint_switch(ctx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_PROGRESS) {
            paint_progress(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SLIDER) {
            paint_slider(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SELECT) {
            paint_select(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_IMAGE) {
            paint_image(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_TABS) {
            paint_tabs(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SPINBOX) {
            paint_spinbox(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_CANVAS) {
            paint_canvas(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SPINNER) {
            paint_spinner(ctx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_LIST) {
            paint_list(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_MENUBAR) {
            paint_menubar(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SPLITTER) {
            egui__splitter_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_ACCORDION) {
            egui__accordion_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_TREE) {
            egui__tree_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_TEXTAREA) {
            egui__textarea_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_KEYBOARD) {
            egui__keyboard_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_ROLLER) {
            egui__roller_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_PAGEVIEW) {
            egui__pageview_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_ARC) {
            egui__arc_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_LED) {
            egui__led_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_CHART) {
            egui__chart_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_GAUGE) {
            egui__gauge_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_COMBOBOX) {
            egui__combobox_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_DATEPICKER) {
            egui__datepicker_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_COLORPICKER) {
            egui__colorpicker_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_SEGMENTED) {
            egui__segmented_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_CHIP) {
            egui__chip_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_BREADCRUMB) {
            egui__breadcrumb_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_PAGINATION) {
            egui__pagination_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_GRIDVIEW) {
            egui__gridview_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else if (n->tag == TAG_RICHTEXT) {
            egui__richtext_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
        } else {
            if (st.has_bg) paint_background(ctx, buf, stride, &clip, &nb, &st, &tile);
            if (st.border_w) paint_border(buf, stride, &clip, &nb, &st, &tile);
            if (n->tag == TAG_INPUT && has_bound_input(ctx, idx, n)) {
                egui_paint_input(ctx, buf, stride, &tile, &clip, n, &st);
            } else if (n->text) {
                egui_paint_text_ex(ctx, buf, stride, &tile, &clip, n, &st);
            }
        }
    }

    GuiRect child_clip = clip_bounds;
    bool children_clipped = false;
    if (n->tag == TAG_PAGEVIEW) {
        GuiRect pv_rect;
        if (!egui__pageview_content_rect(ctx, idx, &pv_rect)) {
            children_clipped = true;
        } else {
            children_clipped = !rect_intersect(clip_bounds, pv_rect, &child_clip);
        }
    } else if (st.overflow != OVERFLOW_VISIBLE) {
        int16_t inset = (int16_t)(st.pad + st.border_w);
        GuiRect inner = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                          (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        children_clipped = !rect_intersect(clip_bounds, inner, &child_clip);
    }

    if (!children_clipped) {
        /* in-flow children first, then absolutely positioned overlays on top */
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            uint8_t ctag = ctx->nodes[c].tag;
            if (ctag == TAG_MODAL || ctag == TAG_POPOVER || ctag == TAG_DRAWER) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display != 1 && cst.position != POS_ABSOLUTE) {
                paint_node(ctx, c, tile, child_clip, buf, stride);
            }
        }
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            uint8_t ctag = ctx->nodes[c].tag;
            if (ctag == TAG_MODAL || ctag == TAG_POPOVER || ctag == TAG_DRAWER) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display != 1 && cst.position == POS_ABSOLUTE) {
                paint_node(ctx, c, tile, child_clip, buf, stride);
            }
        }
    }

#if EGUI_DESKTOP
    if (visible && st.overflow != OVERFLOW_VISIBLE) {
        paint_scrollbar(ctx, idx, buf, stride, &tile, &clip_bounds);
    }
#endif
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
    bool root_opaque_color = root_st.has_bg;
#if EGUI_COLOR_DEPTH == 32
    root_opaque_color = root_opaque_color && (((root_st.bg_color >> 24) & 0xFFu) == 0xFFu);
#endif
    bool root_opaque_full = (root_st.display == 0 && root_opaque_color && root_st.radius == 0 &&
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
            egui_hal_fill_rect(tile_bufs[buf_idx], stride, local_tile, EGUI_COLOR_BLACK);
        }
        paint_node(ctx, ctx->root, tile, tile, tile_bufs[buf_idx], stride);
        if (egui_drawer_is_open(ctx)) {
            egui__drawer_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_modal_is_open(ctx)) {
            paint_modal_overlay(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_popover_is_open(ctx)) {
            egui__popover_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_msgbox_is_open(ctx)) {
            egui__msgbox_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (ctx->open_select != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_select)) {
            paint_select_popup(ctx, ctx->open_select, tile, tile_bufs[buf_idx], stride);
        }
        if (egui__combobox_has_popup(ctx)) {
            egui__combobox_paint_popup(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_menu_is_open(ctx)) {
            paint_menu(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (ctx->tooltip_node != EGUI_NULL_IDX) {
            paint_tooltip(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_toast_is_visible(ctx)) {
            paint_toast(ctx, tile, tile_bufs[buf_idx], stride);
        }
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