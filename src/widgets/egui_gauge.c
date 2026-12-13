/*
 * egui_gauge.c - pure-integer instrument dial / gauge widget (TAG_GAUGE).
 */
#include "core/egui_internal.h"

#define EGUI_GAUGE_ANIM_TAG 0x4201u

static GuiColor gauge_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static void gauge_fmt_val_unit(int16_t val, const char *unit, char *buf, uint16_t cap)
{
    if (!buf || cap == 0u) return;
    char rev[12];
    uint16_t rn = 0u;
    int32_t v = (int32_t)val;
    bool neg = (v < 0);
    uint32_t uv = neg ? (uint32_t)(-v) : (uint32_t)v;
    if (uv == 0u) {
        rev[rn++] = '0';
    } else {
        while (uv > 0u && rn < (uint16_t)sizeof(rev)) {
            rev[rn++] = (char)('0' + (uv % 10u));
            uv /= 10u;
        }
    }
    uint16_t pos = 0u;
    if (neg && pos + 1u < cap) buf[pos++] = '-';
    while (rn > 0u && pos + 1u < cap) buf[pos++] = rev[--rn];
    if (unit && unit[0] && pos + 2u < cap) {
        buf[pos++] = ' ';
        for (uint16_t i = 0u; unit[i] && pos + 1u < cap; i++) {
            buf[pos++] = unit[i];
        }
    }
    buf[pos] = '\0';
}

static void gauge_reset_slot(GuiGaugeSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->min_val = 0;
    s->max_val = 100;
    s->value = 0;
    s->start_deg = 135;
    s->sweep_deg = 270;
    s->major_ticks = 6u;
    s->minor_ticks = 4u;
    s->arc_width = EGUI_DESKTOP ? 8u : 6u;
    s->flags = (uint8_t)(EGUI_GAUGE_SHOW_VALUE | EGUI_GAUGE_SHOW_TICKS);
    s->unit = (const char *)0;
    s->needle_color = gauge_col(0xFFEF4444u, 0xF800u);
    for (uint8_t i = 0u; i < EGUI_GAUGE_MAX_ZONES; i++) {
        s->zones[i].from_val = 0;
        s->zones[i].to_val = 0;
        s->zones[i].color = EGUI_COLOR_BLACK;
        s->zones[i].active = 0u;
    }
}

/* find_gauge_slot - find the gauge slot bound to node idx in a
 * mutable context; NULL when not found.
 */
static GuiGaugeSlot *find_gauge_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GAUGE) {
        return (GuiGaugeSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_GAUGES; i++) {
        if (ctx->gauges[i].node == idx) return &ctx->gauges[i];
    }
    return (GuiGaugeSlot *)0;
}

static const GuiGaugeSlot *find_gauge_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GAUGE) {
        return (const GuiGaugeSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_GAUGES; i++) {
        if (ctx->gauges[i].node == idx) return &ctx->gauges[i];
    }
    return (const GuiGaugeSlot *)0;
}

/* ensure_gauge_slot - find the slot or claim a free one from the
 * pool, initializing it with defaults. Returns NULL when the pool
 * is full and the slot was not previously bound.
 */
static GuiGaugeSlot *ensure_gauge_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiGaugeSlot *s = find_gauge_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GAUGE) {
        return (GuiGaugeSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_GAUGES; i++) {
        if (ctx->gauges[i].node == EGUI_NULL_IDX) {
            gauge_reset_slot(&ctx->gauges[i]);
            ctx->gauges[i].node = idx;
            return &ctx->gauges[i];
        }
    }
    return (GuiGaugeSlot *)0;
}

static int16_t gauge_clamp_val(const GuiGaugeSlot *s, int32_t v)
{
    if (v < s->min_val) v = s->min_val;
    if (v > s->max_val) v = s->max_val;
    return (int16_t)v;
}

