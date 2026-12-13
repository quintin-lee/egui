/*
 * egui_draw.c - tile rendering, rectangle/rounded-rect rasterizer, borders,
 *               and per-node paint routines for every widget type.
 *
 * Two entry points share the rasterizer:
 *   egui_render_frame - every dirty tile, then clears the dirty flag
 *   egui_render_rect  - only the given rect's tiles (used by tests and ports
 *                       that want a deterministic surface)
 * Both write into caller-supplied tile buffers and hand finished tiles to
 * hal.flush_cb, so nothing is ever buffered for the whole screen.
 *
 * All geometry in this file is in the global (screen) coordinate space unless
 * converted by to_local(); writes into a tile buffer always use tile-local
 * offsets.  Alpha blending is ARGB8888 at 32-bit depth, RGB565 at 16-bit
 * depth; rounded-rect antialiasing (4x4 subpixel supersampling) and overflow
 * scrollbars only compile when EGUI_COLOR_DEPTH == 32 or on desktop.
 */
#include "core/egui_internal.h"

/* ----------------------------------------------------------- HAL helpers */

/*
 * egui_hal_fill_rect - overwrite a rectangle of pixels with one color.
 *
 * buf: destination tile buffer in row-major order; coordinates are tile-local.
 * stride: pixels per row (>= r.x2 - r.x1 + 1); may exceed the row span so the
 *         buffer can be shared between tiles of different heights.
 * r: tile-local rectangle, inclusive edges; no-op when inverted (x1>x2 / y1>y2).
 * c: solid color, written with no blending (opaque over).
 *
 * No return; no side effects other than writing the pixels.  This is a
 * hardware-agnostic helper: ports may back it with a DMA/BLIT call.
 */
void egui_hal_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c)
{
    if (r.x1 > r.x2 || r.y1 > r.y2 || !buf) return;
    for (int16_t y = r.y1; y <= r.y2; y++) {
        GuiColor *row = buf + (int32_t)y * stride + r.x1;
        for (int16_t x = r.x1; x <= r.x2; x++) *row++ = c;
    }
}

/*
 * egui_hal_draw_hline - overwrite one pixel row (horizontal line, opaque).
 *
 * buf: tile buffer; y and x coordinates tile-local.
 * stride: pixels per row.
 * x1, x2: inclusive column range; no-op when x1 > x2 or buf is NULL.
 * y: row index.
 * c: solid color.
 */
void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y, GuiColor c)
{
    if (!buf || x1 > x2) return;
    GuiColor *row = buf + (int32_t)y * stride + x1;
    for (int16_t x = x1; x <= x2; x++) *row++ = c;
}

/* ------------------------------------------------------------- geometry */

/*
 * rect_intersect - axis-aligned rectangle intersection.
 *
 * a, b: input rectangles (inclusive edges, any coordinate space as long as
 *      both are in the same space).
 * out: intersection written back: edges are max of lower corners, min of
 *      upper corners.
 *
 * Returns true when the result is non-empty (x1<=x2 && y1<=y2); an
 * inverted input does not crash, it just yields no overlap.
 */
static bool rect_intersect(GuiRect a, GuiRect b, GuiRect *out)
{
    out->x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    out->y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    out->x2 = a.x2 < b.x2 ? a.x2 : b.x2;
    out->y2 = a.y2 < b.y2 ? a.y2 : b.y2;
    return out->x1 <= out->x2 && out->y1 <= out->y2;
}

#if EGUI_COLOR_DEPTH != 32
/*
 * blend_rgb565 - RGB565 source-over blend (16-bit depth profile only).
 *
 * dst: destination RGB565 pixel.
 * src: source RGB565 pixel.
 * a: source alpha 0..255.
 *
 * Fast paths: a==0 returns dst unchanged, a==255 returns src.  Otherwise the
 * R/G/B channels are interpolated with round-to-nearest (+127/255).  No alpha
 * channel exists in 565, so the result is a straight color.
 */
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

/*
 * row_inset - left/right inset of a horizontal row inside a box (16-bit path).
 *
 * y: global row index.
 * top, bottom: box top/bottom rows (inclusive).
 * r: corner radius in pixels.
 *
 * Returns the number of pixels the rounded corner hides on that row: a corner
 * inset near the top edge, a bottom corner inset near the bottom edge, or 0 in
 * the straight (full-width) middle rows.
 */
static int16_t row_inset(int16_t y, int16_t top, int16_t bottom, int16_t r)
{
    int16_t dt = (int16_t)(y - top), db = (int16_t)(bottom - y);
    if (dt < r) return corner_inset(r, dt);
    if (db < r) return corner_inset(r, db);
    return 0;
}
#endif

/*
 * fill_run - opaque horizontal fill run with clamping to [lx, rx].
 *
 * buf, stride, x1, x2, y: destination tile buffer and the horizontal run to
 *        paint (tile-local, inclusive).
 * lx, rx: allowed column window; the run is clipped to it before writing.
 * c: solid color (opaque over, no blending).
 *
 * No return.  Used by the 16-bit rounded-rect and ring paths, which compute
 * per-row insets and then fill [box.x1+inset, box.x2-inset].
 */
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
/*
 * blend_argb - premultiplied-free ARGB8888 source-over blend.
 *
 * dst: destination pixel (alpha ignored on read, result is always opaque).
 * src: source pixel; its own alpha byte (top byte) scales the coverage.
 * cov: extra coverage 0..255 (antialiasing); effective alpha is
 *      round(src.a * cov / 255), so AA edges get a partial source-over.
 *
 * Fast paths: eff_a==0 returns dst, eff_a==255 returns src (opaque).  The
 * color channels are interpolated with round-to-nearest (+127/255).
 */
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

