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
#include <stddef.h>

#if EGUI_COLOR_DEPTH == 32 && EGUI_DESKTOP
#include "core/egui_gamma_lut.h"

/**
 * Linear-light sRGB gamma-corrected alpha blend (`src` over `dst` weighted by coverage `cov`).
 * Converts both RGB colors via `egui__srgb_to_lin`, interpolates in 12-bit linear intensity,
 * and maps back to opaque 8-bit sRGB via `egui__lin_to_srgb`.
 * @param dst  Destination ARGB8888 pixel.
 * @param src  Source ARGB8888 color (alpha channel supplies base opacity).
 * @param cov  Coverage factor `[0..255]` multiplied against `src` alpha.
 * @return     Opaque ARGB8888 blended pixel.
 */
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
#if defined(_MSC_VER)
#define EGUI_TLS __declspec(thread)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_THREADS__)
#define EGUI_TLS _Thread_local
#else
#define EGUI_TLS
#endif

static EGUI_TLS struct {
    uint16_t scale_q8;
    GuiRect phys_tile;
    int16_t phys_stride;
} g_dpi;

static EGUI_TLS struct {
    const GuiRenderBackend *backend;
    uint16_t scale_q8;
} g_gpu;

/**
 * [Desktop only] Latch an active GPU render backend for the current frame pass.
 * @param backend   GPU backend vtable (or NULL for software rendering).
 * @param scale_q8  Viewport HiDPI scale in Q8 (`>= 256`).
 */
void egui__gpu_begin_frame(const GuiRenderBackend *backend, uint16_t scale_q8)
{
    g_gpu.backend = backend;
    g_gpu.scale_q8 = (scale_q8 > 256u) ? scale_q8 : 256u;
}

/** [Desktop only] Clear per-frame GPU backend state after tile rendering finishes. */
void egui__gpu_end_frame(void)
{
    g_gpu.backend = (const GuiRenderBackend *)0;
    g_gpu.scale_q8 = 0u;
}

/** [Desktop only] Return the currently latched GPU render backend, or NULL in SW mode. */
const GuiRenderBackend *egui__gpu_backend(void)
{
    return g_gpu.backend;
}

/** [Desktop only] Return the active GPU frame HiDPI scale in Q8 (`>= 256`). */
uint16_t egui__gpu_scale_q8(void)
{
    return (g_gpu.scale_q8 > 256u) ? g_gpu.scale_q8 : 256u;
}

/**
 * [Desktop only] Record HiDPI physical tile bounds and stride for the active tile raster pass.
 * @param scale_q8     Scale factor in Q8 fixed-point (`256 == 1.0x`).
 * @param phys_tile    Tile bounding box in physical framebuffer pixels.
 * @param phys_stride  Row stride of the physical tile buffer in pixels.
 */
void egui__dpi_begin_tile(uint16_t scale_q8, const GuiRect *phys_tile, int16_t phys_stride)
{
    g_dpi.scale_q8 = scale_q8;
    g_dpi.phys_tile = *phys_tile;
    g_dpi.phys_stride = phys_stride;
}

/** [Desktop only] Reset per-tile HiDPI scaling state at end of tile pass. */
void egui__dpi_end_tile(void)
{
    g_dpi.scale_q8 = 0u;
}

/** [Desktop only] Return active tile HiDPI scale in Q8 (`>= 256`). */
uint16_t egui__dpi_scale_q8(void)
{
    return (g_dpi.scale_q8 > 256u) ? g_dpi.scale_q8 : 256u;
}

/** [Desktop only] Return the active physical tile rectangle set by `egui__dpi_begin_tile`. */
GuiRect egui__dpi_phys_tile(void)
{
    return g_dpi.phys_tile;
}

/** [Desktop only] Return the active physical tile buffer stride in pixels. */
int16_t egui__dpi_phys_stride(void)
{
    return g_dpi.phys_stride;
}

/** [Desktop only] Return true when non-1x HiDPI physical pixel scaling is active. */
static inline bool dpi_active(void)
{
    return g_dpi.scale_q8 > 256u;
}

/** [Desktop only] Convert inclusive logical `GuiRect` to inclusive physical pixels via Q8 scale. */
static inline GuiRect dpi_rect(GuiRect r)
{
    int32_t s = (int32_t)g_dpi.scale_q8;
    return (GuiRect){egui__clamp_i16((int32_t)(((int64_t)r.x1 * s + 128) >> 8)),
                     egui__clamp_i16((int32_t)(((int64_t)r.y1 * s + 128) >> 8)),
                     egui__clamp_i16((int32_t)((((int64_t)r.x2 + 1) * s + 128) >> 8) - 1),
                     egui__clamp_i16((int32_t)((((int64_t)r.y2 + 1) * s + 128) >> 8) - 1)};
}

