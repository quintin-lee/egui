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
 * converted by egui__to_local(); writes into a tile buffer always use tile-local
 * offsets.  Alpha blending is ARGB8888 at 32-bit depth, RGB565 at 16-bit
 * depth; rounded-rect antialiasing (4x4 subpixel supersampling) and overflow
 * scrollbars only compile when EGUI_COLOR_DEPTH == 32 or on desktop.
 */
#include "core/egui_internal.h"

#if EGUI_COLOR_DEPTH == 32 && EGUI_DESKTOP
#include "core/egui_gamma_lut.h"

static GuiColor blend_a8_gamma(GuiColor dst, GuiColor src, uint8_t cov)
{
    uint32_t src_a = (src >> 24) & 0xFFu;
    uint32_t eff_a = (src_a * (uint32_t)cov + 127u) / 255u;
    if (eff_a == 0u) return dst;
    if (eff_a >= 255u) return src | 0xFF000000u;
    uint32_t inv_a = 255u - eff_a;
    uint32_t sr = egui__srgb_to_lin[(src >> 16) & 0xFFu];
    uint32_t sg = egui__srgb_to_lin[(src >> 8) & 0xFFu];
    uint32_t sb = egui__srgb_to_lin[src & 0xFFu];
    uint32_t dr = egui__srgb_to_lin[(dst >> 16) & 0xFFu];
    uint32_t dg = egui__srgb_to_lin[(dst >> 8) & 0xFFu];
    uint32_t db = egui__srgb_to_lin[dst & 0xFFu];
    uint32_t r = egui__lin_to_srgb[(sr * eff_a + dr * inv_a + 127u) / 255u];
    uint32_t g = egui__lin_to_srgb[(sg * eff_a + dg * inv_a + 127u) / 255u];
    uint32_t b = egui__lin_to_srgb[(sb * eff_a + db * inv_a + 127u) / 255u];
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}
#endif

#if EGUI_DESKTOP
static struct {
    uint16_t scale_q8;
    GuiRect phys_tile;
    int16_t phys_stride;
} g_dpi;

static struct {
    const GuiRenderBackend *backend;
    uint16_t scale_q8;
} g_gpu;

void egui__gpu_begin_frame(const GuiRenderBackend *backend, uint16_t scale_q8)
{
    g_gpu.backend = backend;
    g_gpu.scale_q8 = (scale_q8 > 256u) ? scale_q8 : 256u;
}

void egui__gpu_end_frame(void)
{
    g_gpu.backend = (const GuiRenderBackend *)0;
    g_gpu.scale_q8 = 0u;
}

const GuiRenderBackend *egui__gpu_backend(void)
{
    return g_gpu.backend;
}

void egui__dpi_begin_tile(uint16_t scale_q8, const GuiRect *phys_tile, int16_t phys_stride)
{
    g_dpi.scale_q8 = scale_q8;
    g_dpi.phys_tile = *phys_tile;
    g_dpi.phys_stride = phys_stride;
}

void egui__dpi_end_tile(void)
{
    g_dpi.scale_q8 = 0u;
}

uint16_t egui__dpi_scale_q8(void)
{
    return (g_dpi.scale_q8 > 256u) ? g_dpi.scale_q8 : 256u;
}

GuiRect egui__dpi_phys_tile(void)
{
    return g_dpi.phys_tile;
}

int16_t egui__dpi_phys_stride(void)
{
    return g_dpi.phys_stride;
}

static inline bool dpi_active(void)
{
    return g_dpi.scale_q8 > 256u;
}

static inline GuiRect dpi_rect(GuiRect r)
{
    int32_t s = (int32_t)g_dpi.scale_q8;
    return (GuiRect){
        (int16_t)(((int32_t)r.x1 * s + 128) >> 8),
        (int16_t)(((int32_t)r.y1 * s + 128) >> 8),
        (int16_t)((((int32_t)(r.x2 + 1) * s + 128) >> 8) - 1),
        (int16_t)((((int32_t)(r.y2 + 1) * s + 128) >> 8) - 1)
    };
}

static inline int16_t dpi_pt(int16_t v)
{
    return (int16_t)(((int32_t)v * (int32_t)g_dpi.scale_q8 + 128) >> 8);
}

static inline int16_t dpi_dim(int16_t v)
{
    if (v <= 0) return 0;
    int32_t d = ((int32_t)v * (int32_t)g_dpi.scale_q8 + 128) >> 8;
    return (d < 1) ? 1 : (int16_t)d;
}
#endif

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
 * egui__blend_fill_rect - alpha-blend an axis-aligned rectangle (32-bit depth
 * profile).  Opaque (alpha 255) falls back to the HAL solid fill; alpha 0 or
 * an inverted rect is a no-op; otherwise each row goes through blend_hline.
 */
