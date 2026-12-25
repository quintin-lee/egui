/*
 * egui_colorpicker.c - pure-integer HSV/RGB/swatch colorpicker (TAG_COLORPICKER).
 *
 * ColorPicker layout (top to bottom): a saturation/value gradient square,
 * a full-saturation rainbow hue strip, an optional current-color preview
 * square with "#RRGGBB" text, and an optional preset-swatch strip along
 * the bottom edge. A slot holds hue in degrees [0..359], saturation/value
 * in 0..255, display flags, a swatch table pointer, and on_change.
 */
#include "core/egui_internal.h"

#if EGUI_USE_PICKERS

/*
 * Convert HSV to 8-bit RGB. Hue is in degrees [0..359] (wrapped via % 360).
 * Sat/val are 0..255. When sat == 0 the result is a gray (all channels = val).
 */
static void cp_hsv_to_rgb8(uint16_t hue, uint8_t sat, uint8_t val, uint8_t *out_r, uint8_t *out_g,
                           uint8_t *out_b)
{
    uint16_t h = (uint16_t)(hue % 360u);
    if (sat == 0u) {
        *out_r = val;
        *out_g = val;
        *out_b = val;
        return;
    }
    uint32_t region = h / 60u;
    uint32_t rem = h - region * 60u;
    uint32_t f = (rem * 255u + 30u) / 60u;
    uint32_t p = ((uint32_t)val * (255u - sat) + 127u) / 255u;
    uint32_t q = ((uint32_t)val * (255u - ((uint32_t)sat * f + 127u) / 255u) + 127u) / 255u;
    uint32_t t =
        ((uint32_t)val * (255u - ((uint32_t)sat * (255u - f) + 127u) / 255u) + 127u) / 255u;
    uint32_t r = val, g = val, b = val;
    switch (region) {
    case 0u:
        r = val;
        g = t;
        b = p;
        break;
    case 1u:
        r = q;
        g = val;
        b = p;
        break;
    case 2u:
        r = p;
        g = val;
        b = t;
        break;
    case 3u:
        r = p;
        g = q;
        b = val;
        break;
    case 4u:
        r = t;
        g = p;
        b = val;
        break;
    default:
        r = val;
        g = p;
        b = q;
        break;
    }
    *out_r = (uint8_t)r;
    *out_g = (uint8_t)g;
    *out_b = (uint8_t)b;
}

/** Convert 8-bit sRGB channels `(r, g, b)` to integer HSV `(hue 0..359, sat 0..255, val 0..255)`.
 */
static void cp_rgb8_to_hsv(uint8_t r, uint8_t g, uint8_t b, uint16_t *out_h, uint8_t *out_s,
                           uint8_t *out_v)
{
    uint8_t maxc = (r > g) ? (r > b ? r : b) : (g > b ? g : b);
    uint8_t minc = (r < g) ? (r < b ? r : b) : (g < b ? g : b);
    uint8_t delta = (uint8_t)(maxc - minc);
    *out_v = maxc;
    if (maxc == 0u || delta == 0u) {
        *out_s = 0u;
        *out_h = 0u;
        return;
    }
    *out_s = (uint8_t)(((uint32_t)delta * 255u + maxc / 2u) / maxc);
    int32_t hd = 0;
    if (maxc == r)
        hd = (60 * ((int32_t)g - (int32_t)b)) / (int32_t)delta;
    else if (maxc == g)
        hd = 120 + (60 * ((int32_t)b - (int32_t)r)) / (int32_t)delta;
    else
        hd = 240 + (60 * ((int32_t)r - (int32_t)g)) / (int32_t)delta;
    if (hd < 0) hd += 360;
    *out_h = (uint16_t)(hd % 360);
}

/** Encode 8-bit RGB channels into native `GuiColor` (ARGB8888 or RGB565). */
static GuiColor cp_pack_rgb8(uint8_t r, uint8_t g, uint8_t b)
{
    return EGUI_COL(r, g, b);
}