/** [Desktop only] Scale a positive pixel dimension (radius/border width) by active Q8 DPI. */
static inline int16_t dpi_dim(int16_t v)
{
    if (v <= 0) return 0;
    int64_t d = ((int64_t)v * (int32_t)g_dpi.scale_q8 + 128) >> 8;
    if (d < 1) return 1;
    if (d > 32767) return 32767;
    return (int16_t)d;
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
    if (!buf || stride <= 0 || r.x1 > r.x2 || r.y1 > r.y2 || r.y1 < 0) return;
    if (r.x1 < 0) r.x1 = 0;
    if (r.x2 >= stride) r.x2 = (int16_t)(stride - 1);
    if (r.x1 > r.x2) return;
    for (int32_t y = r.y1; y <= r.y2; y++) {
        GuiColor *row = buf + y * stride + r.x1;
        for (int32_t x = r.x1; x <= r.x2; x++)
            *row++ = c;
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
void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y,
                         GuiColor c)
{
    if (!buf || stride <= 0 || y < 0 || x1 > x2) return;
    if (x1 < 0) x1 = 0;
    if (x2 >= stride) x2 = (int16_t)(stride - 1);
    if (x1 > x2) return;
    GuiColor *row = buf + (int32_t)y * stride + x1;
    for (int16_t x = x1; x <= x2; x++)
        *row++ = c;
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
    int32_t v = 2 * (int32_t)(radius - dy) - 1; /* doubled vertical distance */
    int16_t dx = 0;
    while (dx < radius) {
        int32_t u = 2 * (int32_t)(radius - dx) - 1; /* doubled horizontal distance */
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
    if (!buf || stride <= 0 || y < 0 || x1 > x2 || a == 0u) return;
    if (x1 < 0) x1 = 0;
    if (x2 >= stride) x2 = (int16_t)(stride - 1);
    if (x1 > x2) return;
    if (a == 255u) {
        egui_hal_draw_hline(buf, stride, x1, x2, y, c);
        return;
    }
    GuiColor *row = buf + (int32_t)y * stride;
    for (int16_t x = x1; x <= x2; x++)
        row[x] = blend_argb(row[x], c, 255u);
}

/*
 * egui__blend_fill_rect - alpha-blend an axis-aligned rectangle (32-bit depth
 * profile).  Opaque (alpha 255) falls back to the HAL solid fill; alpha 0 or
 * an inverted rect is a no-op; otherwise each row goes through blend_hline.
 */
void egui__blend_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c)
{
#if EGUI_DESKTOP
    if (g_gpu.backend) return;
#endif
    uint32_t a = (c >> 24) & 0xFFu;
    if (!buf || stride <= 0 || r.y1 < 0 || r.x1 > r.x2 || r.y1 > r.y2 || a == 0u) return;
    if (r.x1 < 0) r.x1 = 0;
    if (r.x2 >= stride) r.x2 = (int16_t)(stride - 1);
    if (r.x1 > r.x2) return;
    if (a == 255u) {
        egui_hal_fill_rect(buf, stride, r, c);
        return;
    }
    for (int32_t y = r.y1; y <= r.y2; y++)
        blend_hline(buf, stride, r.x1, r.x2, (int16_t)y, c);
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
    if (dx8 > 0 && dy8 > 0) {
        return (int64_t)dx8 * (int64_t)dx8 + (int64_t)dy8 * (int64_t)dy8 <=
               (int64_t)r8 * (int64_t)r8;
    }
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
static uint8_t rrect_pixel_cov(int32_t lx, int32_t ly, int32_t w8, int32_t h8, int32_t r8)
{
    int32_t hits = 0;
    int32_t bx8 = lx * 8;
    int32_t by8 = ly * 8;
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
static uint8_t rring_pixel_cov(int32_t lx, int32_t ly, int32_t w8, int32_t h8, int32_t r8,
                               int32_t bw8, int32_t iw8, int32_t ih8, int32_t ir8)
{
    int32_t hits = 0;
    int32_t bx8 = lx * 8;
    int32_t by8 = ly * 8;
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
static int16_t clamp_radius(int16_t radius, int32_t bw, int32_t bh)
{
    int32_t max_r = (bw < bh ? bw : bh) / 2;
    if (max_r > 32767) max_r = 32767;
    if (radius > max_r) radius = (int16_t)max_r;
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
    if (!buf || stride <= 0 || clip.y1 < 0 || clip.x1 > clip.x2 || clip.y1 > clip.y2) return;
    if (clip.x1 < 0) clip.x1 = 0;
    if (clip.x2 >= stride) clip.x2 = (int16_t)(stride - 1);
    if (clip.x1 > clip.x2) return;
    int32_t bx1 = box.x1, by1 = box.y1, bx2 = box.x2, by2 = box.y2;
    int32_t bw = bx2 - bx1 + 1;
    int32_t bh = by2 - by1 + 1;
    if (bw <= 0 || bh <= 0) return;
    if ((int32_t)clip.y1 < by1) clip.y1 = (int16_t)by1;
    if ((int32_t)clip.y2 > by2) clip.y2 = (int16_t)by2;
    if (clip.y1 > clip.y2) return;
    radius = clamp_radius(radius, bw, bh);
#if EGUI_COLOR_DEPTH == 32
    if (((c >> 24) & 0xFFu) == 0u) return;
    int32_t w8 = bw * 8, h8 = bh * 8, r8 = (int32_t)radius * 8;
    int32_t lc_end = bx1 + radius - 1;
    int32_t rc_beg = bx2 - radius + 1;
    for (int32_t y = clip.y1; y <= clip.y2; y++) {
        bool in_corner_y = (y < by1 + radius) || (y > by2 - radius);
        if (!in_corner_y) {
            int32_t mx1 = (bx1 > clip.x1) ? bx1 : clip.x1;
            int32_t mx2 = (bx2 < clip.x2) ? bx2 : clip.x2;
            if (mx1 <= mx2) blend_hline(buf, stride, (int16_t)mx1, (int16_t)mx2, (int16_t)y, c);
            continue;
        }
        GuiColor *row = buf + y * stride;
        int32_t ly = y - by1;
        int32_t lx_beg = (bx1 > clip.x1) ? bx1 : clip.x1;
        int32_t lx_end = (lc_end < clip.x2) ? lc_end : clip.x2;
        for (int32_t x = lx_beg; x <= lx_end; x++) {
            uint8_t cov = rrect_pixel_cov(x - bx1, ly, w8, h8, r8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
        int32_t mx1 = bx1 + radius;
        int32_t mx2 = bx2 - radius;
        if (mx1 < clip.x1) mx1 = clip.x1;
        if (mx2 > clip.x2) mx2 = clip.x2;
        if (mx1 <= mx2) blend_hline(buf, stride, (int16_t)mx1, (int16_t)mx2, (int16_t)y, c);
        int32_t rx_beg = (rc_beg > clip.x1) ? rc_beg : clip.x1;
        int32_t rx_end = (bx2 < clip.x2) ? bx2 : clip.x2;
        if (rx_beg <= lc_end) rx_beg = lc_end + 1;
        for (int32_t x = rx_beg; x <= rx_end; x++) {
            uint8_t cov = rrect_pixel_cov(x - bx1, ly, w8, h8, r8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
    }
#else
    for (int32_t y = clip.y1; y <= clip.y2; y++) {
        int16_t inset = row_inset((int16_t)y, box.y1, box.y2, radius);
        int32_t rx1 = bx1 + inset;
        int32_t rx2 = bx2 - inset;
        if (rx1 < clip.x1) rx1 = clip.x1;
        if (rx2 > clip.x2) rx2 = clip.x2;
        if (rx1 <= rx2) egui_hal_draw_hline(buf, stride, (int16_t)rx1, (int16_t)rx2, (int16_t)y, c);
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
    if (!buf || stride <= 0 || clip.y1 < 0 || clip.x1 > clip.x2 || clip.y1 > clip.y2 || bw <= 0) {
        return;
    }
    if (clip.x1 < 0) clip.x1 = 0;
    if (clip.x2 >= stride) clip.x2 = (int16_t)(stride - 1);
    if (clip.x1 > clip.x2) return;
    int32_t bx1 = box.x1, by1 = box.y1, bx2 = box.x2, by2 = box.y2;
    int32_t box_w = bx2 - bx1 + 1;
    int32_t box_h = by2 - by1 + 1;
    if (box_w <= 0 || box_h <= 0) return;
    radius = clamp_radius(radius, box_w, box_h);
    int32_t in_x1 = bx1 + bw, in_y1 = by1 + bw, in_x2 = bx2 - bw, in_y2 = by2 - bw;
    int16_t in_r = (int16_t)(radius - bw);
    if (in_r < 0) in_r = 0;
#if EGUI_COLOR_DEPTH == 32
    if (((c >> 24) & 0xFFu) == 0u) return;
    if (radius == 0 && ((c >> 24) & 0xFFu) == 0xFFu) {
        /* fast crisp path when radius is 0 */
        for (int32_t y = clip.y1; y <= clip.y2; y++) {
            if (in_x1 > in_x2 || y < in_y1 || y > in_y2) {
                int32_t rx1 = (bx1 > clip.x1) ? bx1 : clip.x1;
                int32_t rx2 = (bx2 < clip.x2) ? bx2 : clip.x2;
                if (rx1 <= rx2)
                    egui_hal_draw_hline(buf, stride, (int16_t)rx1, (int16_t)rx2, (int16_t)y, c);
            } else {
                int32_t l1 = (bx1 > clip.x1) ? bx1 : clip.x1;
                int32_t l2 = (in_x1 - 1 < clip.x2) ? (in_x1 - 1) : clip.x2;
                if (l1 <= l2)
                    egui_hal_draw_hline(buf, stride, (int16_t)l1, (int16_t)l2, (int16_t)y, c);
                int32_t r1 = (in_x2 + 1 > clip.x1) ? (in_x2 + 1) : clip.x1;
                int32_t r2 = (bx2 < clip.x2) ? bx2 : clip.x2;
                if (r1 <= r2)
                    egui_hal_draw_hline(buf, stride, (int16_t)r1, (int16_t)r2, (int16_t)y, c);
            }
        }
        return;
    }
    int32_t w8 = box_w * 8, h8 = box_h * 8, r8 = (int32_t)radius * 8;
    int32_t bw8 = (int32_t)bw * 8;
    int32_t iw8 = w8 - 2 * bw8, ih8 = h8 - 2 * bw8, ir8 = (int32_t)in_r * 8;
    int16_t cspan = radius > bw ? radius : bw;
    for (int32_t y = clip.y1; y <= clip.y2; y++) {
        bool top_bot_band = (in_x1 > in_x2 || y < in_y1 || y > in_y2);
        bool in_corner_y = (y < by1 + cspan) || (y > by2 - cspan);
        if (!in_corner_y) {
            if (top_bot_band) {
                int32_t rx1 = (bx1 > clip.x1) ? bx1 : clip.x1;
                int32_t rx2 = (bx2 < clip.x2) ? bx2 : clip.x2;
                if (rx1 <= rx2) blend_hline(buf, stride, (int16_t)rx1, (int16_t)rx2, (int16_t)y, c);
            } else {
                int32_t l1 = (bx1 > clip.x1) ? bx1 : clip.x1;
                int32_t l2 = (in_x1 - 1 < clip.x2) ? (in_x1 - 1) : clip.x2;
                if (l1 <= l2) blend_hline(buf, stride, (int16_t)l1, (int16_t)l2, (int16_t)y, c);
                int32_t r1 = (in_x2 + 1 > clip.x1) ? (in_x2 + 1) : clip.x1;
                int32_t r2 = (bx2 < clip.x2) ? bx2 : clip.x2;
                if (r1 <= r2) blend_hline(buf, stride, (int16_t)r1, (int16_t)r2, (int16_t)y, c);
            }
            continue;
        }
        GuiColor *row = buf + y * stride;
        int32_t ly = y - by1;
        int32_t lc_end = bx1 + cspan - 1;
        int32_t rc_beg = bx2 - cspan + 1;
        int32_t lx_beg = (bx1 > clip.x1) ? bx1 : clip.x1;
        int32_t lx_end = (lc_end < clip.x2) ? lc_end : clip.x2;
        for (int32_t x = lx_beg; x <= lx_end; x++) {
            uint8_t cov = rring_pixel_cov(x - bx1, ly, w8, h8, r8, bw8, iw8, ih8, ir8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
        if (top_bot_band) {
            int32_t mx1 = bx1 + cspan;
            int32_t mx2 = bx2 - cspan;
            if (mx1 < clip.x1) mx1 = clip.x1;
            if (mx2 > clip.x2) mx2 = clip.x2;
            if (mx1 <= mx2) blend_hline(buf, stride, (int16_t)mx1, (int16_t)mx2, (int16_t)y, c);
        }
        int32_t rx_beg = (rc_beg > clip.x1) ? rc_beg : clip.x1;
        int32_t rx_end = (bx2 < clip.x2) ? bx2 : clip.x2;
        if (rx_beg <= lc_end) rx_beg = lc_end + 1;
        for (int32_t x = rx_beg; x <= rx_end; x++) {
            uint8_t cov = rring_pixel_cov(x - bx1, ly, w8, h8, r8, bw8, iw8, ih8, ir8);
            if (cov) row[x] = blend_argb(row[x], c, cov);
        }
    }
#else
    for (int32_t y = clip.y1; y <= clip.y2; y++) {
        int16_t o = row_inset((int16_t)y, box.y1, box.y2, radius);
        int32_t ol = bx1 + o, orr = bx2 - o;
        if (in_x1 > in_x2 || y < in_y1 || y > in_y2) { /* top/bottom band: full run */
            int32_t rx1 = (ol > clip.x1) ? ol : clip.x1;
            int32_t rx2 = (orr < clip.x2) ? orr : clip.x2;
            if (rx1 <= rx2)
                egui_hal_draw_hline(buf, stride, (int16_t)rx1, (int16_t)rx2, (int16_t)y, c);
            continue;
        }
        int16_t i = row_inset((int16_t)y, (int16_t)in_y1, (int16_t)in_y2, in_r);
        int32_t il = in_x1 + i, ir = in_x2 - i;
        int32_t l1 = (ol > clip.x1) ? ol : clip.x1;
        int32_t l2 = (il - 1 < clip.x2) ? (il - 1) : clip.x2;
        if (l1 <= l2) egui_hal_draw_hline(buf, stride, (int16_t)l1, (int16_t)l2, (int16_t)y, c);
        int32_t r1 = (ir + 1 > clip.x1) ? (ir + 1) : clip.x1;
        int32_t r2 = (orr < clip.x2) ? orr : clip.x2;
        if (r1 <= r2) egui_hal_draw_hline(buf, stride, (int16_t)r1, (int16_t)r2, (int16_t)y, c);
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
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect && ((st->bg_color >> 24) & 0xFFu) != 0u) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, *box, st->radius, st->bg_color,
                                      true, 0, 0u);
        }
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
    }
#endif
    if (!buf || stride <= 0 || !egui__rect_intersect(sclip, *tile, &sclip)) return;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if ((int32_t)sclip.x2 > stride_max_x) sclip.x2 = egui__clamp_i16(stride_max_x);
    if (sclip.x1 > sclip.x2) return;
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
void egui__paint_border(GuiColor *buf, int16_t stride, const GuiRect *clip, const GuiRect *box,
                        const CssComputed *st, const GuiRect *tile)
{
    if (st->border_w == 0) return;
#if EGUI_DESKTOP
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, *box, st->radius, 0u, false,
                                      st->border_w, st->border_color);
        }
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
    }
#endif
    if (!buf || stride <= 0 || !egui__rect_intersect(sclip, *tile, &sclip)) return;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if ((int32_t)sclip.x2 > stride_max_x) sclip.x2 = egui__clamp_i16(stride_max_x);
    if (sclip.x1 > sclip.x2) return;
    fill_rounded_ring(buf, stride, egui__to_local(sclip, tile), egui__to_local(sbox, tile), srad,
                      sbw, st->border_color);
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
                                const GuiRect *clip, GuiRect box, int16_t radius, GuiColor fill_c,
                                bool draw_fill, int16_t bw, GuiColor border_c)
{
#if EGUI_DESKTOP
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, box, radius, fill_c, draw_fill,
                                      bw, border_c);
        }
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
    }
#endif
    if (!buf || stride <= 0 || !egui__rect_intersect(sclip, *tile, &sclip)) return;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if ((int32_t)sclip.x2 > stride_max_x) sclip.x2 = egui__clamp_i16(stride_max_x);
    if (sclip.x1 > sclip.x2) return;
    GuiRect c;
    if (!egui__rect_intersect(box, sclip, &c)) return;
    if (draw_fill) {
#if EGUI_COLOR_DEPTH == 32
        if (radius == 0)
            egui__blend_fill_rect(buf, stride, egui__to_local(c, tile), fill_c);
        else
            egui__fill_rounded_rect(buf, stride, egui__to_local(c, tile), egui__to_local(box, tile),
                                    radius, fill_c);
#else
        if (radius == 0)
            egui_hal_fill_rect(buf, stride, egui__to_local(c, tile), fill_c);
        else
            egui__fill_rounded_rect(buf, stride, egui__to_local(c, tile), egui__to_local(box, tile),
                                    radius, fill_c);
#endif
    }
    if (bw > 0) {
        fill_rounded_ring(buf, stride, egui__to_local(c, tile), egui__to_local(box, tile), radius,
                          bw, border_c);
    }
}

/**
 * Blend `src` over `dst` weighted by coverage `cov` `[0..255]` using the target color depth.
 * @param dst  Destination pixel.
 * @param src  Source color.
 * @param cov  Coverage factor `[0..255]`.
 * @return     Blended pixel in native `GuiColor` format.
 */
GuiColor egui__color_blend(GuiColor dst, GuiColor src, uint8_t cov)
{
#if EGUI_COLOR_DEPTH == 32
    return blend_argb(dst, src, cov);
#else
    return blend_rgb565(dst, src, cov);
#endif
}

/**
 * Linearly interpolate all color channels (including alpha at 32bpp) between `a` and `b`.
 * @param a  Start color (`t == 0`).
 * @param b  End color (`t == 255`).
 * @param t  Interpolation factor `[0..255]`.
 * @return   Interpolated `GuiColor`.
 */
GuiColor egui__color_lerp(GuiColor a, GuiColor b, uint8_t t)
{
    if (t == 0u) return a;
    if (t == 255u) return b;
#if EGUI_COLOR_DEPTH == 32
    uint32_t inv = 255u - (uint32_t)t;
    uint32_t aa = ((a >> 24) & 0xFFu), ba = ((b >> 24) & 0xFFu);
    uint32_t ar = ((a >> 16) & 0xFFu), br = ((b >> 16) & 0xFFu);
    uint32_t ag = ((a >> 8) & 0xFFu), bg = ((b >> 8) & 0xFFu);
    uint32_t ab = (a & 0xFFu), bb = (b & 0xFFu);
    uint32_t oa = (aa * inv + ba * (uint32_t)t + 127u) / 255u;
    uint32_t or_ = (ar * inv + br * (uint32_t)t + 127u) / 255u;
    uint32_t og = (ag * inv + bg * (uint32_t)t + 127u) / 255u;
    uint32_t ob = (ab * inv + bb * (uint32_t)t + 127u) / 255u;
    return (oa << 24) | (or_ << 16) | (og << 8) | ob;
#else
    return blend_rgb565(a, b, t);
#endif
}

/**
 * Write a single pixel in already-scaled target buffer coordinates without GPU/DPI re-mapping.
 * Clips strictly against `clip`, `tile`, and `stride` before blending (32bpp) or writing (16bpp).
 * @param buf     Destination tile buffer.
 * @param stride  Row pitch in pixels.
 * @param tile    Tile rectangle in target pixels.
 * @param clip    Clip rectangle in target pixels.
 * @param x, y    Pixel coordinates in target space.
 * @param c       Encoded color value.
 */
void egui__put_px_raw(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t x, int16_t y, GuiColor c)
{
#if EGUI_DESKTOP
    if (g_gpu.backend) return;
#endif
    if (!buf || !tile || !clip || stride <= 0) return;
    if (x < clip->x1 || x > clip->x2 || y < clip->y1 || y > clip->y2) return;
    if (x < tile->x1 || x > tile->x2 || y < tile->y1 || y > tile->y2) return;
    if ((int32_t)x - (int32_t)tile->x1 >= (int32_t)stride) return;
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
void egui__put_px_clipped(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                          int16_t x, int16_t y, GuiColor c)
{
#if EGUI_DESKTOP
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, (GuiRect){x, y, x, y}, 0, c, true,
                                      0, 0u);
        }
        return;
    }
    if (dpi_active()) {
        GuiRect pr = dpi_rect((GuiRect){x, y, x, y});
        GuiRect sclip = dpi_rect(*clip);
        GuiRect eff;
        if (!egui__rect_intersect(sclip, g_dpi.phys_tile, &eff)) return;
        GuiRect clipped_pr;
        if (!egui__rect_intersect(pr, eff, &clipped_pr)) return;
        for (int32_t py = clipped_pr.y1; py <= clipped_pr.y2; py++) {
            for (int32_t px = clipped_pr.x1; px <= clipped_pr.x2; px++) {
                egui__put_px_raw(buf, g_dpi.phys_stride, &g_dpi.phys_tile, &eff, (int16_t)px,
                                 (int16_t)py, c);
            }
        }
        return;
    }
#endif
    egui__put_px_raw(buf, stride, tile, clip, x, y, c);
}

/*
 * egui__put_px_cov - write one pixel with partial coverage (32-bit profile only).
 *
 * Same contract as egui__put_px_clipped, plus:
 * cov: coverage 0..255; 0 is a no-op, otherwise blend_argb(dst, c, cov).
 */
#if EGUI_COLOR_DEPTH == 32
void egui__put_px_cov(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t x, int16_t y, GuiColor c, uint8_t cov)
{
#if EGUI_DESKTOP
    if (g_gpu.backend) return;
#endif
    if (!buf || !tile || !clip || stride <= 0 || cov == 0u) return;
    if (x < clip->x1 || x > clip->x2 || y < clip->y1 || y > clip->y2) return;
    if (x < tile->x1 || x > tile->x2 || y < tile->y1 || y > tile->y2) return;
    if ((int32_t)x - (int32_t)tile->x1 >= (int32_t)stride) return;
    GuiColor *dst = buf + (int32_t)(y - tile->y1) * stride + (x - tile->x1);
    *dst = blend_argb(*dst, c, cov);
}
#endif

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
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, r, 0, color, true, 0, 0u);
        }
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
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, r, (int16_t)radius, color, true,
                                      0, 0u);
        }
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
    egui__fill_rounded_rect(buf, stride, egui__to_local(c, tile), egui__to_local(r, tile), srad,
                            color);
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
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_rrect) {
            g_gpu.backend->draw_rrect(g_gpu.backend->user, *clip, r, (int16_t)radius, 0u, false,
                                      (int16_t)border_w, color);
        }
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
    fill_rounded_ring(buf, stride, egui__to_local(c, tile), egui__to_local(r, tile), srad, sbw,
                      color);
}