/*
 * blend_hline - alpha-blend a horizontal run (32-bit depth profile).
 *
 * buf, stride: tile buffer, pixels per row.
 * x1, x2: inclusive columns (tile-local).
 * y: row (tile-local).
 * c: source color; its alpha byte is applied per pixel.  Alpha 255 uses the
 *      opaque HAL hline for speed; alpha 0 or an inverted run is a no-op.
 */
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

/*
 * blend_run - alpha-blend a horizontal run clamped to the column window
 * [lx, rx] (32-bit depth profile).  Mirrors fill_run but blends instead of
 * overwriting; used for the straight middle rows of rounded rects/rings where
 * no AA sampling is needed.
 */
static void blend_run(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                      int16_t lx, int16_t rx, GuiColor c)
{
    if (x2 < lx || x1 > rx) return;
    if (x1 < lx) x1 = lx;
    if (x2 > rx) x2 = rx;
    blend_hline(buf, stride, x1, x2, y, c);
}

/*
 * blend_fill_rect - alpha-blend an axis-aligned rectangle (32-bit depth
 * profile).  Opaque (alpha 255) falls back to the HAL solid fill; alpha 0 or
 * an inverted rect is a no-op; otherwise each row goes through blend_hline.
 */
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

/*
 * subpixel_in_rrect - is a point inside a rounded rectangle, all in 1/8-pixel
 * units (the supersampling lattice).
 *
 * px8, py8: sample point relative to the box top-left, 0..w8/0..h8.
 * w8, h8: box size in 1/8 px.
 * r8: corner radius in 1/8 px.
 *
 * In the straight bands only the in-box check matters.  In a corner band
 * (both distances from the corner positive) the point must additionally lie
 * inside the quarter circle centered `radius` in from both edges; distances
 * are taken to that center, so dx8/dy8 are 0 in the straight band and the
 * circle test is skipped (return true).
 */
static bool subpixel_in_rrect(int32_t px8, int32_t py8, int32_t w8, int32_t h8, int32_t r8)
{
    if (px8 < 0 || px8 > w8 || py8 < 0 || py8 > h8) return false;
    if (r8 <= 0) return true;
    int32_t dx8 = (px8 < r8) ? (r8 - px8) : (px8 > w8 - r8 ? px8 - (w8 - r8) : 0);
    int32_t dy8 = (py8 < r8) ? (r8 - py8) : (py8 > h8 - r8 ? py8 - (h8 - r8) : 0);
    if (dx8 > 0 && dy8 > 0) return dx8 * dx8 + dy8 * dy8 <= r8 * r8;
    return true;
}

/*
 * rrect_pixel_cov - 4x4 supersampled coverage of one pixel of a rounded rect.
 *
 * lx, ly: pixel position in box-local coordinates (0 = box top-left pixel).
 * w8, h8, r8: box size and corner radius in 1/8 px (see subpixel_in_rrect).
 *
 * Samples 16 points on a 4x4 grid at 1/4-pixel spacing (offsets +1, +5, +9,
 * +13 in the 8x lattice) and counts how many fall inside the shape.  Returns
 * hits scaled to 0..255 (round-half-up).  0 = pixel fully outside, 255 =
 * fully inside; intermediate values feed blend_argb() as coverage.
 */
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

/*
 * rring_pixel_cov - 4x4 supersampled coverage of one pixel of a rounded-rect
 * border ring (outer rounded box minus the inner box inset by the border).
 *
 * bx/ly, w8, h8, r8: outer box in 1/8 px, as for rrect_pixel_cov.
 * bw8: border width in 1/8 px; iw8, ih8: inner box size; ir8: inner radius.
 *
 * A sample counts when it is inside the outer shape AND outside the inner one
 * (a sample inside the inner shape is the "hole" of the ring).  When the
 * inner box is degenerate (has_in false) every in-outer sample counts.  The
 * inner test uses the sample shifted by -bw8, i.e. coordinates in the inner
 * box's top-left frame.
 */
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

/*
 * clamp_radius - keep the corner radius geometrically valid for the box.
 *
 * radius: requested radius (may be negative or larger than the box).
 * bw, bh: box width/height in pixels.
 *
 * A radius larger than half the short side would produce overlapping corner
 * circles, so it is clamped to min(bw,bh)/2; negative values clamp to 0
 * (square corners).
 */
static int16_t clamp_radius(int16_t radius, int16_t bw, int16_t bh)
{
    int16_t max_r = (int16_t)((bw < bh ? bw : bh) / 2);
    if (radius > max_r) radius = max_r;
    return radius < 0 ? 0 : radius;
}

/* Software rounded-rectangle fill. Everything is tile-local: `clip` bounds the
 * writes, `box` is the node's full border box.
 *
 * 32-bit profile: straight rows are blended opaquely (blend_run); corner-band
 * rows use rrect_pixel_cov() supersampling per pixel.  The left and right
 * corner runs are kept separate so the middle stays on the fast path.
 * 16-bit profile: per-row row_inset() + opaque fill_run, no AA.
 */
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