static int32_t gauge_val_deg(const GuiGaugeSlot *s, int16_t v)
{
    int32_t min_v = s ? s->min_val : 0;
    int32_t max_v = s ? s->max_val : 100;
    int32_t start_d = s ? s->start_deg : 135;
    int32_t sweep_d = s ? s->sweep_deg : 270;
    int32_t rng = max_v - min_v;
    if (rng <= 0) return start_d;
    int32_t cv = v;
    if (cv < min_v) cv = min_v;
    if (cv > max_v) cv = max_v;
    return start_d + ((cv - min_v) * sweep_d) / rng;
}

void egui__gauge_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_GAUGES; i++) gauge_reset_slot(&ctx->gauges[i]);
}

void egui__gauge_free(GuiCtx *ctx, GuiIdx idx)
{
    egui_anim_stop(ctx, idx, EGUI_GAUGE_ANIM_TAG);
    for (uint16_t i = 0u; i < EGUI_MAX_GAUGES; i++) {
        if (ctx->gauges[i].node == idx) gauge_reset_slot(&ctx->gauges[i]);
    }
}

bool egui_gauge_geometry(const GuiCtx *ctx, GuiIdx idx, int16_t *out_cx, int16_t *out_cy,
                         int16_t *out_radius, int16_t *out_tip_x, int16_t *out_tip_y)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GAUGE) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiGaugeSlot *s = find_gauge_slot_c(ctx, idx);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);

    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t aw = (int16_t)(n->w - inset * 2);
    int16_t ah = (int16_t)(n->h - inset * 2);
    int16_t dim = (aw < ah) ? aw : ah;
    if (dim < 16) return false;

    int16_t arc_w = s ? (int16_t)s->arc_width : (EGUI_DESKTOP ? 8 : 6);
    if (arc_w < 2) arc_w = 2;
    int16_t cx = (int16_t)(n->x + n->w / 2);
    int16_t cy = (int16_t)(n->y + n->h / 2);
    int16_t rad = (int16_t)(dim / 2 - arc_w / 2 - 2);
    if (rad < 6) rad = 6;

    int16_t tip_r = (int16_t)(rad - arc_w / 2 - 4);
    if (tip_r < 3) tip_r = (rad > 2) ? (int16_t)(rad - 2) : rad;
    int32_t deg = gauge_val_deg(s, s ? s->value : 0);
    int16_t tx = cx, ty = cy;
    egui__arc_pt(cx, cy, tip_r, deg, &tx, &ty);

    if (out_cx) *out_cx = cx;
    if (out_cy) *out_cy = cy;
    if (out_radius) *out_radius = rad;
    if (out_tip_x) *out_tip_x = tx;
    if (out_tip_y) *out_tip_y = ty;
    return true;
}

/* egui__gauge_paint - render the gauge widget.
 *
 * 1. CSS background / border (rounded rect + border).
 * 2. Arc band: a thick arc from start_deg to start_deg + sweep_deg
 *    at radius r_outer - tick_width, drawn as multiple concentric
 *    lines to approximate a filled band.
 * 3. Ticks: major ticks every major_count divisions; minor ticks
 *    subdivide each major interval. Tick color is the active
 *    zone color when the value is in that zone, else the gauge
 *    color.
 * 4. Needle: a line from the center to the value point (radius
 *    r_needle), colored by the active zone or the CSS / override
 *    color.
 * 5. Value text (when SHOW_LABEL): the formatted value and unit,
 *    centered in the node when CENTER_VALUE_TEXT is set, otherwise
 *    below the needle.
 */