#if EGUI_COLOR_DEPTH == 32
/**
 * Integer Newton-Raphson floor square root for signed-distance drop-shadow falloff.
 * @param n  Unsigned 32-bit squared distance.
 * @return   `floor(sqrt(n))`.
 */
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

/**
 * Render an elevation drop shadow beneath rounded rectangle `r` (32-bit profile only).
 * Delegates to GPU `draw_shadow` if active; otherwise rasterizes outer pixels around `r`
 * using quadratic signed-distance attenuation parameterized by `elevation` (`1..3`).
 * @param buf        Destination tile buffer.
 * @param stride     Row pitch in pixels.
 * @param tile       Tile bounding rect.
 * @param clip       Clip bounding rect.
 * @param r          Caster rounded rectangle.
 * @param radius     Corner radius of the caster box.
 * @param elevation  Shadow tier (`0` = none, `1..3` = increasing spread/offset/opacity).
 */
void egui_draw_shadow_rrect(GuiColor *buf, /* NOLINT(readability-non-const-parameter) */
                            int16_t stride, const GuiRect *tile, const GuiRect *clip, GuiRect r,
                            uint8_t radius, uint8_t elevation)
{
#if EGUI_COLOR_DEPTH == 32
    if (!buf || !tile || !clip || elevation == 0u || r.x1 > r.x2 || r.y1 > r.y2) return;
#if EGUI_DESKTOP
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_shadow) {
            g_gpu.backend->draw_shadow(g_gpu.backend->user, *clip, r, radius, elevation);
        }
        return;
    }