/*
 * fill_rounded_ring - rounded-rectangle border stroke.
 *
 * Border ring: the outer rounded box minus the inner one (inset by bw, radius
 * shrunk by bw), so the stroke follows the corners instead of squaring them.
 *
 * buf, stride: tile buffer and row pitch (tile-local coords).
 * clip: tile-local window bounding all writes.
 * box: node border box (tile-local).
 * radius: requested outer corner radius, clamped by clamp_radius.
 * bw: border width in pixels; no-op when 0.
 * c: stroke color (32-bit profile blends by coverage; 16-bit opaque).
 *
 * 32-bit profile: a crisp fast path exists for radius==0 && opaque.  Otherwise
 * the corner band uses rring_pixel_cov() (outer minus inner supersampled),
 * where cspan = max(radius, bw) spans the band in which the stroke exists.
 * Top/bottom rows inside the inner box are painted as two edge runs; when the
 * inner box is degenerate the whole row is a single run.
 */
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

/*
 * to_local - convert a global-screen rectangle into tile-local coordinates.
 *
 * r: rectangle in global screen coordinates (any edge may be outside the
 *      tile; the caller clips separately).
 * tile: the tile being rendered; the result is relative to its top-left.
 *
 * Returns the translated rect unchanged (no clamping).  All write helpers in
 * this file index buf by tile-local offsets, so a global rect must pass
 * through here before use.
 */
static GuiRect to_local(GuiRect r, const GuiRect *tile)
{
    GuiRect o = { (int16_t)(r.x1 - tile->x1), (int16_t)(r.y1 - tile->y1),
                  (int16_t)(r.x2 - tile->x1), (int16_t)(r.y2 - tile->y1) };
    return o;
}

/*
 * paint_background - draw a node's background (fill only, no border).
 *
 * ctx: context; only its HAL fill_rect_cb is used.
 * buf, stride: tile buffer and row pitch; all rects tile-local.
 * clip: global clip window, converted to tile-local before use.
 * box: node border box in global coordinates.
 * st: resolved CSS values (bg_color, has_bg, radius).
 * tile: tile being rendered.
 *
 * 32-bit profile: alpha==0 is a no-op; radius==0 + opaque + HAL callback
 * takes the fast fill path, otherwise blend_fill_rect / fill_rounded_rect.
 * 16-bit profile: HAL fill when available, else the generic fill_rect.
 */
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

/*
 * paint_border - draw a node's border ring (no fill).
 *
 * buf, stride: tile buffer and row pitch.
 * clip: global clip window.
 * box: node border box (global).
 * st: resolved CSS (border_w, border_color, radius); no-op when border_w==0.
 * tile: tile being rendered.
 */
static void paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip,
                         const GuiRect *box, const CssComputed *st, const GuiRect *tile)
{
    if (st->border_w == 0) return;
    fill_rounded_ring(buf, stride, to_local(*clip, tile), to_local(*box, tile),
                      st->radius, st->border_w, st->border_color);
}

/*
 * draw_box_with_border - fill and/or border a rounded box, both clipped.
 *
 * buf, stride: tile buffer and row pitch.
 * tile: tile being rendered (rects are converted via to_local).
 * clip: global clip window.
 * box: border box in global coordinates.
 * radius: corner radius (clamped internally by the fill/ring helpers).
 * fill_c: fill color; drawn only when draw_fill is true.
 * draw_fill: fill the interior.
 * bw: border width in pixels; border is drawn only when bw > 0.
 * border_c: border color.
 *
 * The intersection of box and clip is computed once; the fill and the ring
 * share it.  32-bit profile uses the blending variants; 16-bit uses the
 * opaque HAL fill.
 */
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

/*
 * put_px_clipped - write one pixel, no-op when outside the clip window.
 *
 * buf, stride: tile buffer and row pitch.
 * tile: tile being rendered (x,y are global; indexing is tile-local).
 * clip: global clip window.
 * x, y: pixel to write (global coordinates).
 * c: color; the 32-bit profile blends with full coverage, the 16-bit profile
 *      overwrites opaquely.
 */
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

/*
 * put_px_cov - write one pixel with partial coverage (32-bit profile only).
 *
 * Same contract as put_px_clipped, plus:
 * cov: coverage 0..255; 0 is a no-op, otherwise blend_argb(dst, c, cov).
 */
#if EGUI_COLOR_DEPTH == 32
static void put_px_cov(GuiColor *buf, int16_t stride, const GuiRect *tile,
                       const GuiRect *clip, int16_t x, int16_t y, GuiColor c, uint8_t cov)
{
    if (cov == 0u || x < clip->x1 || x > clip->x2 || y < clip->y1 || y > clip->y2) return;
    GuiColor *dst = buf + (int32_t)(y - tile->y1) * stride + (x - tile->x1);
    *dst = blend_argb(*dst, c, cov);
}
#endif

/*
 * draw_disk - fill a solid circle of radius r centered at (cx, cy).
 *
 * buf, stride, tile, clip: tile buffer, row pitch, tile being rendered, and
 *      global clip window.
 * cx, cy, r: center and radius in pixels; r <= 0 degrades to a single pixel
 *      at (cx, cy).
 * c: color.
 *
 * The bounding box is clamped to the clip up front, then every pixel inside
 * is tested with the exact circle equation dx*dx+dy*dy <= r*r and written
 * via put_px_clipped (no AA; the disk is used for thick line brushes and
 * spinner knobs).
 */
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

/*
 * egui_draw_rect - fill a clipped axis-aligned rectangle (public API).
 *
 * buf, stride: caller-supplied tile buffer and row pitch (tile-local
 *      indexing).
 * tile: the tile being rendered; r is intersected with both *clip and the
 *      tile and must hit both for any write to occur.
 * clip: global clip window.
 * r: rectangle in global coordinates (inclusive).
 * color: 32-bit profile alpha-blends; 16-bit profile overwrites.
 */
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

