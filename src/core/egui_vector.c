/*
 * egui_vector.c - 2D integer vector drawing primitives (line, thick line,
 *                 circle, arc, 2px segment, and built-in vector icons).
 */
#include "core/egui_internal.h"

/*
 * draw_disk - fill a solid circle of radius r centered at (cx, cy).
 */
static void draw_disk(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t r, GuiColor c)
{
    if (!buf || !tile || !clip || stride <= 0) return;
    if (r <= 0) {
        egui__put_px_raw(buf, stride, tile, clip, cx, cy, c);
        return;
    }
    int32_t x1 = (int32_t)cx - r;
    int32_t y1 = (int32_t)cy - r;
    int32_t x2 = (int32_t)cx + r;
    int32_t y2 = (int32_t)cy + r;
    if (x1 < clip->x1) x1 = clip->x1;
    if (y1 < clip->y1) y1 = clip->y1;
    if (x2 > clip->x2) x2 = clip->x2;
    if (y2 > clip->y2) y2 = clip->y2;
    if (x1 < tile->x1) x1 = tile->x1;
    if (y1 < tile->y1) y1 = tile->y1;
    if (x2 > tile->x2) x2 = tile->x2;
    if (y2 > tile->y2) y2 = tile->y2;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if (x2 > stride_max_x) x2 = stride_max_x;
    if (x1 > x2 || y1 > y2) return;
    int64_t r2 = (int64_t)r * r;
    for (int32_t y = y1; y <= y2; y++) {
        int64_t dy = y - cy;
        for (int32_t x = x1; x <= x2; x++) {
            int64_t dx = x - cx;
            if (dx * dx + dy * dy <= r2) {
                egui__put_px_raw(buf, stride, tile, clip, (int16_t)x, (int16_t)y, c);
            }
        }
    }
}

static void draw_line_raw(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                          int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t thickness,
                          GuiColor color)
{
    if (!buf || !tile || !clip || stride <= 0) return;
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
            egui__put_px_raw(buf, stride, tile, &eff, (int16_t)cx, (int16_t)cy, color);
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
    const GuiRenderBackend *gpu = egui__gpu_backend();
    if (gpu) {
        if (gpu->draw_line) {
            gpu->draw_line(gpu->user, *clip, x0, y0, x1, y1, (int16_t)thickness, color);
        }
        return;
    }
#endif
    GuiRect sclip = *clip;
    int16_t sth = (int16_t)thickness;
#if EGUI_DESKTOP
    GuiRect phys_tile;
    if (egui__dpi_active()) {
        x0 = egui__dpi_pt(x0);
        y0 = egui__dpi_pt(y0);
        x1 = egui__dpi_pt(x1);
        y1 = egui__dpi_pt(y1);
        sth = egui__dpi_dim((int16_t)thickness);
        sclip = egui__dpi_rect(*clip);
        phys_tile = egui__dpi_phys_tile();
        tile = &phys_tile;
        stride = egui__dpi_phys_stride();
    }
#endif
    draw_line_raw(buf, stride, tile, &sclip, x0, y0, x1, y1, sth, color);
}