/** Unpack native `GuiColor` into 8-bit RGB channels (scaling 5/6-bit RGB565 channels to 0..255). */
static void cp_unpack_rgb8(GuiColor c, uint8_t *r, uint8_t *g, uint8_t *b)
{
#if EGUI_COLOR_DEPTH == 32
    *r = (uint8_t)((c >> 16) & 0xFFu);
    *g = (uint8_t)((c >> 8) & 0xFFu);
    *b = (uint8_t)(c & 0xFFu);
#else
    uint32_t r5 = (c >> 11) & 0x1Fu;
    uint32_t g6 = (c >> 5) & 0x3Fu;
    uint32_t b5 = c & 0x1Fu;
    *r = (uint8_t)((r5 * 255u + 15u) / 31u);
    *g = (uint8_t)((g6 * 255u + 31u) / 63u);
    *b = (uint8_t)((b5 * 255u + 15u) / 31u);
#endif
}

/** Return the built-in 8-color swatch palette used when caller sets no custom swatches. */
static const GuiColor *cp_default_swatches(uint8_t *out_count)
{
    static const GuiColor k_def[8] = {EGUI_COL(0xEFu, 0x44u, 0x44u), EGUI_COL(0xF9u, 0x73u, 0x16u),
                                      EGUI_COL(0xEAu, 0xB3u, 0x08u), EGUI_COL(0x22u, 0xC5u, 0x5Eu),
                                      EGUI_COL(0x06u, 0xB6u, 0xD4u), EGUI_COL(0x25u, 0x63u, 0xEBu),
                                      EGUI_COL(0x93u, 0x33u, 0xEAu), EGUI_COL(0x0Fu, 0x17u, 0x2Au)};
    *out_count = 8u;
    return k_def;
}

/** Reset a `GuiColorPickerSlot` to default blue HSV `(220, 220, 235)` and preview+swatches flags.
 */
static void cp_reset_slot(GuiColorPickerSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->hue = 220u;
    s->sat = 220u;
    s->val = 235u;
    s->flags = (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    s->drag_part = 0u;
    s->swatches = (const GuiColor *)0;
    s->swatch_count = 0u;
    s->on_change = (void (*)(GuiIdx, GuiColor, void *))0;
}

EGUI_DECLARE_SLOT(cp_slot, GuiColorPickerSlot, colorpickers, TAG_COLORPICKER, EGUI_MAX_COLORPICKERS,
                  cp_reset_slot)

/** Convert slot HSV state to packed `GuiColor`. */
static GuiColor cp_slot_color(const GuiColorPickerSlot *s)
{
    uint8_t r = 0u, g = 0u, b = 0u;
    cp_hsv_to_rgb8(s ? s->hue : 220u, s ? s->sat : 220u, s ? s->val : 235u, &r, &g, &b);
    return cp_pack_rgb8(r, g, b);
}

/** Compute bounding strip rect and swatch count for the bottom preset swatch row, if enabled. */
static bool cp_swatch_strip_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_strip,
                                 uint8_t *out_cnt)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    uint8_t flags =
        s ? s->flags : (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    if ((flags & EGUI_COLORPICKER_SHOW_SWATCHES) == 0u) return false;
    uint8_t cnt = 0u;
    if (s && s->swatches && s->swatch_count > 0u)
        cnt = s->swatch_count;
    else
        cp_default_swatches(&cnt);
    if (cnt == 0u) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 4) inset = 4;
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
    int16_t sw_h = EGUI_DESKTOP ? 18 : 14;
    int16_t sy1 = (int16_t)(iy2 - sw_h + 1);
    if (ix2 <= ix1 + 10 || sy1 <= n->y + inset + 20) return false;
    if (out_strip) *out_strip = (GuiRect){ix1, sy1, ix2, iy2};
    if (out_cnt) *out_cnt = cnt;
    return true;
}

/** Compute screen rectangles for the SV gradient square, rainbow hue bar, and color preview row. */
bool egui_colorpicker_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sv, GuiRect *out_hue,
                            GuiRect *out_preview)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    uint8_t flags =
        s ? s->flags : (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 4) inset = 4;

    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t bottom = (int16_t)(n->y + n->h - 1 - inset);

    GuiRect sw_strip;
    if (cp_swatch_strip_rect(ctx, idx, &sw_strip, (uint8_t *)0)) {
        bottom = (int16_t)(sw_strip.y1 - 5);
    }

    GuiRect prev_r = {0, 0, -1, -1};
    if ((flags & EGUI_COLORPICKER_SHOW_PREVIEW) != 0u) {
        int16_t ph = EGUI_DESKTOP ? 20 : 16;
        if (bottom - ph > iy1 + 24) {
            prev_r = (GuiRect){ix1, (int16_t)(bottom - ph + 1), ix2, bottom};
            bottom = (int16_t)(prev_r.y1 - 5);
        }
    }

    int16_t hh = EGUI_DESKTOP ? 14 : 12;
    if (bottom - hh <= iy1 + 16 || ix2 - ix1 < 32) return false;
    GuiRect hue_r = {ix1, (int16_t)(bottom - hh + 1), ix2, bottom};
    GuiRect sv_r = {ix1, iy1, ix2, (int16_t)(hue_r.y1 - 5)};
    if (sv_r.y2 <= sv_r.y1 + 8) return false;

    if (out_sv) *out_sv = sv_r;
    if (out_hue) *out_hue = hue_r;
    if (out_preview) *out_preview = prev_r;
    return true;
}