/*
 * egui_draw_rrect - fill a clipped rounded rectangle (public API).
 *
 * buf, stride, tile, clip: as egui_draw_rect.
 * r: rectangle in global coordinates.
 * radius: corner radius in pixels; 0 dispatches to egui_draw_rect, otherwise
 *      fill_rounded_rect handles the AA/16-bit profiles.
 * color: fill color (blended on 32-bit, opaque on 16-bit).
 */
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

/*
 * egui_draw_rrect_border - draw a rounded-rectangle border stroke (public API).
 *
 * buf, stride, tile, clip: as egui_draw_rect.
 * r: rectangle in global coordinates.
 * radius: outer corner radius; border_w: stroke width in pixels (0 = no-op).
 * color: stroke color.
 *
 * Delegates to fill_rounded_ring, which keeps the stroke following the
 * corners (no squared-off inside edges).
 */
void egui_draw_rrect_border(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            GuiRect r, uint8_t radius, uint8_t border_w, GuiColor color)
{
    if (!buf || !tile || !clip || border_w == 0u) return;
    GuiRect c;
    if (!rect_intersect(r, *clip, &c) || !rect_intersect(c, *tile, &c)) return;
    fill_rounded_ring(buf, stride, to_local(c, tile), to_local(r, tile), (int16_t)radius,
                      (int16_t)border_w, color);
}

/*
 * egui_draw_line - Bresenham line with an optional disk brush (public API).
 *
 * buf, stride, tile, clip: as egui_draw_rect; the effective window is the
 *      intersection of clip and tile.
 * x0, y0, x1, y1: endpoints in global coordinates.
 * thickness: brush diameter in pixels; 1 (or 0 -> no-op) stamps a single
 *      pixel per step, >= 2 stamps a draw_disk of radius thickness/2 so the
 *      line gets round caps/joins.
 * color: stroke color.
 */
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

/*
 * egui_draw_circle - fill or outline a circle, with 32-bit-profile AA.
 *
 * buf, stride, tile, clip: as egui_draw_rect.
 * cx, cy: center (global coordinates).
 * radius: in pixels; negative is a no-op.
 * color: fill/stroke color.
 * filled: true fills the disk; false draws only the outermost pixel ring
 *      (annulus between radius-1 and radius).
 *
 * 32-bit profile: supersamples each pixel on a 4x4 lattice in 1/8-pixel
 * units (r8 = radius*8+4 centers the circle on the lattice); a pixel is
 * written with coverage = hits/16 scaled to 0..255 via put_px_cov.  For the
 * ring case a sample counts only when outside the inner circle ir8.
 * 16-bit profile: exact integer circle test, no AA.
 */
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

/*
 * sin_q12 - integer sine in Q12 fixed point, lookup-table based.
 *
 * deg: angle in whole degrees, any value (reduced mod 360, negative angles
 *      normalized into 0..359).
 *
 * Returns sin(deg) * 4096, rounded to the nearest integer, using the 91-entry
 * 0..90 degree table and quadrant symmetry.  Q12 gives sub-pixel precision
 * when scaled by a radius of up to a few thousand pixels (the table's max
 * value 4096 = 1.0 in Q12).
 */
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

/*
 * cos_q12 - integer cosine in Q12 fixed point (see sin_q12).
 *
 * deg: angle in whole degrees.
 *
 * Returns cos(deg) * 4096 as sin(deg+90).
 */
static int32_t cos_q12(int32_t deg)
{
    return sin_q12(deg + 90);
}

/*
 * arc_pt - project an angle onto a circle, Q12 fixed point.
 *
 * cx, cy: circle center in global coordinates.
 * r: radius in pixels.
 * deg: angle in degrees (0 = +x axis, clockwise positive in screen coords).
 * ox, oy: output point (rounded to whole pixels).
 *
 * Both components use round-half-away-from-zero: the +2048/-2048 bias is
 * applied to the Q12 value before dividing by 4096, so the result is the
 * nearest pixel to the true projection.
 */
static void arc_pt(int16_t cx, int16_t cy, int16_t r, int32_t deg, int16_t *ox, int16_t *oy)
{
    int32_t cv = cos_q12(deg);
    int32_t sv = sin_q12(deg);
    int32_t dx = ((int32_t)r * cv + (cv >= 0 ? 2048 : -2048)) / 4096;
    int32_t dy = ((int32_t)r * sv + (sv >= 0 ? 2048 : -2048)) / 4096;
    *ox = (int16_t)(cx + dx);
    *oy = (int16_t)(cy + dy);
}

/*
 * egui__arc_pt - public wrapper around arc_pt (used by ports/tests that need
 * a single projected point without rasterizing an arc).  Same parameters and
 * semantics as arc_pt.
 */
void egui__arc_pt(int16_t cx, int16_t cy, int16_t r, int32_t deg, int16_t *ox, int16_t *oy)
{
    arc_pt(cx, cy, r, deg, ox, oy);
}

/*
 * egui_draw_arc - draw a circular arc as a chain of short line segments.
 *
 * buf, stride, tile, clip: as egui_draw_rect.
 * cx, cy: center (global coordinates).
 * radius: circle radius in pixels (no-op when <= 0).
 * thickness: line brush diameter passed to egui_draw_line.
 * start_deg: starting angle in degrees.
 * sweep_deg: signed sweep in degrees; |sweep| is clamped to 360, sign sets
 *      direction; 0 is a no-op.
 * color: stroke color.
 *
 * The arc is tessellated in 3-degree steps (dir = ±3), the last segment
 * landing exactly on end_deg.  Each step is a straight segment, so a small
 * sweep looks polygonal; that is acceptable at UI scales.
 */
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