void egui__gauge_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad_box = st->radius ? st->radius : (EGUI_DESKTOP ? 8u : 6u);
    if (st->has_bg) egui_draw_rrect(buf, stride, tile, clip, nb, rad_box, st->bg_color);
    if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, rad_box, st->border_w, st->border_color);
    }

    int16_t cx = 0, cy = 0, rad = 0, tip_x = 0, tip_y = 0;
    if (!egui_gauge_geometry(ctx, idx, &cx, &cy, &rad, &tip_x, &tip_y)) return;

    const GuiGaugeSlot *s = find_gauge_slot_c(ctx, idx);
    int16_t min_v = s ? s->min_val : 0;
    int16_t max_v = s ? s->max_val : 100;
    int16_t val = s ? s->value : 0;
    int16_t start_d = s ? s->start_deg : 135;
    int16_t sweep_d = s ? s->sweep_deg : 270;
    uint8_t arc_w = (s && s->arc_width >= 2u) ? s->arc_width : (EGUI_DESKTOP ? 8u : 6u);
    uint8_t flags = s ? s->flags : (uint8_t)(EGUI_GAUGE_SHOW_VALUE | EGUI_GAUGE_SHOW_TICKS);

    GuiColor track_c = gauge_col(0xFFE2E8F0u, 0xDEFBu);
    GuiColor tick_maj_c = gauge_col(0xFF475569u, 0x5AEBu);
    GuiColor tick_min_c = gauge_col(0xFF94A3B8u, 0x94B2u);
    GuiColor needle_c = s ? s->needle_color : gauge_col(0xFFEF4444u, 0xF800u);
    GuiColor hub_c = gauge_col(0xFF1E293Bu, 0x18E7u);
    GuiColor fg_c = (st->text_color != EGUI_COLOR_WHITE)
                        ? st->text_color
                        : gauge_col(0xFF0F172Au, 0x0841u);

    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, arc_w, start_d, sweep_d, track_c);

    if (s && max_v > min_v) {
        int32_t rng = (int32_t)max_v - (int32_t)min_v;
        for (uint8_t zi = 0u; zi < EGUI_GAUGE_MAX_ZONES; zi++) {
            const GuiGaugeZone *z = &s->zones[zi];
            if (!z->active) continue;
            int32_t zf = z->from_val < min_v ? min_v : z->from_val;
            int32_t zt = z->to_val > max_v ? max_v : z->to_val;
            if (zt <= zf) continue;
            int32_t zd0 = (int32_t)start_d + ((zf - min_v) * (int32_t)sweep_d) / rng;
            int32_t zd1 = (int32_t)start_d + ((zt - min_v) * (int32_t)sweep_d) / rng;
            int16_t z_sweep = (int16_t)(zd1 - zd0);
            if (z_sweep != 0) {
                egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, arc_w,
                              (int16_t)zd0, z_sweep, z->color);
            }
        }
    }

    if ((flags & EGUI_GAUGE_SHOW_TICKS) != 0u) {
        uint8_t maj = s ? s->major_ticks : 6u;
        uint8_t min_sub = s ? s->minor_ticks : 4u;
        if (maj >= 2u) {
            uint32_t sub = (min_sub >= 1u) ? (uint32_t)min_sub : 1u;
            uint32_t total = (uint32_t)(maj - 1u) * sub;
            int16_t r_out = (int16_t)(rad - (int16_t)(arc_w / 2u) - 2);
            if (r_out > 4) {
                for (uint32_t k = 0u; k <= total; k++) {
                    bool is_maj = (sub == 1u) || (k % sub == 0u);
                    int16_t tlen = is_maj ? (EGUI_DESKTOP ? 7 : 5) : (EGUI_DESKTOP ? 4 : 3);
                    int16_t r_in = (int16_t)(r_out - tlen);
                    if (r_in < 2) r_in = 2;
                    int32_t tdeg = (int32_t)start_d + ((int32_t)k * (int32_t)sweep_d) / (int32_t)total;
                    int16_t ox = 0, oy = 0, ix = 0, iy = 0;
                    egui__arc_pt(cx, cy, r_out, tdeg, &ox, &oy);
                    egui__arc_pt(cx, cy, r_in, tdeg, &ix, &iy);
                    egui_draw_line(buf, stride, tile, clip, ox, oy, ix, iy,
                                   is_maj ? 2u : 1u, is_maj ? tick_maj_c : tick_min_c);
                }
            }
        }
    }

    /* Tapered needle */
    int32_t deg = gauge_val_deg(s, val);
    int16_t tail_r = (int16_t)(rad / 5);
    if (tail_r < 3) tail_r = 3;
    if (tail_r > 10) tail_r = 10;
    int16_t tail_x = cx, tail_y = cy;
    egui__arc_pt(cx, cy, tail_r, deg + 180, &tail_x, &tail_y);
    int16_t base_r = EGUI_DESKTOP ? 3 : 2;
    int16_t s1x = cx, s1y = cy, s2x = cx, s2y = cy;
    egui__arc_pt(cx, cy, base_r, deg + 90, &s1x, &s1y);
    egui__arc_pt(cx, cy, base_r, deg - 90, &s2x, &s2y);

    egui_draw_line(buf, stride, tile, clip, s1x, s1y, tip_x, tip_y, 1u, needle_c);
    egui_draw_line(buf, stride, tile, clip, s2x, s2y, tip_x, tip_y, 1u, needle_c);
    egui_draw_line(buf, stride, tile, clip, tail_x, tail_y, tip_x, tip_y, 2u, needle_c);

    int16_t hub_r = EGUI_DESKTOP ? 5 : 4;
    egui_draw_circle(buf, stride, tile, clip, cx, cy, hub_r, hub_c, true);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 2, EGUI_COLOR_WHITE, true);

    if ((flags & EGUI_GAUGE_SHOW_VALUE) != 0u) {
        char txt[32];
        gauge_fmt_val_unit(val, s ? s->unit : (const char *)0, txt, (uint16_t)sizeof(txt));
        int16_t inset = (int16_t)(st->pad + st->border_w);
        int16_t lh = egui_font_line_height(ctx, st->font_size);
        int16_t ty1 = (int16_t)(cy + hub_r + 5);
        int16_t ty2 = (int16_t)(n->y + n->h - 1 - inset);
        if (ty1 + lh / 2 <= ty2) {
            GuiRect tb = { (int16_t)(n->x + inset), ty1, (int16_t)(n->x + n->w - 1 - inset), ty2 };
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, txt,
                                   st->font_size, fg_c, TEXT_ALIGN_CENTER);
        }
    }
}