void egui__blend_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c)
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
void egui__fill_rounded_rect(GuiColor *buf, int16_t stride, GuiRect clip, GuiRect box,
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
 * egui__paint_background - draw a node's background (fill only, no border).
 *
 * ctx: context; only its HAL fill_rect_cb is used.
 * buf, stride: tile buffer and row pitch; all rects tile-local.
 * clip: global clip window, converted to tile-local before use.
 * box: node border box in global coordinates.
 * st: resolved CSS values (bg_color, has_bg, radius).
 * tile: tile being rendered.
 *
 * 32-bit profile: alpha==0 is a no-op; radius==0 + opaque + HAL callback
 * takes the fast fill path, otherwise egui__blend_fill_rect / egui__fill_rounded_rect.
 * 16-bit profile: HAL fill when available, else the generic fill_rect.
 */
void egui__paint_background(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *clip,
                             const GuiRect *box, const CssComputed *st, const GuiRect *tile)
{
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_rrect) {
        if (((st->bg_color >> 24) & 0xFFu) == 0u) return;
        g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, *box, st->radius,
                                  st->bg_color, true, 0, 0u);
        return;
    }
#endif
    const GuiHal *hal = &ctx->hal;
    GuiRect sclip = *clip, sbox = *box;
    int16_t srad = st->radius;
#if EGUI_DESKTOP
    if (dpi_active()) {
        sclip = dpi_rect(*clip);
        sbox = dpi_rect(*box);
        srad = dpi_dim(st->radius);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
        if (!egui__rect_intersect(sclip, *tile, &sclip)) return;
    }
#endif
    GuiRect r = egui__to_local(sclip, tile);
#if EGUI_COLOR_DEPTH == 32
    uint32_t alpha = (st->bg_color >> 24) & 0xFFu;
    if (alpha == 0u) return;
    if (srad == 0) {
        if (alpha == 255u && hal->fill_rect_cb) {
            hal->fill_rect_cb(buf, stride, &r, st->bg_color);
        } else {
            egui__blend_fill_rect(buf, stride, r, st->bg_color);
        }
    } else {
        egui__fill_rounded_rect(buf, stride, r, egui__to_local(sbox, tile), srad, st->bg_color);
    }
#else
    if (srad == 0 && hal->fill_rect_cb) {
        hal->fill_rect_cb(buf, stride, &r, st->bg_color);
    } else if (srad == 0) {
        egui_hal_fill_rect(buf, stride, r, st->bg_color);
    } else {
        egui__fill_rounded_rect(buf, stride, r, egui__to_local(sbox, tile), srad, st->bg_color);
    }
#endif
}

/*
 * egui__paint_border - draw a node's border ring (no fill).
 *
 * buf, stride: tile buffer and row pitch.
 * clip: global clip window.
 * box: node border box (global).
 * st: resolved CSS (border_w, border_color, radius); no-op when border_w==0.
 * tile: tile being rendered.
 */
void egui__paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip,
                         const GuiRect *box, const CssComputed *st, const GuiRect *tile)
{
    if (st->border_w == 0) return;
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_rrect) {
        g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, *box, st->radius,
                                  0u, false, st->border_w, st->border_color);
        return;
    }
#endif
    GuiRect sclip = *clip, sbox = *box;
    int16_t srad = st->radius, sbw = st->border_w;
#if EGUI_DESKTOP
    if (dpi_active()) {
        sclip = dpi_rect(*clip);
        sbox = dpi_rect(*box);
        srad = dpi_dim(st->radius);
        sbw = dpi_dim(st->border_w);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
        if (!egui__rect_intersect(sclip, *tile, &sclip)) return;
    }
#endif
    fill_rounded_ring(buf, stride, egui__to_local(sclip, tile), egui__to_local(sbox, tile),
                      srad, sbw, st->border_color);
}