/*
 * draw_seg_2px - 2-pixel-tall segment (used for check marks, arrows and
 * spinbox +/- glyphs).
 *
 * buf, stride, tile, clip: tile buffer, row pitch, tile and global clip
 *      window.
 * x0, y0, x1, y1: endpoints of the segment in global coordinates.
 * c: color.
 *
 * Interpolates `steps` = max(|dx|, |dy|) samples between the endpoints and
 * writes each sample plus the pixel below it (py, py+1), giving a 2-px-thick
 * stroke with no gaps on diagonals.
 */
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

/*
 * paint_divider - render a horizontal/vertical divider node (thin filled box).
 *
 * ctx: unused (kept for a uniform paint_* signature).
 * buf, stride: tile buffer and row pitch.
 * tile: tile being rendered.
 * clip: global clip window.
 * n: the divider node (its full box n->x/n->y/n->w/n->h).
 * st: resolved CSS.  The color priority is bg_color when has_bg, else
 *      border_color when border_w > 0, else the depth-dependent default
 *      (ARGB 0xFFE2E8F0 / RGB565 0xDEFB).
 */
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

/*
 * egui_draw_image - blit a small image at native resolution (public API).
 *
 * buf, stride, tile, clip: tile buffer, row pitch, tile and global clip
 *      window.
 * dst_x, dst_y: top-left of the destination in global coordinates.
 * img: source image; supported formats are EGUI_IMG_ARGB8888 (alpha
 *      blended), EGUI_IMG_RGB565 (opaque, upscaled to the target depth) and
 *      EGUI_IMG_A8 (single-channel alpha mask tinted by `tint`).
 * tint: color used for A8 masks (per-pixel alpha from the source byte).
 *
 * The source/destination window is clamped against both clip and the tile so
 * a blit can never write outside its tile.  32-bit target: alpha 255 copies,
 * otherwise source-over ARGB blend.  16-bit target: RGB565 sources copy
 * directly; A8/ARGB sources go through blend_rgb565.
 */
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

/*
 * paint_image - render an image node: background/border, then the image
 * itself centered in the content box.
 *
 * ctx, idx: context and the image registry index (egui_image_get).
 * buf, stride: tile buffer and row pitch.
 * tile, clip: tile being rendered and global clip window.
 * n: the image node; st: resolved CSS (pad, border, colors).
 *
 * The image is placed at the top-left of the content box and offset to
 * center it when it is smaller than the box.  text_color acts as the tint
 * for A8 alpha masks.
 */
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

/*
 * paint_checkbox - render a checkbox node (indicator + optional label).
 *
 * ctx, buf, stride, tile, clip: as paint_image (ctx is needed for the font
 *      line height).
 * n: the checkbox node; ST_CHECKED in n->state toggles the mark.
 * st: resolved CSS.
 *
 * Layout: the indicator is a square of side ind = 14/18 px (chosen from the
 * font line height), clamped to n->h, placed at the left edge inset by pad
 * and vertically centered.  Checked state paints the box in the accent
 * color and draws a white two-segment check mark with draw_seg_2px; the
 * mark points are proportional to ind (22%,50% -> 42%,72% -> 76%,28%).
 * An optional label is painted left-aligned in the space right of the
 * indicator (egui_paint_str_in_rect).
 */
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

/*
 * paint_radio - render a radio node (circular indicator + optional label).
 *
 * ctx, buf, stride, tile, clip, n, st: as paint_checkbox.
 *
 * Layout: a circular indicator (radius ind/2) of the same ind size as a
 * checkbox, vertically centered at the left edge.  Checked: 2px accent ring
 * plus an inner dot (side ind-8, min 4) centered in the ring; the dot uses
 * the border color when one is set, otherwise the accent.  Unchecked: 2px
 * grey ring, white fill.  Label painted like a checkbox when present.
 */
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

/*
 * paint_switch - render a toggle switch node (track + knob + optional label).
 *
 * ctx, buf, stride, tile, clip, n, st: as paint_checkbox.
 *
 * Layout: a pill-shaped track (sw = 28/38 px wide, sh = 16/20 px tall, chosen
 * from the font line height and clamped to n->h) at the left edge, vertically
 * centered.  ON: green track (0xFF16A34A / 0x1407), OFF: grey track
 * (0xFF94A3B8 / 0x9517); st->bg_color overrides.  The knob is a white circle
 * of diameter sh-4, 2 px inset from the track edge, parked at the left when
 * off and the right when on.  Label painted to the right of the track.
 */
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

/*
 * find_draw_range - look up the value-range slot (min/max/value) that a
 * range-bound node (progress bar / slider) owns, by node index.
 *
 * ctx: context; idx: the node index.
 *
 * Linear scan over ctx->ranges (EGUI_MAX_RANGES small slots); NULL when the
 * node is not range-bound.  Callers fall back to a 0..100 range.
 */
static const GuiRangeSlot *find_draw_range(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (const GuiRangeSlot *)0;
}

/*
 * find_draw_select - look up the selection slot (value/selection count) that
 * a select-bound node owns, by node index.  Same scan semantics as
 * find_draw_range over ctx->selects; NULL when unbound.
 */
static const GuiSelectSlot *find_draw_select(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (const GuiSelectSlot *)0;
}

/*
 * paint_progress - render a progress-bar node.
 *
 * ctx, idx: context and the owning node's index (for the range slot).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: the track is the node box (radius defaults to h/2, i.e. a pill);
 * grey 0xFFE2E8F0/0xDEFB when no bg_color.  The filled portion is a rounded
 * rect from the left edge whose width is (val-min)/(max-min) of the inner
 * width (border-aware), clamped into the track.  Fill color: st->bg_color or
 * the accent; the fill radius is shrunk by the border width.
 */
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