#endif
    static const int16_t k_spread[4] = {0, 6, 12, 20};
    static const int16_t k_dy[4] = {0, 2, 4, 8};
    static const uint32_t k_alpha[4] = {0, 28u, 42u, 56u};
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
    if (spread <= 0 || stride <= 0 || tile->x1 > tile->x2 || tile->y1 > tile->y2) return;
    int32_t rx1 = r.x1, ry1 = r.y1, rx2 = r.x2, ry2 = r.y2;
    int32_t sr_x1 = rx1, sr_y1 = ry1 + dy, sr_x2 = rx2, sr_y2 = ry2 + dy;
    int32_t eff_x1 = sr_x1 - spread, eff_y1 = sr_y1 - spread;
    int32_t eff_x2 = sr_x2 + spread, eff_y2 = sr_y2 + spread;
    if ((int32_t)sclip.x1 > eff_x1) eff_x1 = sclip.x1;
    if ((int32_t)sclip.y1 > eff_y1) eff_y1 = sclip.y1;
    if ((int32_t)sclip.x2 < eff_x2) eff_x2 = sclip.x2;
    if ((int32_t)sclip.y2 < eff_y2) eff_y2 = sclip.y2;
    if ((int32_t)tile->x1 > eff_x1) eff_x1 = tile->x1;
    if ((int32_t)tile->y1 > eff_y1) eff_y1 = tile->y1;
    if ((int32_t)tile->x2 < eff_x2) eff_x2 = tile->x2;
    if ((int32_t)tile->y2 < eff_y2) eff_y2 = tile->y2;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if (stride_max_x < eff_x2) eff_x2 = stride_max_x;
    if (eff_x1 > eff_x2 || eff_y1 > eff_y2) return;

    int32_t rw = sr_x2 - sr_x1 + 1;
    int32_t rh = sr_y2 - sr_y1 + 1;
    int32_t rad32 = rad;
    if (rad32 > rw / 2) rad32 = rw / 2;
    if (rad32 > rh / 2) rad32 = rh / 2;
    if (rad32 < 0) rad32 = 0;

    int32_t ix1 = sr_x1 + rad32;
    int32_t ix2 = sr_x2 - rad32;
    int32_t iy1 = sr_y1 + rad32;
    int32_t iy2 = sr_y2 - rad32;
    int32_t cx1 = rx1 + rad32;
    int32_t cx2 = rx2 - rad32;
    int32_t cy1 = ry1 + rad32;
    int32_t cy2 = ry2 - rad32;
    uint32_t sp2 = (uint32_t)spread * (uint32_t)spread;
    int32_t lim = (int32_t)spread + rad32;

    for (int32_t y = eff_y1; y <= eff_y2; y++) {
        GuiColor *drow = buf + (y - (int32_t)tile->y1) * (int32_t)stride;
        bool in_cy = (cy1 <= cy2 && y >= cy1 && y <= cy2);
        int32_t dy_c = (y < iy1) ? (iy1 - y) : ((y > iy2) ? (y - iy2) : 0);
        if (dy_c >= lim) continue;
        for (int32_t x = eff_x1; x <= eff_x2; x++) {
            if (in_cy && cx1 <= cx2 && x >= cx1 && x <= cx2) {
                x = (cx2 < eff_x2) ? cx2 : eff_x2;
                continue;
            }
            int32_t dx = (x < ix1) ? (ix1 - x) : ((x > ix2) ? (x - ix2) : 0);
            if (dx >= lim) continue;
            int32_t dist;
            if (dx == 0 && dy_c == 0) {
                dist = 0;
            } else if (dx == 0) {
                dist = dy_c - rad32;
            } else if (dy_c == 0) {
                dist = dx - rad32;
            } else {
                uint64_t sq = (uint64_t)(uint32_t)dx * (uint32_t)dx +
                              (uint64_t)(uint32_t)dy_c * (uint32_t)dy_c;
                if (sq >= (uint64_t)(uint32_t)lim * (uint32_t)lim) continue;
                dist = shadow_isqrt32((uint32_t)sq) - rad32;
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
    (void)buf;
    (void)stride;
    (void)tile;
    (void)clip;
    (void)r;
    (void)radius;
    (void)elevation;
#endif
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
    if (g_gpu.backend) {
        if (g_gpu.backend->draw_image) {
            g_gpu.backend->draw_image(g_gpu.backend->user, *clip, dst_x, dst_y, img, tint);
        }
        return;
    }
    if (dpi_active()) {
        int32_t s = (int32_t)g_dpi.scale_q8;
        GuiRect pt = g_dpi.phys_tile;
        int16_t pstride = g_dpi.phys_stride;
        if (pstride <= 0 || pt.x1 > pt.x2 || pt.y1 > pt.y2) return;
        int32_t dr_x1 = ((int32_t)dst_x * s + 128) >> 8;
        int32_t dr_y1 = ((int32_t)dst_y * s + 128) >> 8;
        int32_t dr_x2 = ((((int32_t)dst_x + (int32_t)img->w) * s + 128) >> 8) - 1;
        int32_t dr_y2 = ((((int32_t)dst_y + (int32_t)img->h) * s + 128) >> 8) - 1;
        GuiRect sclip = dpi_rect(*clip);
        int32_t x1 = dr_x1, y1 = dr_y1, x2 = dr_x2, y2 = dr_y2;
        if ((int32_t)sclip.x1 > x1) x1 = sclip.x1;
        if ((int32_t)sclip.y1 > y1) y1 = sclip.y1;
        if ((int32_t)sclip.x2 < x2) x2 = sclip.x2;
        if ((int32_t)sclip.y2 < y2) y2 = sclip.y2;
        if ((int32_t)pt.x1 > x1) x1 = pt.x1;
        if ((int32_t)pt.y1 > y1) y1 = pt.y1;
        if ((int32_t)pt.x2 < x2) x2 = pt.x2;
        if ((int32_t)pt.y2 < y2) y2 = pt.y2;
        int32_t stride_max_x = (int32_t)pt.x1 + (int32_t)pstride - 1;
        if (stride_max_x < x2) x2 = stride_max_x;
        if (x1 > x2 || y1 > y2) return;
        int32_t lx0 = x1 - (int32_t)pt.x1;
        int32_t count = x2 - x1 + 1;
        for (int32_t y = y1; y <= y2; y++) {
            int32_t sy = ((y - dr_y1) * 256) / s;
            if (sy < 0) sy = 0;
            if (sy >= (int32_t)img->h) sy = (int32_t)img->h - 1;
            GuiColor *dst_row = buf + (y - (int32_t)pt.y1) * (int32_t)pstride + lx0;
            for (int32_t i = 0; i < count; i++) {
                int32_t sx = (((x1 + i) - dr_x1) * 256) / s;
                if (sx < 0) sx = 0;
                if (sx >= (int32_t)img->w) sx = (int32_t)img->w - 1;
                size_t src_off = (size_t)sy * (size_t)img->w + (size_t)sx;
                if (img->format == EGUI_IMG_ARGB8888) {
                    uint32_t p = ((const uint32_t *)img->pixels)[src_off];
                    uint32_t a = (p >> 24) & 0xFFu;
#if EGUI_COLOR_DEPTH == 32
                    if (a == 255u)
                        dst_row[i] = p;
                    else if (a > 0u)
                        dst_row[i] = blend_argb(dst_row[i], p, 255u);
#else
                    if (a > 0u) {
                        uint16_t c565 = (uint16_t)((((p >> 16) & 0xF8u) << 8) |
                                                   (((p >> 8) & 0xFCu) << 3) | ((p & 0xF8u) >> 3));
                        dst_row[i] =
                            (a == 255u) ? c565 : blend_rgb565(dst_row[i], c565, (uint8_t)a);
                    }
#endif
                } else if (img->format == EGUI_IMG_RGB565) {
                    uint16_t p = ((const uint16_t *)img->pixels)[src_off];
#if EGUI_COLOR_DEPTH == 32
                    uint32_t r5 = (uint32_t)((p >> 11) & 0x1Fu);
                    uint32_t g6 = (uint32_t)((p >> 5) & 0x3Fu);
                    uint32_t b5 = (uint32_t)(p & 0x1Fu);
                    dst_row[i] = 0xFF000000u | (((r5 << 3) | (r5 >> 2)) << 16) |
                                 (((g6 << 2) | (g6 >> 4)) << 8) | ((b5 << 3) | (b5 >> 2));
#else
                    dst_row[i] = p;
#endif
                } else if (img->format == EGUI_IMG_A8) {
                    uint8_t a = ((const uint8_t *)img->pixels)[src_off];
#if EGUI_COLOR_DEPTH == 32
                    if (a > 0u) dst_row[i] = blend_a8_gamma(dst_row[i], tint, a);
#else
                    if (a > 0u) dst_row[i] = blend_rgb565(dst_row[i], tint, a);
#endif
                }
            }
        }
        return;
    }
#endif
    if (stride <= 0 || tile->x1 > tile->x2 || tile->y1 > tile->y2) return;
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
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if (stride_max_x < x2) x2 = stride_max_x;
    if (x1 > x2 || y1 > y2) return;

    int32_t src_x0 = x1 - (int32_t)dst_x;
    int32_t count = x2 - x1 + 1;
    int32_t lx0 = x1 - (int32_t)tile->x1;

    for (int32_t y = y1; y <= y2; y++) {
        int32_t src_y = y - (int32_t)dst_y;
        size_t src_off = (size_t)src_y * (size_t)img->w + (size_t)src_x0;
        GuiColor *dst_row = buf + (y - (int32_t)tile->y1) * (int32_t)stride + lx0;

        if (img->format == EGUI_IMG_ARGB8888) {
            const uint32_t *src = (const uint32_t *)img->pixels + src_off;
            for (int32_t i = 0; i < count; i++) {
                uint32_t p = src[i];
                uint32_t a = (p >> 24) & 0xFFu;
                if (a == 0u) continue;
#if EGUI_COLOR_DEPTH == 32
                if (a == 255u)
                    dst_row[i] = p;
                else
                    dst_row[i] = blend_argb(dst_row[i], p, 255u);
#else
                uint16_t c565 =
                    (uint16_t)(((p >> 8) & 0xF800u) | ((p >> 5) & 0x07E0u) | ((p >> 3) & 0x001Fu));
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

/**
 * Paint a desktop scrollbar track and rounded thumb for node `idx` (`axis`: 0 = Y, 1 = X).
 * Applies hover/drag highlight or fade-out alpha (`ctx->sb_alpha`); no-op on MCU builds.
 * @param ctx     Context holding scrollbar hover/drag/fade state.
 * @param idx     Scrollable container node index.
 * @param buf     Destination tile buffer.
 * @param stride  Row pitch in pixels.
 * @param tile    Tile bounding rect.
 * @param clip    Clip bounding rect.
 * @param track   Scrollbar track rectangle in screen pixels.
 * @param thumb   Scrollbar thumb rectangle in screen pixels.
 * @param axis    Scroll axis (`0` vertical, `1` horizontal).
 */
void egui__paint_scrollbar_box(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip, GuiRect track,
                               GuiRect thumb, uint8_t axis)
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
    if (axis == 0u && thumb.x2 - thumb.x1 >= 5)
        thumb.x1 = (int16_t)(thumb.x1 + 1);
    else if (axis == 1u && thumb.y2 - thumb.y1 >= 5)
        thumb.y1 = (int16_t)(thumb.y1 + 1);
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
        bool dark_bg = false;
#if EGUI_COLOR_DEPTH == 16
        if (egui__node_alive(ctx, idx)) {
            CssComputed sb_st;
            egui_resolve_style(ctx, &ctx->nodes[idx], &sb_st);
            if (sb_st.has_bg) {
                GuiColor c = sb_st.bg_color;
                uint32_t lum = ((uint32_t)(c >> 11) & 0x1Fu) * 8u +
                               ((uint32_t)(c >> 5) & 0x3Fu) * 4u + ((uint32_t)c & 0x1Fu) * 8u;
                dark_bg = (lum < 300u);
            }
        }
        GuiColor tr_c = dark_bg ? EGUI_COL(0x10, 0x1A, 0x30) : (GuiColor)0xDEFBu;
        bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
        GuiColor th_c = hot ? (dark_bg ? EGUI_COL(0x3B, 0x82, 0xF6) : (GuiColor)0x1A7Bu)
                            : (dark_bg ? EGUI_COL(0x47, 0x55, 0x69) : (GuiColor)0x7BEFu);
#else
        (void)dark_bg;
        GuiColor tr_c = (GuiColor)0x2664748Bu;
        bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
        GuiColor th_c = hot ? (GuiColor)0xCC2563EBu : (GuiColor)0x9964748Bu;
#endif
        egui_draw_rrect(buf, stride, tile, &tclip, track, 2u, tr_c);
        GuiRect hclip;
        if (egui__rect_intersect(thumb, *clip, &hclip)) {
            egui_draw_rrect(buf, stride, tile, &hclip, thumb, 2u, th_c);
        }
    }
#endif
}