/** Compute screen rectangle for preset color swatch button `swatch_idx`. */
bool egui_colorpicker_swatch_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t swatch_idx,
                                  GuiRect *out_rect)
{
    GuiRect strip;
    uint8_t cnt = 0u;
    if (!cp_swatch_strip_rect(ctx, idx, &strip, &cnt) || swatch_idx >= cnt) return false;
    int32_t w = (int32_t)strip.x2 - (int32_t)strip.x1 + 1;
    int32_t x1 = strip.x1 + ((int32_t)swatch_idx * w) / (int32_t)cnt;
    int32_t x2 = strip.x1 + (((int32_t)swatch_idx + 1) * w) / (int32_t)cnt - 2;
    if (x2 < x1) x2 = x1;
    if (out_rect) *out_rect = (GuiRect){(int16_t)x1, strip.y1, (int16_t)x2, strip.y2};
    return true;
}

/** Map pointer `(x, y)` inside SV square `sv` to saturation/value `[0..255]` and notify
 * `on_change`. */
static void cp_update_sv(GuiCtx *ctx, GuiIdx idx, GuiColorPickerSlot *s, GuiRect sv, int16_t x,
                         int16_t y)
{
    int32_t sw = (int32_t)sv.x2 - (int32_t)sv.x1;
    int32_t sh = (int32_t)sv.y2 - (int32_t)sv.y1;
    if (sw <= 0 || sh <= 0) return;
    int32_t rx = x - sv.x1;
    int32_t ry = y - sv.y1;
    if (rx < 0) rx = 0;
    if (rx > sw) rx = sw;
    if (ry < 0) ry = 0;
    if (ry > sh) ry = sh;
    uint8_t nsat = (uint8_t)((rx * 255 + sw / 2) / sw);
    uint8_t nval = (uint8_t)(((sh - ry) * 255 + sh / 2) / sh);
    if (nsat != s->sat || nval != s->val) {
        s->sat = nsat;
        s->val = nval;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
    }
}

/** Map pointer X inside hue slider `hue_r` to `[0..359]` degrees and notify `on_change`. */
static void cp_update_hue(GuiCtx *ctx, GuiIdx idx, GuiColorPickerSlot *s, GuiRect hue_r, int16_t x)
{
    int32_t hw = (int32_t)hue_r.x2 - (int32_t)hue_r.x1;
    if (hw <= 0) return;
    int32_t rx = x - hue_r.x1;
    if (rx < 0) rx = 0;
    if (rx > hw) rx = hw;
    uint16_t nh = (uint16_t)((rx * 359 + hw / 2) / hw);
    if (nh != s->hue) {
        s->hue = nh;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
    }
}

/** Initiate SV/hue drag or select a preset swatch on pointer-down inside `TAG_COLORPICKER`. */
void egui__colorpicker_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    GuiRect sv, hue_r;
    if (egui_colorpicker_rects(ctx, idx, &sv, &hue_r, (GuiRect *)0)) {
        if (egui__pt_in_rect(sv, x, y)) {
            s->drag_part = 1u;
            cp_update_sv(ctx, idx, s, sv, x, y);
            return;
        }
        if (egui__pt_in_rect(hue_r, x, y)) {
            s->drag_part = 2u;
            cp_update_hue(ctx, idx, s, hue_r, x);
            return;
        }
    }

    uint8_t def_cnt = 0u;
    const GuiColor *sws =
        (s->swatches && s->swatch_count > 0u) ? s->swatches : cp_default_swatches(&def_cnt);
    uint8_t cnt = (s->swatches && s->swatch_count > 0u) ? s->swatch_count : def_cnt;
    for (uint8_t i = 0u; i < cnt; i++) {
        GuiRect sr;
        if (egui_colorpicker_swatch_rect(ctx, idx, i, &sr) && egui__pt_in_rect(sr, x, y)) {
            s->drag_part = 0u;
            uint8_t r = 0u, g = 0u, b = 0u;
            cp_unpack_rgb8(sws[i], &r, &g, &b);
            cp_rgb8_to_hsv(r, g, b, &s->hue, &s->sat, &s->val);
            egui_invalidate_node(ctx, idx);
            if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
            return;
        }
    }
}