/*
 * paint_slider - render a slider node (single or dual thumb).
 *
 * ctx, idx: context and the owning node's index (for the range slot).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: a 6 px tall rail centered vertically, inset by tr=8 px on both
 * sides (the knob radius) so the knob never overhangs the node; the inset
 * is dropped when the rail would be empty.  Track color: st->bg_color or
 * grey 0xFFCBD5E1/0xCE79; the accent (fill + knob ring) is st->text_color
 * unless white.
 *
 * Single thumb: the fill runs from the rail start to the value position
 * (linear map of [min,max] onto the rail); the knob is a 16 px white circle
 * (radius tr) with a 2 px ring — the ring turns the focus color when
 * ST_FOCUSED + border_w.
 *
 * Dual thumb (rs->dual): value and high_value mark two thumbs; the fill
 * spans between them and each thumb gets a ring colored by its active
 * thumb index (rs->active_thumb).
 */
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

/*
 * paint_select - render a select/combobox node (closed state).
 *
 * ctx, idx: context and the owning node's index (for the selection slot
 *      and the open_select bookkeeping).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: background + border of the full box, then the current label —
 * ss->options[ss->selected] when a selection slot is bound, otherwise
 * n->text — left-aligned in the content box (right edge reserved 18 px for
 * the chevron).  The chevron is two 2 px segments forming a "v" (closed) or
 * a "^" (open, when ctx->open_select == idx), centered on the right edge.
 */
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

/*
 * paint_select_popup - render the open dropdown list of a select node.
 *
 * ctx, idx: context and the owning node index; egui_select_popup_rect
 *      computes the popup's global rect pr and per-row height ih (returns
 *      false when the popup is closed for this idx).
 * tile: tile being rendered; pclip is the intersection of pr and the tile,
 *      which bounds every write.
 *
 * The popup frame: rounded box (radius 8 default), white bg (a semi-opaque
 * 32-bit bg is forced opaque, alpha 255, so the list is readable over any
 * background), 1 px grey edge.  Each row is 4 px inset; the hovered row
 * (ctx->select_hover_item) and the selected row (ss->selected) get a
 * rounded highlight (light-blue / blue respectively, semi-transparent on
 * 32-bit).  Row labels are painted via egui_paint_str_in_rect.
 */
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

/*
 * paint_scrollbar - render a scrollable area's scrollbars (desktop-only).
 *
 * ctx, idx: context and the scroll node index.
 * buf, stride, tile, clip_bounds: tile buffer, row pitch, tile, and the
 *      global clip window (scrollbars are painted even when the content
 *      clip would hide them).
 *
 * egui_scrollbar_rects / egui_scrollbar_h_rects produce the vertical/horizontal
 * track+thumb rects; each is clipped against clip_bounds and drawn as a
 * rounded (r=2) semi-transparent overlay:
 *   track: 0x2664748B (very faint grey)
 *   thumb: 0x9964748B idle, 0xCC2563EB hot (the matching sb_hover/sb_drag
 *           axis is active for this node).
 */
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

/*
 * paint_menu - render every open menu level (menubar drop-downs, including
 * nested submenus up to the max submenu depth).
 *
 * ctx: context; the open menu stack lives in ctx->menu.
 * tile: tile being rendered; every rect is intersected with the tile.
 * buf, stride: tile buffer and row pitch.
 *
 * Per level: the frame is a rounded (r=8) near-white box with a 1 px grey
 * edge.  Rows are 26 px (desktop) / 20 px otherwise; separators are 9 px.
 * Gutter L widens to 22 px when any item is checkable, gutter R to 18 px
 * when any item has a submenu.  A row highlights (rounded, light blue) when
 * hovered or when it is the open submenu's parent; a checked item gets a
 * 2-segment check mark, a shortcut is right-aligned at 12 px in the muted
 * color, the label is left-aligned at 13 px (muted when disabled), and a
 * submenu gets a ">" chevron drawn with two 1 px segments.
 */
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

/*
 * paint_menubar - render a menubar node: the bar itself and its top-level
 * entries (the open dropdowns are drawn separately by paint_menu).
 *
 * ctx, idx: context and the owning menubar node index (for the menubar
 *      slot lookup).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: bar background (default light 0xFFF8FAFC/0xF7BE) + border; when
 * there is no border a 1 px bottom line (the default edge color) is drawn
 * instead.  Each entry (egui_menubar_item_rect) highlights with a rounded
 * light-blue when open (ctx->menu open for this menubar) or a grey hover
 * bg when ST_HOVERED + matching hover_idx; labels are centered, accent
 * colored while open, default text color otherwise.
 */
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

/*
 * paint_node - full node paint dispatch (forward declaration; see the body
 * below).  Paints one node's visuals into a tile: background, border, then
 * the tag-specific content (text, widgets, lists, scrollbars, toasts, ...).
 *
 * ctx: context; idx: node index.
 * tile: tile being rendered (all indexing is tile-local).
 * clip_bounds: global clip window.
 * buf, stride: tile buffer and row pitch.
 */
static void paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds,
                       GuiColor *buf, int16_t stride);

/*
 * egui__paint_node - public entry: paint one node into a tile.
 *
 * Same parameters as paint_node; delegates to it.  Ports use this for
 * partial repaints of a single node's tile.
 */