/*
 * egui__draw_box_with_border - fill and/or border a rounded box, both clipped.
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
void egui__draw_box_with_border(GuiColor *buf, int16_t stride, const GuiRect *tile,
                                 const GuiRect *clip, GuiRect box, int16_t radius,
                                 GuiColor fill_c, bool draw_fill, int16_t bw, GuiColor border_c)
{
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_rrect) {
        g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, box, radius,
                                  fill_c, draw_fill, bw, border_c);
        return;
    }
#endif
    GuiRect sclip = *clip;
#if EGUI_DESKTOP
    if (dpi_active()) {
        box = dpi_rect(box);
        sclip = dpi_rect(*clip);
        radius = dpi_dim(radius);
        bw = dpi_dim(bw);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
        if (!egui__rect_intersect(sclip, *tile, &sclip)) return;
    }
#endif
    GuiRect c;
    if (!egui__rect_intersect(box, sclip, &c)) return;
    if (draw_fill) {
#if EGUI_COLOR_DEPTH == 32
        if (radius == 0) egui__blend_fill_rect(buf, stride, egui__to_local(c, tile), fill_c);
        else egui__fill_rounded_rect(buf, stride, egui__to_local(c, tile), egui__to_local(box, tile), radius, fill_c);
#else
        if (radius == 0) egui_hal_fill_rect(buf, stride, egui__to_local(c, tile), fill_c);
        else egui__fill_rounded_rect(buf, stride, egui__to_local(c, tile), egui__to_local(box, tile), radius, fill_c);
#endif
    }
    if (bw > 0) {
        fill_rounded_ring(buf, stride, egui__to_local(c, tile), egui__to_local(box, tile), radius, bw, border_c);
    }
}

static void put_px_raw(GuiColor *buf, int16_t stride, const GuiRect *tile,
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
 * egui__put_px_clipped - write one pixel, no-op when outside the clip window.
 *
 * buf, stride: tile buffer and row pitch.
 * tile: tile being rendered (x,y are global; indexing is tile-local).
 * clip: global clip window.
 * x, y: pixel to write (global coordinates).
 * c: color; the 32-bit profile blends with full coverage, the 16-bit profile
 *      overwrites opaquely.
 */
void egui__put_px_clipped(GuiColor *buf, int16_t stride, const GuiRect *tile,
                           const GuiRect *clip, int16_t x, int16_t y, GuiColor c)
{
#if EGUI_DESKTOP
    if (dpi_active()) {
        GuiRect pr = dpi_rect((GuiRect){ x, y, x, y });
        GuiRect sclip = dpi_rect(*clip);
        GuiRect eff;
        if (!egui__rect_intersect(sclip, g_dpi.phys_tile, &eff)) return;
        for (int16_t py = pr.y1; py <= pr.y2; py++) {
            for (int16_t px = pr.x1; px <= pr.x2; px++) {
                put_px_raw(buf, g_dpi.phys_stride, &g_dpi.phys_tile, &eff, px, py, c);
            }
        }
        return;
    }
#endif
    put_px_raw(buf, stride, tile, clip, x, y, c);
}

/*
 * put_px_cov - write one pixel with partial coverage (32-bit profile only).
 *
 * Same contract as egui__put_px_clipped, plus:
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
 * via egui__put_px_clipped (no AA; the disk is used for thick line brushes and
 * spinner knobs).
 */
static void draw_disk(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t r, GuiColor c)
{
    if (r <= 0) {
        put_px_raw(buf, stride, tile, clip, cx, cy, c);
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
                put_px_raw(buf, stride, tile, clip, x, y, c);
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
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_rrect) {
        g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, r, 0, color, true, 0, 0u);
        return;
    }
#endif
    GuiRect sclip = *clip;
#if EGUI_DESKTOP
    if (dpi_active()) {
        r = dpi_rect(r);
        sclip = dpi_rect(*clip);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
    GuiRect c;
    if (!egui__rect_intersect(r, sclip, &c) || !egui__rect_intersect(c, *tile, &c)) return;
#if EGUI_COLOR_DEPTH == 32
    egui__blend_fill_rect(buf, stride, egui__to_local(c, tile), color);
#else
    egui_hal_fill_rect(buf, stride, egui__to_local(c, tile), color);
#endif
}

/*
 * egui_draw_rrect - fill a clipped rounded rectangle (public API).
 *
 * buf, stride, tile, clip: as egui_draw_rect.
 * r: rectangle in global coordinates.
 * radius: corner radius in pixels; 0 dispatches to egui_draw_rect, otherwise
 *      egui__fill_rounded_rect handles the AA/16-bit profiles.
 * color: fill color (blended on 32-bit, opaque on 16-bit).
 */
void egui_draw_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     GuiRect r, uint8_t radius, GuiColor color)
{
    if (!buf || !tile || !clip) return;
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_rrect) {
        g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, r, (int16_t)radius,
                                  color, true, 0, 0u);
        return;
    }
#endif
    GuiRect sclip = *clip;
    int16_t srad = (int16_t)radius;