void egui_draw_circle(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t radius, GuiColor color, bool filled)
{
    if (!buf || !tile || !clip || radius < 0) return;
#if EGUI_DESKTOP
    const GuiRenderBackend *gpu = egui__gpu_backend();
    if (gpu) {
        if (gpu->draw_circle) {
            gpu->draw_circle(gpu->user, *clip, cx, cy, radius, color, filled);
        }
        return;
    }
#endif
    GuiRect sclip = *clip;
#if EGUI_DESKTOP
    GuiRect phys_tile;
    if (egui__dpi_active()) {
        cx = egui__dpi_pt(cx);
        cy = egui__dpi_pt(cy);
        radius = egui__dpi_dim(radius);
        sclip = egui__dpi_rect(*clip);
        phys_tile = egui__dpi_phys_tile();
        tile = &phys_tile;
        stride = egui__dpi_phys_stride();
    }
#endif
    if (stride <= 0) return;
    GuiRect eff;
    if (!egui__rect_intersect(sclip, *tile, &eff)) return;

    int32_t x1 = (int32_t)cx - radius;
    int32_t y1 = (int32_t)cy - radius;
    int32_t x2 = (int32_t)cx + radius;
    int32_t y2 = (int32_t)cy + radius;
    if (x1 < eff.x1) x1 = eff.x1;
    if (y1 < eff.y1) y1 = eff.y1;
    if (x2 > eff.x2) x2 = eff.x2;
    if (y2 > eff.y2) y2 = eff.y2;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    if (x2 > stride_max_x) x2 = stride_max_x;
    if (x1 > x2 || y1 > y2) return;

#if EGUI_COLOR_DEPTH == 32
    int64_t r8 = (int64_t)radius * 8 + 4;
    int64_t r2 = r8 * r8;
    int64_t ir8 = (radius > 0) ? ((int64_t)(radius - 1) * 8 + 4) : 0;
    int64_t ir2 = ir8 * ir8;
    for (int32_t y = y1; y <= y2; y++) {
        int64_t by8 = (y - cy) * 8;
        for (int32_t x = x1; x <= x2; x++) {
            int64_t bx8 = (x - cx) * 8;
            int32_t hits = 0;
            for (int64_t sy = 0; sy < 4; sy++) {
                int64_t dy8 = by8 + 2 * sy - 3;
                for (int64_t sx = 0; sx < 4; sx++) {
                    int64_t dx8 = bx8 + 2 * sx - 3;
                    int64_t d2 = dx8 * dx8 + dy8 * dy8;
                    if (d2 <= r2 && (filled || radius == 0 || d2 > ir2)) hits++;
                }
            }
            if (hits > 0) {
                uint8_t cov = (uint8_t)((hits * 255 + 8) / 16);
                egui__put_px_cov(buf, stride, tile, &eff, (int16_t)x, (int16_t)y, color, cov);
            }
        }
    }
#else
    int64_t r2 = (int64_t)radius * radius;
    int64_t ir = (radius > 0) ? (int64_t)(radius - 1) : 0;
    int64_t ir2 = ir * ir;
    for (int32_t y = y1; y <= y2; y++) {
        int64_t dy = y - cy;
        for (int32_t x = x1; x <= x2; x++) {
            int64_t dx = x - cx;
            int64_t d2 = dx * dx + dy * dy;
            if (d2 <= r2 && (filled || radius == 0 || d2 > ir2)) {
                egui__put_px_raw(buf, stride, tile, &eff, (int16_t)x, (int16_t)y, color);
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
#if EGUI_DESKTOP
    const GuiRenderBackend *gpu = egui__gpu_backend();
    if (gpu) {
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
        return;
    }
#endif
    GuiRect sclip = *clip;
    int16_t sth = (int16_t)thickness;
#if EGUI_DESKTOP
    GuiRect phys_tile;
    if (egui__dpi_active()) {
        cx = egui__dpi_pt(cx);
        cy = egui__dpi_pt(cy);
        radius = egui__dpi_dim(radius);
        sth = egui__dpi_dim((int16_t)thickness);
        sclip = egui__dpi_rect(*clip);
        phys_tile = egui__dpi_phys_tile();
        tile = &phys_tile;
        stride = egui__dpi_phys_stride();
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

void egui__draw_seg_2px(GuiColor *buf, int16_t stride, const GuiRect *tile,
                         const GuiRect *clip, int16_t x0, int16_t y0,
                         int16_t x1, int16_t y1, GuiColor c)
{
#if EGUI_DESKTOP
    if (egui__gpu_backend()) {
        egui_draw_line(buf, stride, tile, clip, x0, y0, x1, y1, 2u, c);
        return;
    }
    if (egui__dpi_active()) {
        GuiRect sclip = egui__dpi_rect(*clip);
        GuiRect phys_tile = egui__dpi_phys_tile();
        draw_line_raw(buf, egui__dpi_phys_stride(), &phys_tile, &sclip,
                      egui__dpi_pt(x0), egui__dpi_pt(y0),
                      egui__dpi_pt(x1), egui__dpi_pt(y1),
                      egui__dpi_dim(2), c);
        return;
    }
#endif
    if (!buf || !tile || !clip || stride <= 0) return;
    int32_t dx = (int32_t)x1 - (int32_t)x0;
    int32_t dy = (int32_t)y1 - (int32_t)y0;
    int32_t adx = dx < 0 ? -dx : dx;
    int32_t ady = dy < 0 ? -dy : dy;
    int32_t steps = adx > ady ? adx : ady;
    if (steps <= 0) {
        egui__put_px_raw(buf, stride, tile, clip, x0, y0, c);
        return;
    }
    for (int32_t i = 0; i <= steps; i++) {
        int16_t px = (int16_t)(x0 + (int64_t)dx * i / steps);
        int16_t py = (int16_t)(y0 + (int64_t)dy * i / steps);
        egui__put_px_raw(buf, stride, tile, clip, px, py, c);
        if (py < 32767) egui__put_px_raw(buf, stride, tile, clip, px, (int16_t)(py + 1), c);
    }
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