void egui__paint_node(GuiCtx *ctx, GuiIdx idx, GuiRect tile, GuiRect clip_bounds,
                      GuiColor *buf, int16_t stride)
{
    paint_node(ctx, idx, tile, clip_bounds, buf, stride);
}

/*
 * egui__paint_backdrop - fill a tile with the modal/dim backdrop.
 *
 * tile: tile being rendered (the fill spans the whole tile in local coords).
 * buf, stride: tile buffer and row pitch.
 *
 * 32-bit: blends 0x780F172A (dark blue-grey, ~47% alpha) over the whole
 * tile.  16-bit: writes an opaque dark pixel row by row (the depth has no
 * alpha channel).
 */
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

/*
 * paint_modal_overlay - paint a modal dialog's backdrop and the dialog node
 * itself, for a tile.
 *
 * ctx: context; the modal state (open flag + dialog node) lives in
 *      ctx->modal.
 * tile: tile being rendered; the dialog is painted against the whole tile as
 *      its clip (the tile itself provides the windowing).
 * buf, stride: tile buffer and row pitch.
 *
 * No-op when no modal is open.  The dialog node is painted with the tile as
 * clip_bounds so its own content clips correctly; the backdrop goes under
 * it.
 */
static void paint_modal_overlay(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_modal_is_open(ctx)) return;
    egui__paint_backdrop(tile, buf, stride);
    paint_node(ctx, ctx->modal.node, tile, tile, buf, stride);
}

/*
 * paint_tooltip - paint the active tooltip for a tile.
 *
 * ctx: context; egui_tooltip_rect gives the tooltip box (false when none),
 *      egui_get_tooltip the text of ctx->tooltip_node.
 * tile: tile being rendered; the tooltip box is intersected with it.
 * buf, stride: tile buffer and row pitch.
 *
 * The tooltip is a dark rounded box (0xF20F172A, 1 px 0xFF334155 edge) with
 * the text white, 12 px, wrapped, 8/5 px inset.
 */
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

/*
 * paint_toast - paint the active toast notification for a tile.
 *
 * ctx: context; egui_toast_rect gives the toast box (false when none).
 * tile: tile being rendered; the toast is intersected with it.
 * buf, stride: tile buffer and row pitch.
 *
 * The toast is a dark rounded box (0xF21E293B, 8 px radius) whose 1 px edge
 * is the kind's accent color (success/warn/error/info); a 3 px rounded
 * accent bar runs down the left edge, and the message text is white, 13 px,
 * wrapped, left-aligned with 16/8 px inset.
 */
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

/*
 * has_bound_input - does an editable-text slot bound to this node exist?
 *
 * ctx: context (used in the non-desktop path to scan ctx->inputs).
 * idx: the node index.
 * n: the node (desktop builds bind inputs directly on the node).
 *
 * Desktop: n->input_slot is valid when below EGUI_MAX_INPUTS.  Embedded
 * (non-desktop) builds have no per-node input field, so the answer comes
 * from scanning ctx->inputs for a slot whose node field is idx with a live
 * buffer.
 */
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

/*
 * find_draw_tabs - look up the tab strip slot that a tabs node owns, by
 * node index.  Same scan semantics as find_draw_range over ctx->tabs; NULL
 * when the node is not bound to a tab strip.
 */
static const GuiTabsSlot *find_draw_tabs(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (const GuiTabsSlot *)0;
}

/*
 * i16_to_str - format an int16 into a NUL-terminated buffer, no stdio.
 *
 * val: value to format (full int16 range).
 * suffix: appended after the digits, or NULL for none.
 * out: destination; cap: its capacity in bytes.  When cap is too small the
 *      output is truncated to cap-1 chars + NUL (the suffix drops off
 *      first; the number keeps as many trailing digits as fit).
 *
 * Digits are generated backwards into a 16-byte scratch buffer (more than
 * enough for INT16_MIN + sign), then copied forward with the '-' prepended
 * when negative.
 */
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

/*
 * paint_tabs - render a tab strip node: frame, tab pills, close buttons,
 * and the prev/next scroll arrows for an overflowing strip.
 *
 * ctx, idx: context and the owning node index (tab strip slot lookup).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Frame: light rounded box (default 0xFFF1F5F9/0xEF7D), bottom hairline
 * when borderless.  Each tab pill (egui_tabs_item_rect) is rounded and
 * colored by state: active = white bg + accent, hovered = grey highlight,
 * otherwise transparent.  A closable tab shows an "x" (two crossed 2 px
 * segments) on its right; the close button hot area is from the same
 * rect call (close_r) and highlights red-ish on hover.  When the strip
 * overflows, the prev/next arrows (egui_tabs_scroll_info) are painted in
 * the 2 px segment style.
 */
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

/*
 * paint_spinbox - render a stepper node: value text flanked by -/+ buttons.
 *
 * ctx, idx: context and the owning node index (range slot for the value).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: white rounded box (r=6 default, 1 px grey edge when borderless).
 * Two equal square buttons (width = inner height, clamped 20..32 and to a
 * third of the width) sit on the left and right edges; the center shows
 * the value via i16_to_str (n->text acts as a suffix, e.g. "%").  The
 * left button carries a minus glyph (a 2 px horizontal bar), the right a
 * plus glyph (horizontal + vertical bars); glyphs dim to the muted color
 * when the value is at min/max.  Button colors come from ST_HOVERED/
 * ST_PRESSED + ctx->spin_hover_part/spin_press_part (-1 left, +1 right).
 * 1 px separator hairlines frame the value column.
 */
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