/** Update SV or hue coordinates while dragging inside `TAG_COLORPICKER`. */
void egui__colorpicker_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiColorPickerSlot *s = find_cp_slot(ctx, idx);
    if (!s || s->drag_part == 0u) return;
    GuiRect sv, hue_r;
    if (!egui_colorpicker_rects(ctx, idx, &sv, &hue_r, (GuiRect *)0)) return;
    if (s->drag_part == 1u)
        cp_update_sv(ctx, idx, s, sv, x, y);
    else if (s->drag_part == 2u)
        cp_update_hue(ctx, idx, s, hue_r, x);
}

/** Clear active `drag_part` on pointer release. */
void egui__colorpicker_touch_up(GuiCtx *ctx, GuiIdx idx)
{
    GuiColorPickerSlot *s = find_cp_slot(ctx, idx);
    if (s) s->drag_part = 0u;
}

/** Adjust hue (Left/Right), value (Up/Down), and saturation (PageUp/PageDown) via keyboard. */
void egui__colorpicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    uint16_t nh = s->hue;
    int32_t nsat = s->sat;
    int32_t nval = s->val;

    if (key == EGUI_KEY_LEFT)
        nh = (uint16_t)((nh + 360u - 15u) % 360u);
    else if (key == EGUI_KEY_RIGHT)
        nh = (uint16_t)((nh + 15u) % 360u);
    else if (key == EGUI_KEY_UP)
        nval += 16;
    else if (key == EGUI_KEY_DOWN)
        nval -= 16;
    else if (key == EGUI_KEY_PAGE_UP)
        nsat += 16;
    else if (key == EGUI_KEY_PAGE_DOWN)
        nsat -= 16;
    else
        return;

    if (nsat < 0) nsat = 0;
    if (nsat > 255) nsat = 255;
    if (nval < 0) nval = 0;
    if (nval > 255) nval = 255;
    if (nh != s->hue || (uint8_t)nsat != s->sat || (uint8_t)nval != s->val) {
        s->hue = nh;
        s->sat = (uint8_t)nsat;
        s->val = (uint8_t)nval;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
    }
}

/** Format `(r, g, b)` as uppercase `"#RRGGBB"` into 8-byte `buf` without `snprintf`. */
static void cp_fmt_hex(uint8_t r, uint8_t g, uint8_t b, char *buf)
{
    static const char k_hex[] = "0123456789ABCDEF";
    buf[0] = '#';
    buf[1] = k_hex[(r >> 4) & 0x0Fu];
    buf[2] = k_hex[r & 0x0Fu];
    buf[3] = k_hex[(g >> 4) & 0x0Fu];
    buf[4] = k_hex[g & 0x0Fu];
    buf[5] = k_hex[(b >> 4) & 0x0Fu];
    buf[6] = k_hex[b & 0x0Fu];
    buf[7] = '\0';
}

/** Paint `TAG_COLORPICKER`: 2x2-blocked SV square, rainbow hue bar, preview `#RRGGBB`, and
 * swatches. */