#if EGUI_DESKTOP
    if (dpi_active()) {
        r = dpi_rect(r);
        sclip = dpi_rect(*clip);
        srad = dpi_dim((int16_t)radius);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
    GuiRect c;
    if (!egui__rect_intersect(r, sclip, &c) || !egui__rect_intersect(c, *tile, &c)) return;
    if (srad == 0) {
#if EGUI_COLOR_DEPTH == 32
        egui__blend_fill_rect(buf, stride, egui__to_local(c, tile), color);
#else
        egui_hal_fill_rect(buf, stride, egui__to_local(c, tile), color);
#endif
        return;
    }
    egui__fill_rounded_rect(buf, stride, egui__to_local(c, tile), egui__to_local(r, tile), srad, color);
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
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_rrect) {
        g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, r, (int16_t)radius,
                                  0u, false, (int16_t)border_w, color);
        return;
    }
#endif
    GuiRect sclip = *clip;
    int16_t srad = (int16_t)radius, sbw = (int16_t)border_w;
#if EGUI_DESKTOP
    if (dpi_active()) {
        r = dpi_rect(r);
        sclip = dpi_rect(*clip);
        srad = dpi_dim((int16_t)radius);
        sbw = dpi_dim((int16_t)border_w);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
    GuiRect c;
    if (!egui__rect_intersect(r, sclip, &c) || !egui__rect_intersect(c, *tile, &c)) return;
    fill_rounded_ring(buf, stride, egui__to_local(c, tile), egui__to_local(r, tile), srad,
                      sbw, color);
}

#if EGUI_COLOR_DEPTH == 32
static int32_t shadow_isqrt32(uint32_t n)
{
    uint32_t x = n, y = (x + 1u) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return (int32_t)x;
}
#endif

void egui_draw_shadow_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            GuiRect r, uint8_t radius, uint8_t elevation)
{
#if EGUI_COLOR_DEPTH == 32
    if (!buf || !tile || !clip || elevation == 0u || r.x1 > r.x2 || r.y1 > r.y2) return;
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_shadow) {
        g_gpu.backend->draw_shadow(g_gpu.backend->user, *clip, r, radius, elevation);
        return;
    }
#endif
    static const int16_t k_spread[4] = { 0, 6, 12, 20 };
    static const int16_t k_dy[4]     = { 0, 2,  4,  8 };
    static const uint32_t k_alpha[4] = { 0, 28u, 42u, 56u };
    uint8_t el = (elevation > 3u) ? 3u : elevation;
    int16_t spread = k_spread[el];
    int16_t dy = k_dy[el];
    uint32_t base_a = k_alpha[el];
    int16_t rad = (int16_t)radius;
    GuiRect sclip = *clip;
#if EGUI_DESKTOP
    if (dpi_active()) {
        r = dpi_rect(r);
        sclip = dpi_rect(*clip);
        rad = dpi_dim(rad);
        spread = dpi_dim(spread);
        dy = dpi_dim(dy);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
    if (spread <= 0) return;
    GuiRect sr = { r.x1, (int16_t)(r.y1 + dy), r.x2, (int16_t)(r.y2 + dy) };
    GuiRect outer = { (int16_t)(sr.x1 - spread), (int16_t)(sr.y1 - spread),
                      (int16_t)(sr.x2 + spread), (int16_t)(sr.y2 + spread) };
    GuiRect eff;
    if (!egui__rect_intersect(outer, sclip, &eff) || !egui__rect_intersect(eff, *tile, &eff)) return;

    int16_t rw = (int16_t)(sr.x2 - sr.x1 + 1);
    int16_t rh = (int16_t)(sr.y2 - sr.y1 + 1);
    if (rad > rw / 2) rad = (int16_t)(rw / 2);
    if (rad > rh / 2) rad = (int16_t)(rh / 2);
    if (rad < 0) rad = 0;

    int16_t ix1 = (int16_t)(sr.x1 + rad);
    int16_t ix2 = (int16_t)(sr.x2 - rad);
    int16_t iy1 = (int16_t)(sr.y1 + rad);
    int16_t iy2 = (int16_t)(sr.y2 - rad);
    int16_t cx1 = (int16_t)(r.x1 + rad);
    int16_t cx2 = (int16_t)(r.x2 - rad);
    int16_t cy1 = (int16_t)(r.y1 + rad);
    int16_t cy2 = (int16_t)(r.y2 - rad);
    uint32_t sp2 = (uint32_t)spread * (uint32_t)spread;

    for (int16_t y = eff.y1; y <= eff.y2; y++) {
        GuiColor *drow = buf + (int32_t)(y - tile->y1) * stride;
        bool in_cy = (cy1 <= cy2 && y >= cy1 && y <= cy2);
        int32_t dy_c = (y < iy1) ? (iy1 - y) : ((y > iy2) ? (y - iy2) : 0);
        for (int16_t x = eff.x1; x <= eff.x2; x++) {
            if (in_cy && cx1 <= cx2 && x == cx1) {
                x = cx2;
                continue;
            }
            int32_t dx = (x < ix1) ? (ix1 - x) : ((x > ix2) ? (x - ix2) : 0);
            int32_t dist;
            if (dx == 0 && dy_c == 0) {
                dist = 0;
            } else if (dx == 0) {
                dist = dy_c - rad;
            } else if (dy_c == 0) {
                dist = dx - rad;
            } else {
                dist = shadow_isqrt32((uint32_t)(dx * dx + dy_c * dy_c)) - rad;
            }
            if (dist < 0) dist = 0;
            if (dist >= spread) continue;
            uint32_t t = (uint32_t)(spread - dist);
            uint32_t a = (base_a * t * t) / sp2;
            if (a > 0u) {
                drow[x - tile->x1] = blend_argb(drow[x - tile->x1], 0xFF000000u, (uint8_t)a);
            }
        }
    }
#else
    (void)buf; (void)stride; (void)tile; (void)clip;
    (void)r; (void)radius; (void)elevation;
#endif
}