/*
 * paint_canvas - render a custom-canvas node: frame, then the user draw
 * callback.
 *
 * ctx, idx: context and the owning node index; the registered callback is
 *      looked up in ctx->canvases (a GuiCanvasDrawFn per node).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * The node's background/border are painted first; then the registered
 * callback is invoked with the content rect (inner = box inset by pad +
 * border, clipped to `clip`), the tile and clip, and ctx->user_data.  No
 * callback registered means no content.
 */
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

/*
 * paint_spinner - render an animated "loading" spinner node.
 *
 * ctx: context; ctx->anim_ms drives the rotation (no repaint needed from
 *      the caller; the host ticks the animation clock).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: a full grey track circle (radius = min(inner w,h)/2 - 2, min 4;
 * thickness 3 when rad >= 14, else 2) and a 250-degree foreground arc in
 * the text color (accent when the text color is white).  The arc start
 * angle is (anim_ms * 360 / 900) % 360, i.e. one revolution per 900 ms.
 */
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

/*
 * find_draw_list - look up the list-view slot that a list node owns, by
 * node index.  Same scan semantics as find_draw_range over ctx->lists;
 * NULL when the node is not a bound list.
 */
static const GuiListSlot *find_draw_list(const GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (const GuiListSlot *)0;
}

/*
 * paint_list - render a list-view node: frame, columns, and visible rows.
 *
 * ctx, idx: context and the owning node index (list slot lookup).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: a white rounded frame (1 px grey edge when borderless) with an
 * optional 8 px vertical scrollbar gutter on the right when the content
 * overflows (egui_list_viewport gives the scrolled body rect + max_scroll).
 * Column x/widths come from egui_list_col_rects (max EGUI_LIST_MAX_COLS).
 * Rows inside the visible viewport are painted via find_draw_list's
 * data provider (row height from egui_list_row_height): the selected row
 * gets a blue highlight, the hovered row a grey one, and each cell's text
 * is clipped to its column box.
 */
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

/*
 * paint_node - paint one node (and its descendants) into a tile.
 *
 * ctx: context (node tree, styles, widget state).
 * idx: node index to paint.
 * tile: tile being rendered; every write is bounded by the tile.
 * clip_bounds: global clip window for this node's subtree (the caller's
 *      clip; a scrolling container passes its content viewport).
 * buf, stride: tile buffer and row pitch.
 *
 * Dispatch on n->tag: each widget tag has a dedicated paint_* function
 * (checkbox, slider, list, ...); tags owned by other translation units
 * (splitter, accordion, tree, textarea, keyboard, roller, pageview, arc,
 * led, chart, gauge, combobox, datepicker, colorpicker, segmented, chip,
 * breadcrumb, pagination, gridview, richtext) call their public
 * egui__<tag>_paint.  A plain TAG_INPUT with a bound input slot paints the
 * editable text via egui_paint_input; anything else with n->text paints
 * the label via egui_paint_text_ex; a bare node with bg/border only gets
 * the frame.
 *
 * Children: in-flow children are painted before absolutely positioned ones
 * (z-order); modal/popover/drawer children are skipped here — they belong to
 * the overlay pass in egui_render_rect.  The child clip is the container's
 * content viewport when overflow is hidden (or the pageview viewport), so
 * scrollable content clips at the container edge.  Desktop overflow-hidden
 * nodes get their scrollbar overlays painted last (paint_scrollbar).
 *
 * No-op when the node is hidden (w/h <= 0, i.e. display:none or unsized) or
 * when its resolved style says display == 1 (hidden).
 */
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
        } else if (n->tag == TAG_DOCVIEW) {
            egui__docview_paint(ctx, idx, buf, stride, &tile, &clip, n, &st);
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

/*
 * egui_render_rect - render a screen sub-rect into a ping-pong tile pair
 * (public API, per-tile pipeline).
 *
 * ctx: context; a pending relayout is executed first (egui_layout).
 * r: screen region to repaint, inclusive; it is clamped into the screen
 *      bounds — a region that misses the screen entirely is a no-op.
 * tile_bufs: two tile buffers of EGUI_TILE_H rows, stride = r width; the
 *      buffers are ping-ponged (buf_idx ^= 1) so the HAL flush can double-
 *      buffer.
 *
 * Per tile row band: when the root is not opaque+square-cornered covering
 * the band, the band is cleared to black first (semi-transparent roots must
 * not show stale tile data underneath).  Then the node tree is painted
 * (paint_node on the root, clipped to the tile), followed by every open
 * overlay in z-order: drawer, modal, popover, message box, select popup,
 * combobox popup, menu, tooltip, toast.  Each band ends with
 * ctx->hal.flush_cb(&tile, buf) so the port can upload/merge the tile.
 */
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
        if (egui_autocomplete_is_open(ctx)) {
            egui__autocomplete_paint(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_menu_is_open(ctx)) {
            paint_menu(ctx, tile, tile_bufs[buf_idx], stride);
        }
        if (egui_cmdpalette_is_open(ctx)) {
            egui__cmdpalette_paint(ctx, tile, tile_bufs[buf_idx], stride);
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

/*
 * egui_render_frame - dirty-driven frame entry point (public API).
 *
 * ctx: context; tile_bufs: two tile buffers (as egui_render_rect).
 *
 * A pending relayout invalidates the whole screen first: node geometry may
 * move anywhere, so the pre-layout dirty rect cannot know where nodes used
 * to be — repaint the full frame once.  Otherwise the frame renders only
 * ctx->dirty_rect (the union of invalidated regions since the last frame)
 * and clears the dirty flag.  A frame with no relayout and no dirty rect
 * is a no-op (nothing uploaded to the HAL).
 */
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