void egui__colorpicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                             const CssComputed *st)
{
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = st->border_w ? st->border_color : EGUI_COL(0xCB, 0xD5, 0xE1);
    if (n->state & ST_FOCUSED) bd = EGUI_COL(0x25, 0x63, 0xEB);

    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, bd);

    GuiRect sv, hue_r, prev_r;
    if (!egui_colorpicker_rects(ctx, idx, &sv, &hue_r, &prev_r)) return;
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    uint16_t hue = s ? s->hue : 220u;
    uint8_t sat = s ? s->sat : 220u;
    uint8_t val = s ? s->val : 235u;

    /* SV gradient square clipped directly to intersection with tile clip */
    GuiRect sv_clip;
    if (egui__rect_intersect(sv, *clip, &sv_clip)) {
        int32_t sw = (int32_t)sv.x2 - (int32_t)sv.x1;
        int32_t sh = (int32_t)sv.y2 - (int32_t)sv.y1;
        if (sw > 0 && sh > 0) {
            int16_t start_y = (int16_t)(sv.y1 + (((sv_clip.y1 - sv.y1) / 2) * 2));
            int16_t start_x = (int16_t)(sv.x1 + (((sv_clip.x1 - sv.x1) / 2) * 2));
            for (int16_t y = start_y; y <= sv_clip.y2; y = (int16_t)(y + 2)) {
                int32_t ry = y - sv.y1;
                if (ry > sh) ry = sh;
                uint8_t cv = (uint8_t)(((sh - ry) * 255 + sh / 2) / sh);
                for (int16_t x = start_x; x <= sv_clip.x2; x = (int16_t)(x + 2)) {
                    int32_t rx = x - sv.x1;
                    if (rx > sw) rx = sw;
                    uint8_t cs = (uint8_t)((rx * 255 + sw / 2) / sw);
                    uint8_t r = 0u, g = 0u, b = 0u;
                    cp_hsv_to_rgb8(hue, cs, cv, &r, &g, &b);
                    int16_t x2 = (x + 1 <= sv.x2) ? (int16_t)(x + 1) : sv.x2;
                    int16_t y2 = (y + 1 <= sv.y2) ? (int16_t)(y + 1) : sv.y2;
                    GuiRect cell = {x, y, x2, y2};
                    egui_draw_rect(buf, stride, tile, &sv_clip, cell, cp_pack_rgb8(r, g, b));
                }
            }
            int16_t kx = (int16_t)(sv.x1 + ((int32_t)sat * sw + 127) / 255);
            int16_t ky = (int16_t)(sv.y1 + ((int32_t)(255u - val) * sh + 127) / 255);
            egui_draw_circle(buf, stride, tile, &sv_clip, kx, ky, 4, EGUI_COLOR_BLACK, false);
            egui_draw_circle(buf, stride, tile, &sv_clip, kx, ky, 3, EGUI_COLOR_WHITE, false);
        }
    }

    /* Rainbow hue strip */
    GuiRect hue_clip;
    if (egui__rect_intersect(hue_r, *clip, &hue_clip)) {
        int32_t hw = (int32_t)hue_r.x2 - (int32_t)hue_r.x1;
        if (hw > 0) {
            int16_t sx = (int16_t)(hue_r.x1 + (((hue_clip.x1 - hue_r.x1) / 2) * 2));
            for (int16_t x = sx; x <= hue_clip.x2; x = (int16_t)(x + 2)) {
                uint16_t h = (uint16_t)(((x - hue_r.x1) * 359 + hw / 2) / hw);
                uint8_t r = 0u, g = 0u, b = 0u;
                cp_hsv_to_rgb8(h, 255u, 255u, &r, &g, &b);
                int16_t x2 = (x + 1 <= hue_r.x2) ? (int16_t)(x + 1) : hue_r.x2;
                GuiRect strip = {x, hue_r.y1, x2, hue_r.y2};
                egui_draw_rect(buf, stride, tile, &hue_clip, strip, cp_pack_rgb8(r, g, b));
            }
            int16_t hx = (int16_t)(hue_r.x1 + ((int32_t)hue * hw + 179) / 359);
            GuiRect mark = {(int16_t)(hx - 1), hue_r.y1, (int16_t)(hx + 1), hue_r.y2};
            egui_draw_rect(buf, stride, tile, &hue_clip, mark, EGUI_COLOR_WHITE);
        }
    }

    /* Preview & #RRGGBB text */
    uint8_t pr = 0u, pg = 0u, pb = 0u;
    cp_hsv_to_rgb8(hue, sat, val, &pr, &pg, &pb);
    GuiColor sel_c = cp_pack_rgb8(pr, pg, pb);
    if (prev_r.x2 >= prev_r.x1) {
        int16_t sw_w = (int16_t)(prev_r.y2 - prev_r.y1 + 1);
        GuiRect pbox = {prev_r.x1, prev_r.y1, (int16_t)(prev_r.x1 + sw_w + 8), prev_r.y2};
        egui_draw_rrect(buf, stride, tile, clip, pbox, 4u, sel_c);
        egui_draw_rrect_border(buf, stride, tile, clip, pbox, 4u, 1u, bd);
        char hex[8];
        cp_fmt_hex(pr, pg, pb, hex);
        GuiRect hbox = {(int16_t)(pbox.x2 + 6), prev_r.y1, prev_r.x2, prev_r.y2};
        GuiColor fg =
            (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : EGUI_COL(0x0F, 0x17, 0x2A);
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, hbox, hex, st->font_size, fg,
                               TEXT_ALIGN_LEFT);
    }

    /* Preset swatches */
    uint8_t def_cnt = 0u;
    const GuiColor *sws =
        (s && s->swatches && s->swatch_count > 0u) ? s->swatches : cp_default_swatches(&def_cnt);
    uint8_t cnt = (s && s->swatches && s->swatch_count > 0u) ? s->swatch_count : def_cnt;
    for (uint8_t i = 0u; i < cnt; i++) {
        GuiRect sr;
        if (!egui_colorpicker_swatch_rect(ctx, idx, i, &sr)) break;
        egui_draw_rrect(buf, stride, tile, clip, sr, 3u, sws[i]);
        if (sws[i] == sel_c) {
            egui_draw_rrect_border(buf, stride, tile, clip, sr, 3u, 2u, EGUI_COLOR_BLACK);
        }
    }
}