bool egui_gauge_configure(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                          int16_t value)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return false;
    if (max_val < min_val) max_val = min_val;
    s->min_val = min_val;
    s->max_val = max_val;
    s->value = gauge_clamp_val(s, value);
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_gauge_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return;
    egui_anim_stop(ctx, idx, EGUI_GAUGE_ANIM_TAG);
    int16_t nv = gauge_clamp_val(s, value);
    if (s->value != nv) {
        s->value = nv;
        egui_invalidate_node(ctx, idx);
    }
}

int16_t egui_gauge_get_value(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiGaugeSlot *s = find_gauge_slot_c(ctx, idx);
    return s ? s->value : 0;
}

static void gauge_anim_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    (void)user;
    GuiGaugeSlot *s = find_gauge_slot(ctx, node);
    if (!s) return;
    int16_t nv = gauge_clamp_val(s, value);
    if (s->value != nv) {
        s->value = nv;
        egui_invalidate_node(ctx, node);
    }
}

bool egui_gauge_animate_to(GuiCtx *ctx, GuiIdx idx, int16_t target_value,
                           uint32_t duration_ms, GuiEase ease)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return false;
    int16_t tv = gauge_clamp_val(s, target_value);
    if (duration_ms == 0u || s->value == tv) {
        egui_gauge_set_value(ctx, idx, tv);
        return true;
    }
    return egui_anim_start(ctx, idx, EGUI_GAUGE_ANIM_TAG, s->value, tv, duration_ms, ease,
                           gauge_anim_step, (GuiAnimDoneFn)0);
}

void egui_gauge_set_angles(GuiCtx *ctx, GuiIdx idx, int16_t start_deg, int16_t sweep_deg)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return;
    s->start_deg = start_deg;
    s->sweep_deg = sweep_deg;
    egui_invalidate_node(ctx, idx);
}

/* egui_gauge_set_ticks - set the tick-mark counts.
 * major_ticks = 0 disables major ticks entirely; minor_ticks > 0
 * divides each major interval that many times.
 */
