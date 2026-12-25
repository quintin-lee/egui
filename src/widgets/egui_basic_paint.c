/*
 * egui_basic_paint.c - basic and control widget painters (divider, image,
 *                      checkbox, radio, switch, progress, slider, canvas,
 *                      spinner, scrollbar).
 */
#include "core/egui_internal.h"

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
void egui__divider_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    (void)ctx;
    (void)idx;
    GuiColor c = st->has_bg
                     ? st->bg_color
                     : (st->border_w ? st->border_color
                                     : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB));
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    egui__draw_box_with_border(buf, stride, tile, clip, nb, st->radius, c, true, 0, c);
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
void egui__image_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st)
{
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    if (st->has_bg) egui__paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) egui__paint_border(buf, stride, clip, &nb, st, tile);

    const GuiImage *img = egui_image_get(ctx, idx);
    if (!img) return;

    int16_t inset = (int16_t)(st->pad + st->border_w);
    GuiRect inner = {(int16_t)(n->x + inset), (int16_t)(n->y + inset),
                     (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset)};
    GuiRect iclip;
    if (!egui__rect_intersect(*clip, inner, &iclip)) return;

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
 * color and draws a white two-segment check mark with egui__draw_seg_2px; the
 * mark points are proportional to ind (22%,50% -> 42%,72% -> 76%,28%).
 * An optional label is painted left-aligned in the space right of the
 * indicator (egui_paint_str_in_rect).
 */