static void draw_line_raw(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                          int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t thickness,
                          GuiColor color)
{
    GuiRect eff;
    if (!egui__rect_intersect(*clip, *tile, &eff)) return;

    int16_t r_brush = (int16_t)((thickness > 1) ? (thickness / 2) : 0);
    int32_t dx = (x1 >= x0) ? ((int32_t)x1 - x0) : ((int32_t)x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = (y1 >= y0) ? -((int32_t)y1 - y0) : -((int32_t)y0 - y1);
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;
    int32_t cx = x0, cy = y0;

    for (;;) {
        if (r_brush == 0) {
            put_px_raw(buf, stride, tile, &eff, (int16_t)cx, (int16_t)cy, color);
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

void egui_draw_line(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t thickness,
                    GuiColor color)
{
    if (!buf || !tile || !clip || thickness == 0u) return;
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_line) {
        g_gpu.backend->draw_line(g_gpu.backend->user, *clip, x0, y0, x1, y1,
                                 (int16_t)thickness, color);
        return;
    }
#endif
    GuiRect sclip = *clip;
    int16_t sth = (int16_t)thickness;
#if EGUI_DESKTOP
    if (dpi_active()) {
        x0 = dpi_pt(x0);
        y0 = dpi_pt(y0);
        x1 = dpi_pt(x1);
        y1 = dpi_pt(y1);
        sth = dpi_dim((int16_t)thickness);
        sclip = dpi_rect(*clip);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
    draw_line_raw(buf, stride, tile, &sclip, x0, y0, x1, y1, sth, color);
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
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_circle) {
        g_gpu.backend->draw_circle(g_gpu.backend->user, *clip, cx, cy, radius, color, filled);
        return;
    }
#endif
    GuiRect sclip = *clip;
#if EGUI_DESKTOP
    if (dpi_active()) {
        cx = dpi_pt(cx);
        cy = dpi_pt(cy);
        radius = dpi_dim(radius);
        sclip = dpi_rect(*clip);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
    GuiRect eff;
    if (!egui__rect_intersect(sclip, *tile, &eff)) return;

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
                put_px_raw(buf, stride, tile, &eff, x, y, color);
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
    GuiRect sclip = *clip;
    int16_t sth = (int16_t)thickness;
#if EGUI_DESKTOP
    if (dpi_active()) {
        cx = dpi_pt(cx);
        cy = dpi_pt(cy);
        radius = dpi_dim(radius);
        sth = dpi_dim((int16_t)thickness);
        sclip = dpi_rect(*clip);
        tile = &g_dpi.phys_tile;
        stride = g_dpi.phys_stride;
    }
#endif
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
        draw_line_raw(buf, stride, tile, &sclip, px, py, nx, ny, sth, color);
        px = nx;
        py = ny;
        cur = next;
    }
}

/*
 * egui__draw_seg_2px - 2-pixel-tall segment (used for check marks, arrows and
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
void egui__draw_seg_2px(GuiColor *buf, int16_t stride, const GuiRect *tile,
                         const GuiRect *clip, int16_t x0, int16_t y0,
                         int16_t x1, int16_t y1, GuiColor c)
{
#if EGUI_DESKTOP
    if (dpi_active()) {
        GuiRect sclip = dpi_rect(*clip);
        draw_line_raw(buf, g_dpi.phys_stride, &g_dpi.phys_tile, &sclip,
                      dpi_pt(x0), dpi_pt(y0), dpi_pt(x1), dpi_pt(y1),
                      dpi_dim(2), c);
        return;
    }
#endif
    int16_t dx = (int16_t)(x1 - x0);
    int16_t dy = (int16_t)(y1 - y0);
    int16_t adx = dx < 0 ? (int16_t)(-dx) : dx;
    int16_t ady = dy < 0 ? (int16_t)(-dy) : dy;
    int16_t steps = adx > ady ? adx : ady;
    if (steps <= 0) {
        put_px_raw(buf, stride, tile, clip, x0, y0, c);
        return;
    }
    for (int16_t i = 0; i <= steps; i++) {
        int16_t px = (int16_t)(x0 + (int32_t)dx * i / steps);
        int16_t py = (int16_t)(y0 + (int32_t)dy * i / steps);
        put_px_raw(buf, stride, tile, clip, px, py, c);
        put_px_raw(buf, stride, tile, clip, px, (int16_t)(py + 1), c);
    }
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
#if EGUI_DESKTOP
    if (g_gpu.backend && g_gpu.backend->draw_image) {
        g_gpu.backend->draw_image(g_gpu.backend->user, *clip, dst_x, dst_y, img, tint);
        return;
    }
    if (dpi_active()) {
        int32_t s = (int32_t)g_dpi.scale_q8;
        GuiRect dr = dpi_rect((GuiRect){ dst_x, dst_y,
                                         (int16_t)(dst_x + (int16_t)img->w - 1),
                                         (int16_t)(dst_y + (int16_t)img->h - 1) });
        GuiRect sclip = dpi_rect(*clip);
        GuiRect pt = g_dpi.phys_tile;
        int16_t pstride = g_dpi.phys_stride;
        int32_t x1 = dr.x1, y1 = dr.y1, x2 = dr.x2, y2 = dr.y2;
        if ((int32_t)sclip.x1 > x1) x1 = sclip.x1;
        if ((int32_t)sclip.y1 > y1) y1 = sclip.y1;
        if ((int32_t)sclip.x2 < x2) x2 = sclip.x2;
        if ((int32_t)sclip.y2 < y2) y2 = sclip.y2;
        if ((int32_t)pt.x1 > x1) x1 = pt.x1;
        if ((int32_t)pt.y1 > y1) y1 = pt.y1;
        if ((int32_t)pt.x2 < x2) x2 = pt.x2;
        if ((int32_t)pt.y2 < y2) y2 = pt.y2;
        if (x1 > x2 || y1 > y2) return;
        int32_t lx0 = x1 - (int32_t)pt.x1;
        int32_t count = x2 - x1 + 1;
        for (int32_t y = y1; y <= y2; y++) {
            int32_t sy = ((y - (int32_t)dr.y1) * 256) / s;
            if (sy >= (int32_t)img->h) sy = (int32_t)img->h - 1;
            GuiColor *dst_row = buf + (y - (int32_t)pt.y1) * (int32_t)pstride + lx0;
            for (int32_t i = 0; i < count; i++) {
                int32_t sx = (((x1 + i) - (int32_t)dr.x1) * 256) / s;
                if (sx >= (int32_t)img->w) sx = (int32_t)img->w - 1;
                int32_t src_off = sy * (int32_t)img->w + sx;
                if (img->format == EGUI_IMG_ARGB8888) {
                    uint32_t p = ((const uint32_t *)img->pixels)[src_off];
                    uint32_t a = (p >> 24) & 0xFFu;
                    if (a == 255u) dst_row[i] = p;
                    else if (a > 0u) dst_row[i] = blend_argb(dst_row[i], p, 255u);
                } else if (img->format == EGUI_IMG_RGB565) {
                    uint16_t p = ((const uint16_t *)img->pixels)[src_off];
                    uint32_t r5 = (uint32_t)((p >> 11) & 0x1Fu);
                    uint32_t g6 = (uint32_t)((p >> 5) & 0x3Fu);
                    uint32_t b5 = (uint32_t)(p & 0x1Fu);
                    dst_row[i] = 0xFF000000u | (((r5 << 3) | (r5 >> 2)) << 16) |
                                 (((g6 << 2) | (g6 >> 4)) << 8) | ((b5 << 3) | (b5 >> 2));
                } else if (img->format == EGUI_IMG_A8) {
                    uint8_t a = ((const uint8_t *)img->pixels)[src_off];
                    if (a > 0u) dst_row[i] = blend_a8_gamma(dst_row[i], tint, a);
                }
            }
        }
        return;
    }
#endif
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
#if EGUI_COLOR_DEPTH == 32 && EGUI_DESKTOP
                dst_row[i] = blend_a8_gamma(dst_row[i], tint, a);
#elif EGUI_COLOR_DEPTH == 32
                dst_row[i] = blend_argb(dst_row[i], tint, a);
#else
                dst_row[i] = blend_rgb565(dst_row[i], tint, a);
#endif
            }
        }
    }
}

void egui__paint_scrollbar_box(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip,
                               GuiRect track, GuiRect thumb, uint8_t axis)
{
    if (!ctx || !buf || !tile || !clip) return;
#if EGUI_DESKTOP
    bool hot = ((ctx->sb_hover_node == idx && ctx->sb_hover_axis == axis) ||
                (ctx->sb_drag_node == idx && ctx->sb_drag_axis == axis));
    uint8_t alpha = hot ? 255u : ((ctx->sb_active_node == idx) ? ctx->sb_alpha : 0u);
    if (alpha == 0u) return;
    if (hot) {
        GuiRect tr_clip;
        if (egui__rect_intersect(track, *clip, &tr_clip)) {
            egui_draw_rrect(buf, stride, tile, &tr_clip, track, 3u, 0x2664748Bu);
        }
    }
    if (axis == 0u && thumb.x2 - thumb.x1 >= 5) thumb.x1 = (int16_t)(thumb.x1 + 1);
    else if (axis == 1u && thumb.y2 - thumb.y1 >= 5) thumb.y1 = (int16_t)(thumb.y1 + 1);
    GuiRect th_clip;
    if (egui__rect_intersect(thumb, *clip, &th_clip)) {
        uint32_t base_a = hot ? 0xCCu : 0x99u;
        uint32_t eff_a = (base_a * (uint32_t)alpha + 127u) / 255u;
        uint32_t rgb = hot ? 0x2563EBu : 0x64748Bu;
        GuiColor th_c = (GuiColor)((eff_a << 24) | rgb);
        egui_draw_rrect(buf, stride, tile, &th_clip, thumb, 3u, th_c);
    }
#else
    (void)axis;
    GuiRect tclip;
    if (egui__rect_intersect(track, *clip, &tclip)) {
        GuiColor tr_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x2664748Bu : 0xDEFBu);
        bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
        GuiColor th_c = hot
                            ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xCC2563EBu : 0x1A7Bu)
                            : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x9964748Bu : 0x7BEFu);
        egui_draw_rrect(buf, stride, tile, &tclip, track, 2u, tr_c);
        GuiRect hclip;
        if (egui__rect_intersect(thumb, *clip, &hclip)) {
            egui_draw_rrect(buf, stride, tile, &hclip, thumb, 2u, th_c);
        }
    }
#endif
}

void egui_paint_icon(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     GuiRect box, GuiIconId icon, GuiColor color)
{
    if (!buf || !tile || !clip || icon == EGUI_ICON_NONE) return;
    int16_t bw = (int16_t)(box.x2 - box.x1 + 1);
    int16_t bh = (int16_t)(box.y2 - box.y1 + 1);
    int16_t sz = (bw < bh) ? bw : bh;
    if (sz < 8) return;
    if (sz > 18) sz = 18;
    int16_t x = (int16_t)(box.x1 + (bw - sz) / 2);
    int16_t y = (int16_t)(box.y1 + (bh - sz) / 2);
    int16_t x2 = (int16_t)(x + sz - 1);
    int16_t y2 = (int16_t)(y + sz - 1);
    int16_t cx = (int16_t)(x + sz / 2);
    int16_t cy = (int16_t)(y + sz / 2);
    int16_t p = (sz >= 14) ? 2 : 1;

    switch (icon) {
    case EGUI_ICON_SIDEBAR: {
        GuiRect fr = { (int16_t)(x + p), (int16_t)(y + p), (int16_t)(x2 - p), (int16_t)(y2 - p) };
        egui_draw_rrect_border(buf, stride, tile, clip, fr, 2u, 1u, color);
        int16_t div_x = (int16_t)(fr.x1 + (fr.x2 - fr.x1) / 3);
        egui_draw_line(buf, stride, tile, clip, div_x, fr.y1, div_x, fr.y2, 1u, color);
        break;
    }
    case EGUI_ICON_PLUS:
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y + p + 1), cx, (int16_t)(y2 - p - 1), 2u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x + p + 1), cy, (int16_t)(x2 - p - 1), cy, 2u, color);
        break;
    case EGUI_ICON_SEND:
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y2 - p - 1), cx, (int16_t)(y + p + 1), 2u, color);
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y + p + 1), (int16_t)(x + p + 1), cy, 2u, color);
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y + p + 1), (int16_t)(x2 - p - 1), cy, 2u, color);
        break;
    case EGUI_ICON_STOP: {
        GuiRect sq = { (int16_t)(x + p + 2), (int16_t)(y + p + 2),
                       (int16_t)(x2 - p - 2), (int16_t)(y2 - p - 2) };
        egui_draw_rrect(buf, stride, tile, clip, sq, 2u, color);
        break;
    }
    case EGUI_ICON_COPY: {
        GuiRect back = { (int16_t)(x + p), (int16_t)(y + p), (int16_t)(x2 - p - 3), (int16_t)(y2 - p - 3) };
        GuiRect front = { (int16_t)(x + p + 3), (int16_t)(y + p + 3), (int16_t)(x2 - p), (int16_t)(y2 - p) };
        egui_draw_rrect_border(buf, stride, tile, clip, back, 2u, 1u, color);
        egui_draw_rrect_border(buf, stride, tile, clip, front, 2u, 1u, color);
        break;
    }
    case EGUI_ICON_CHECK:
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x + p + 1), cy,
                       (int16_t)(cx - 1), (int16_t)(y2 - p - 2), 2u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 1), (int16_t)(y2 - p - 2),
                       (int16_t)(x2 - p - 1), (int16_t)(y + p + 2), 2u, color);
        break;
    case EGUI_ICON_CLOSE:
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x + p + 2), (int16_t)(y + p + 2),
                       (int16_t)(x2 - p - 2), (int16_t)(y2 - p - 2), 2u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x2 - p - 2), (int16_t)(y + p + 2),
                       (int16_t)(x + p + 2), (int16_t)(y2 - p - 2), 2u, color);
        break;
    case EGUI_ICON_PAPERCLIP: {
        GuiRect r1 = { (int16_t)(cx - 3), (int16_t)(y + p + 1), (int16_t)(cx + 3), (int16_t)(y2 - p - 1) };
        egui_draw_rrect_border(buf, stride, tile, clip, r1, 3u, 1u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 1), (int16_t)(y + p + 4),
                       (int16_t)(cx - 1), (int16_t)(y2 - p - 3), 1u, color);
        break;
    }
    case EGUI_ICON_SUN:
        egui_draw_circle(buf, stride, tile, clip, cx, cy, (int16_t)(sz / 4), color, false);
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y + 1), cx, (int16_t)(y + 2), 1u, color);
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y2 - 2), cx, (int16_t)(y2 - 1), 1u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x + 1), cy, (int16_t)(x + 2), cy, 1u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x2 - 2), cy, (int16_t)(x2 - 1), cy, 1u, color);
        break;
    case EGUI_ICON_MOON:
        egui_draw_arc(buf, stride, tile, clip, cx, cy, (int16_t)(sz / 3), 2u, 40, 240, color);
        break;
    case EGUI_ICON_COMMAND: {
        GuiRect cbox = { (int16_t)(cx - 3), (int16_t)(cy - 3), (int16_t)(cx + 3), (int16_t)(cy + 3) };
        egui_draw_rrect_border(buf, stride, tile, clip, cbox, 1u, 1u, color);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy - 4), 2, color, false);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx + 4), (int16_t)(cy - 4), 2, color, false);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy + 4), 2, color, false);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx + 4), (int16_t)(cy + 4), 2, color, false);
        break;
    }
    case EGUI_ICON_ARROW_DOWN:
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(y + p + 1), cx, (int16_t)(y2 - p - 1), 2u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x + p + 1), cy, cx, (int16_t)(y2 - p - 1), 2u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(x2 - p - 1), cy, cx, (int16_t)(y2 - p - 1), 2u, color);
        break;
    case EGUI_ICON_FOLDER: {
        GuiRect tab = { (int16_t)(x + p), (int16_t)(y + p + 1), (int16_t)(cx - 1), (int16_t)(y + p + 3) };
        GuiRect body = { (int16_t)(x + p), (int16_t)(y + p + 3), (int16_t)(x2 - p), (int16_t)(y2 - p) };
        egui_draw_rrect(buf, stride, tile, clip, tab, 1u, color);
        egui_draw_rrect_border(buf, stride, tile, clip, body, 2u, 1u, color);
        break;
    }
    case EGUI_ICON_FILE: {
        GuiRect page = { (int16_t)(x + p + 1), (int16_t)(y + p), (int16_t)(x2 - p - 1), (int16_t)(y2 - p) };
        egui_draw_rrect_border(buf, stride, tile, clip, page, 2u, 1u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(page.x1 + 3), (int16_t)(cy - 1),
                       (int16_t)(page.x2 - 3), (int16_t)(cy - 1), 1u, color);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(page.x1 + 3), (int16_t)(cy + 2),
                       (int16_t)(page.x2 - 3), (int16_t)(cy + 2), 1u, color);
        break;
    }
    case EGUI_ICON_SEARCH:
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 1), (int16_t)(cy - 1),
                         (int16_t)(sz / 4), color, false);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 2), (int16_t)(cy + 2),
                       (int16_t)(x2 - p), (int16_t)(y2 - p), 2u, color);
        break;
    default:
        break;
    }
}