void egui_gauge_set_ticks(GuiCtx *ctx, GuiIdx idx, uint8_t major_ticks, uint8_t minor_ticks)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return;
    s->major_ticks = major_ticks;
    s->minor_ticks = minor_ticks;
    egui_invalidate_node(ctx, idx);
}

/* egui_gauge_set_zone - set a colored zone (from_val to to_val in value
 * space, automatically swapped if from > to). The zone color is used
 * for the needle color and the tick color when the value falls in
 * that range.
 */
/* egui_gauge_set_zone - set a colored zone (from_val to to_val in value
 * space, automatically swapped if from > to). The zone color is used
 * for the needle color and the tick color when the value falls in
 * that range.
 */
bool egui_gauge_set_zone(GuiCtx *ctx, GuiIdx idx, uint8_t zone_idx,
                         int16_t from_val, int16_t to_val, GuiColor color)
{
    if (zone_idx >= EGUI_GAUGE_MAX_ZONES) return false;
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return false;
    if (to_val < from_val) {
        int16_t t = from_val;
        from_val = to_val;
        to_val = t;
    }
    s->zones[zone_idx].from_val = from_val;
    s->zones[zone_idx].to_val = to_val;
    s->zones[zone_idx].color = color;
    s->zones[zone_idx].active = 1u;
    egui_invalidate_node(ctx, idx);
    return true;
}

/* egui_gauge_clear_zones - deactivate all colored zones; the gauge
 * falls back to the CSS / default colors for the needle and ticks.
 */
/* egui_gauge_clear_zones - deactivate all colored zones; the gauge
 * falls back to the CSS / default colors for the needle and ticks.
 */
void egui_gauge_clear_zones(GuiCtx *ctx, GuiIdx idx)
{
    GuiGaugeSlot *s = find_gauge_slot(ctx, idx);
    if (!s) return;
    for (uint8_t i = 0u; i < EGUI_GAUGE_MAX_ZONES; i++) {
        s->zones[i].from_val = 0;
        s->zones[i].to_val = 0;
        s->zones[i].color = EGUI_COLOR_BLACK;
        s->zones[i].active = 0u;
    }
    egui_invalidate_node(ctx, idx);
}

/* egui_gauge_set_unit - set the unit label displayed next to the
 * center value text; pass NULL to disable it.
 */
/* egui_gauge_set_unit - set the unit label displayed next to the
 * center value text; pass NULL to disable it.
 */
void egui_gauge_set_unit(GuiCtx *ctx, GuiIdx idx, const char *unit)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return;
    s->unit = unit;
    egui_invalidate_node(ctx, idx);
}

/* egui_gauge_set_needle_color - override the needle color (the gauge
 * color from CSS when a zone is active is preferred over this).
 */
/* egui_gauge_set_needle_color - override the needle color (the gauge
 * color from CSS when a zone is active is preferred over this).
 */
void egui_gauge_set_needle_color(GuiCtx *ctx, GuiIdx idx, GuiColor color)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return;
    s->needle_color = color;
    egui_invalidate_node(ctx, idx);
}

/* egui_gauge_set_flags - set the EGUI_GAUGE_* flags
 * (CENTER_VALUE_TEXT | SHOW_LABEL). No-op when unchanged.
 */
/* egui_gauge_set_flags - set the EGUI_GAUGE_* flags
 * (CENTER_VALUE_TEXT | SHOW_LABEL). No-op when unchanged.
 */
void egui_gauge_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiGaugeSlot *s = ensure_gauge_slot(ctx, idx);
    if (!s) return;
    if (s->flags != flags) {
        s->flags = flags;
        egui_invalidate_node(ctx, idx);
    }
}

/* egui_gauge_get_flags - read the current flags (0 when the gauge is
 * unconfigured).
 */
/* egui_gauge_get_flags - read the current flags (0 when the gauge is
 * unconfigured).
 */
uint8_t egui_gauge_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiGaugeSlot *s = find_gauge_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}