/** Configure initial selected color and `EGUI_COLORPICKER_*` visibility flags on node `idx`. */
bool egui_colorpicker_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, uint8_t flags)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return false;
    s->flags = flags;
    uint8_t r = 0u, g = 0u, b = 0u;
    cp_unpack_rgb8(color, &r, &g, &b);
    cp_rgb8_to_hsv(r, g, b, &s->hue, &s->sat, &s->val);
    egui_invalidate_node(ctx, idx);
    return true;
}

/** Update selected RGB color on `TAG_COLORPICKER` node `idx` and repaint. */
void egui_colorpicker_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    uint8_t r = 0u, g = 0u, b = 0u;
    cp_unpack_rgb8(color, &r, &g, &b);
    cp_rgb8_to_hsv(r, g, b, &s->hue, &s->sat, &s->val);
    egui_invalidate_node(ctx, idx);
}

/** Return the currently selected color encoded as native `GuiColor`. */
GuiColor egui_colorpicker_get_color(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    return cp_slot_color(s);
}

/** Set color directly in HSV space (`hue % 360`, `sat 0..255`, `val 0..255`) and repaint. */
void egui_colorpicker_set_hsv(GuiCtx *ctx, GuiIdx idx, uint16_t hue, uint8_t sat, uint8_t val)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    s->hue = (uint16_t)(hue % 360u);
    s->sat = sat;
    s->val = val;
    egui_invalidate_node(ctx, idx);
}

/** Read current `(hue, sat, val)` state; returns false if node `idx` has no bound slot. */
bool egui_colorpicker_get_hsv(const GuiCtx *ctx, GuiIdx idx, uint16_t *out_hue, uint8_t *out_sat,
                              uint8_t *out_val)
{
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    if (!s) return false;
    if (out_hue) *out_hue = s->hue;
    if (out_sat) *out_sat = s->sat;
    if (out_val) *out_val = s->val;
    return true;
}

/** Bind a caller-owned preset swatch palette (`swatches[0..count)`), or NULL to restore defaults.
 */
void egui_colorpicker_set_swatches(GuiCtx *ctx, GuiIdx idx, const GuiColor *swatches, uint8_t count)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    s->swatches = swatches;
    s->swatch_count = swatches ? count : 0u;
    egui_invalidate_node(ctx, idx);
}

/** Set `EGUI_COLORPICKER_*` display flags and invalidate if changed. */
void egui_colorpicker_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s || s->flags == flags) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

/** Read active `EGUI_COLORPICKER_*` display flags on node `idx`. */
uint8_t egui_colorpicker_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

/** Register color-change callback invoked on SV/hue drag, keyboard nudge, or swatch click. */
void egui_colorpicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                    void (*on_change)(GuiIdx node, GuiColor color, void *user))
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (s) s->on_change = on_change;
}

/** Initialize all color picker slots during context reset. */
void egui__colorpicker_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++)
        cp_reset_slot(&ctx->colorpickers[i]);
}

/** Release color picker slot bound to destroyed node `idx`. */
void egui__colorpicker_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++) {
        if (ctx->colorpickers[i].node == idx) cp_reset_slot(&ctx->colorpickers[i]);
    }
}

#else
typedef int egui_disabled_tu_colorpicker_t;
#endif /* EGUI_USE_PICKERS */