void egui__checkbox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st)
{
    (void)idx;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t ind = (lh >= 16) ? 18 : 14;
    if (n->h > 4 && ind > n->h) ind = n->h;
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + (n->h - ind) / 2);
    GuiRect ibox = {ix1, iy1, (int16_t)(ix1 + ind - 1), (int16_t)(iy1 + ind - 1)};

    bool checked = (n->state & ST_CHECKED) != 0;
    GuiColor def_accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor def_edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x632Cu);
    GuiColor fill_c = st->has_bg ? st->bg_color : (checked ? def_accent : EGUI_COLOR_WHITE);
    GuiColor edge_c = st->border_w ? st->border_color : (checked ? fill_c : def_edge);
    int16_t bw = st->border_w ? st->border_w : 1;
    int16_t rad = st->radius ? st->radius : 4;
    egui__draw_box_with_border(buf, stride, tile, clip, ibox, rad, fill_c, true, bw, edge_c);

    if (checked) {
        int16_t x0 = (int16_t)(ibox.x1 + ind * 22 / 100);
        int16_t y0 = (int16_t)(ibox.y1 + ind * 50 / 100);
        int16_t x1 = (int16_t)(ibox.x1 + ind * 42 / 100);
        int16_t y1 = (int16_t)(ibox.y1 + ind * 72 / 100);
        int16_t x2 = (int16_t)(ibox.x1 + ind * 76 / 100);
        int16_t y2 = (int16_t)(ibox.y1 + ind * 28 / 100);
        egui__draw_seg_2px(buf, stride, tile, clip, x0, y0, x1, y1, EGUI_COLOR_WHITE);
        egui__draw_seg_2px(buf, stride, tile, clip, x1, y1, x2, y2, EGUI_COLOR_WHITE);
    }

    if (n->text && n->text[0]) {
        GuiRect tb = {(int16_t)(ibox.x2 + 8), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset)};
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text, st->font_size,
                               st->text_color, TEXT_ALIGN_LEFT);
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
void egui__radio_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                       const CssComputed *st)
{
    (void)idx;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t ind = (lh >= 16) ? 18 : 14;
    if (n->h > 4 && ind > n->h) ind = n->h;
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + (n->h - ind) / 2);
    GuiRect ibox = {ix1, iy1, (int16_t)(ix1 + ind - 1), (int16_t)(iy1 + ind - 1)};

    bool checked = (n->state & ST_CHECKED) != 0;
    GuiColor def_accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor def_edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x632Cu);
    GuiColor fill_c = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge_c = st->border_w ? st->border_color : (checked ? def_accent : def_edge);
    int16_t bw = st->border_w ? st->border_w : 2;
    egui__draw_box_with_border(buf, stride, tile, clip, ibox, (int16_t)(ind / 2), fill_c, true, bw,
                               edge_c);

    if (checked && ind >= 8) {
        int16_t dot = (int16_t)(ind - 8);
        if (dot < 4) dot = 4;
        int16_t dx1 = (int16_t)(ibox.x1 + (ind - dot) / 2);
        int16_t dy1 = (int16_t)(ibox.y1 + (ind - dot) / 2);
        GuiRect dbox = {dx1, dy1, (int16_t)(dx1 + dot - 1), (int16_t)(dy1 + dot - 1)};
        GuiColor dot_c = st->border_w ? st->border_color : def_accent;
        egui__draw_box_with_border(buf, stride, tile, clip, dbox, (int16_t)(dot / 2), dot_c, true,
                                   0, dot_c);
    }

    if (n->text && n->text[0]) {
        GuiRect tb = {(int16_t)(ibox.x2 + 8), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset)};
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text, st->font_size,
                               st->text_color, TEXT_ALIGN_LEFT);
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
void egui__switch_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st)
{
    (void)idx;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t sw = (lh >= 16) ? 38 : 28;
    int16_t sh = (lh >= 16) ? 20 : 16;
    if (n->h > 4 && sh > n->h) sh = n->h;
    int16_t sx1 = (int16_t)(n->x + inset);
    int16_t sy1 = (int16_t)(n->y + (n->h - sh) / 2);
    GuiRect track = {sx1, sy1, (int16_t)(sx1 + sw - 1), (int16_t)(sy1 + sh - 1)};

    bool checked = (n->state & ST_CHECKED) != 0;
    GuiColor def_on = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF16A34Au : 0x1407u);
    GuiColor def_off = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x9517u);
    GuiColor track_c = st->has_bg ? st->bg_color : (checked ? def_on : def_off);
    egui__draw_box_with_border(buf, stride, tile, clip, track, (int16_t)(sh / 2), track_c, true,
                               st->border_w, st->border_color);

    int16_t knob = (int16_t)(sh - 4);
    if (knob >= 4) {
        int16_t kx = checked ? (int16_t)(track.x2 - 2 - knob + 1) : (int16_t)(track.x1 + 2);
        GuiRect kbox = {kx, (int16_t)(sy1 + 2), (int16_t)(kx + knob - 1),
                        (int16_t)(sy1 + 2 + knob - 1)};
        egui__draw_box_with_border(buf, stride, tile, clip, kbox, (int16_t)(knob / 2),
                                   EGUI_COLOR_WHITE, true, 0, EGUI_COLOR_WHITE);
    }

    if (n->text && n->text[0]) {
        GuiRect tb = {(int16_t)(track.x2 + 8), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset)};
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text, st->font_size,
                               st->text_color, TEXT_ALIGN_LEFT);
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
void egui__progress_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st)
{
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    int16_t rad = st->radius ? st->radius : (int16_t)(n->h / 2);
    GuiColor def_track = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFB);
    GuiColor track_c = st->has_bg ? st->bg_color : def_track;
    egui__draw_box_with_border(buf, stride, tile, clip, nb, rad, track_c, true, st->border_w,
                               st->border_color);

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
            GuiRect fbox = {ix1, iy1, (int16_t)(ix1 + fw - 1), iy2};
            int16_t frad = (int16_t)(rad - bw);
            if (frad < 0) frad = 0;
            GuiColor def_fill = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
            GuiColor fill_c = (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : def_fill;
            egui__draw_box_with_border(buf, stride, tile, clip, fbox, frad, fill_c, true, 0,
                                       fill_c);
        }
    }
    if (n->text && n->text[0]) {
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, nb, n->text, st->font_size,
                               EGUI_COLOR_WHITE, TEXT_ALIGN_CENTER);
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
void egui__slider_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad_x + st->border_w);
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
    GuiRect rail = {rail_x1, ry1, rail_x2, ry2};

    GuiColor def_track = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    GuiColor def_accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor track_c = st->has_bg ? st->bg_color : def_track;
    GuiColor accent_c = (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : def_accent;
    egui__draw_box_with_border(buf, stride, tile, clip, rail, 3, track_c, true, 0, track_c);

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
            GuiRect fill_r = {lo_cx, ry1, hi_cx, ry2};
            egui__draw_box_with_border(buf, stride, tile, clip, fill_r, 3, accent_c, true, 0,
                                       accent_c);
        }
        GuiColor foc_ring = (st->border_w)
                                ? st->border_color
                                : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF1D4ED8u : 0x1A15u);
        GuiColor r0 = ((n->state & ST_FOCUSED) && rs->active_thumb == 0u) ? foc_ring : accent_c;
        GuiColor r1 = ((n->state & ST_FOCUSED) && rs->active_thumb == 1u) ? foc_ring : accent_c;
        GuiRect k0 = {(int16_t)(lo_cx - tr), (int16_t)(cy - tr), (int16_t)(lo_cx - tr + tr * 2 - 1),
                      (int16_t)(cy - tr + tr * 2 - 1)};
        GuiRect k1 = {(int16_t)(hi_cx - tr), (int16_t)(cy - tr), (int16_t)(hi_cx - tr + tr * 2 - 1),
                      (int16_t)(cy - tr + tr * 2 - 1)};
        egui__draw_box_with_border(buf, stride, tile, clip, k0, tr, EGUI_COLOR_WHITE, true, 2, r0);
        egui__draw_box_with_border(buf, stride, tile, clip, k1, tr, EGUI_COLOR_WHITE, true, 2, r1);
        return;
    }
    int16_t thumb_cx = rail_x1;
    if (max_v > min_v && span > 0) {
        thumb_cx = (int16_t)(rail_x1 + span * (val - min_v) / (max_v - min_v));
    }
    if (thumb_cx > rail_x1) {
        GuiRect fill_r = {rail_x1, ry1, thumb_cx, ry2};
        egui__draw_box_with_border(buf, stride, tile, clip, fill_r, 3, accent_c, true, 0, accent_c);
    }

    int16_t kx1 = (int16_t)(thumb_cx - tr);
    int16_t ky1 = (int16_t)(cy - tr);
    GuiRect kbox = {kx1, ky1, (int16_t)(kx1 + tr * 2 - 1), (int16_t)(ky1 + tr * 2 - 1)};
    GuiColor ring_c = (n->state & ST_FOCUSED) && st->border_w ? st->border_color : accent_c;
    egui__draw_box_with_border(buf, stride, tile, clip, kbox, tr, EGUI_COLOR_WHITE, true, 2,
                               ring_c);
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
void egui__scrollbar_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip_bounds)
{
    GuiRect track, thumb;
    int32_t max_s = 0;
    if (egui_scrollbar_rects(ctx, idx, &track, &thumb, &max_s)) {
        egui__paint_scrollbar_box(ctx, idx, buf, stride, tile, clip_bounds, track, thumb, 0u);
    }
    if (egui_scrollbar_h_rects(ctx, idx, &track, &thumb, &max_s)) {
        egui__paint_scrollbar_box(ctx, idx, buf, stride, tile, clip_bounds, track, thumb, 1u);
    }
}
#endif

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
void egui__canvas_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                        const CssComputed *st)
{
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    if (st->has_bg) egui__paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) egui__paint_border(buf, stride, clip, &nb, st, tile);

    GuiCanvasDrawFn fn = (GuiCanvasDrawFn)0;
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        if (ctx->canvases[i].node == idx) {
            fn = ctx->canvases[i].on_draw;
            break;
        }
    }
    if (!fn) return;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    GuiRect inner = {(int16_t)(n->x + inset), (int16_t)(n->y + inset),
                     (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset)};
    GuiRect iclip;
    if (!egui__rect_intersect(*clip, inner, &iclip)) return;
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
void egui__spinner_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    (void)idx;
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    if (st->has_bg) egui__paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) egui__paint_border(buf, stride, clip, &nb, st, tile);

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
    int16_t start_deg = (int16_t)(((ctx->anim_ms % 900u) * 360u) / 900u);

    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, 0, 360, track_c);
    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, start_deg, 250, fg_c);
}
