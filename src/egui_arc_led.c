/*
 * egui_arc_led.c - integer rotary arc knob (TAG_ARC) and status LED (TAG_LED).
 */
#include "egui_internal.h"

static GuiColor al_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static GuiColor al_scale_brightness(GuiColor c, uint8_t bri)
{
#if EGUI_COLOR_DEPTH == 32
    uint32_t a = (c >> 24) & 0xFFu;
    uint32_t r = (((c >> 16) & 0xFFu) * bri + 127u) / 255u;
    uint32_t g = (((c >> 8) & 0xFFu) * bri + 127u) / 255u;
    uint32_t b = ((c & 0xFFu) * bri + 127u) / 255u;
    return (GuiColor)((a << 24) | (r << 16) | (g << 8) | b);
#else
    uint32_t r = (((c >> 11) & 0x1Fu) * bri + 127u) / 255u;
    uint32_t g = (((c >> 5) & 0x3Fu) * bri + 127u) / 255u;
    uint32_t b = ((c & 0x1Fu) * bri + 127u) / 255u;
    return (GuiColor)((r << 11) | (g << 5) | b);
#endif
}

static GuiColor al_darken_half(GuiColor c)
{
    return al_scale_brightness(c, 150u);
}

static int32_t arc_atan2_deg(int32_t dy, int32_t dx)
{
    /* atan(i / 32) in tenths of a degree for i = 0..32 */
    static const uint16_t k_atan_q10[33] = {
          0u,  18u,  36u,  54u,  71u,  89u, 106u, 123u, 140u, 157u, 174u,
        190u, 206u, 221u, 236u, 251u, 266u, 280u, 294u, 307u, 320u, 333u,
        345u, 357u, 369u, 380u, 391u, 402u, 412u, 422u, 432u, 441u, 450u
    };
    int32_t ax = dx < 0 ? -dx : dx;
    int32_t ay = dy < 0 ? -dy : dy;
    if (ax == 0 && ay == 0) return 0;

    int32_t small = (ax < ay) ? ax : ay;
    int32_t large = (ax > ay) ? ax : ay;
    int32_t scaled = (small * 32 * 256) / large;
    int32_t idx = scaled >> 8;
    int32_t frac = scaled & 255;
    if (idx >= 32) {
        idx = 32;
        frac = 0;
    }
    int32_t a0 = (int32_t)k_atan_q10[idx];
    int32_t a1 = (idx < 32) ? (int32_t)k_atan_q10[idx + 1] : a0;
    int32_t tenths = a0 + (((a1 - a0) * frac + 128) >> 8);
    int32_t ang0 = (tenths + 5) / 10;
    int32_t q1 = (ay > ax) ? (90 - ang0) : ang0;

    int32_t deg = 0;
    if (dx >= 0 && dy >= 0) deg = q1;
    else if (dx < 0 && dy >= 0) deg = 180 - q1;
    else if (dx < 0 && dy < 0) deg = 180 + q1;
    else deg = 360 - q1;
    deg %= 360;
    if (deg < 0) deg += 360;
    return deg;
}

static void arc_reset_slot(GuiArcSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->min_val = 0;
    s->max_val = 100;
    s->value = 0;
    s->step = 1;
    s->start_deg = 135;
    s->sweep_deg = 270;
    s->thickness = EGUI_DESKTOP ? 8u : 6u;
    s->flags = EGUI_ARC_SHOW_VALUE;
    s->on_change = (void (*)(GuiIdx, int16_t, void *))0;
}

static void led_reset_slot(GuiLedSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->color = al_col(0xFF22C55Eu, 0x262B);
    s->brightness = 255u;
    s->on = true;
    s->blink_ms = 0u;
}

static GuiArcSlot *find_arc_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ARC) {
        return (GuiArcSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        if (ctx->arcs[i].node == idx) return &ctx->arcs[i];
    }
    return (GuiArcSlot *)0;
}

static const GuiArcSlot *find_arc_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ARC) {
        return (const GuiArcSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        if (ctx->arcs[i].node == idx) return &ctx->arcs[i];
    }
    return (const GuiArcSlot *)0;
}

static GuiArcSlot *ensure_arc_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiArcSlot *s = find_arc_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ARC) {
        return (GuiArcSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        if (ctx->arcs[i].node == EGUI_NULL_IDX) {
            s = &ctx->arcs[i];
            arc_reset_slot(s);
            s->node = idx;
            return s;
        }
    }
    return (GuiArcSlot *)0;
}

static GuiLedSlot *find_led_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LED) {
        return (GuiLedSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        if (ctx->leds[i].node == idx) return &ctx->leds[i];
    }
    return (GuiLedSlot *)0;
}

static const GuiLedSlot *find_led_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LED) {
        return (const GuiLedSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        if (ctx->leds[i].node == idx) return &ctx->leds[i];
    }
    return (const GuiLedSlot *)0;
}

static GuiLedSlot *ensure_led_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiLedSlot *s = find_led_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LED) {
        return (GuiLedSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        if (ctx->leds[i].node == EGUI_NULL_IDX) {
            s = &ctx->leds[i];
            led_reset_slot(s);
            s->node = idx;
            return s;
        }
    }
    return (GuiLedSlot *)0;
}

static void arc_eff_params(const GuiArcSlot *s, int16_t *min_v, int16_t *max_v,
                           int16_t *val, int16_t *step, int16_t *start_deg,
                           int16_t *sweep_deg, uint8_t *thick, uint8_t *flags)
{
    *min_v = s ? s->min_val : 0;
    *max_v = s ? s->max_val : 100;
    *val = s ? s->value : 0;
    *step = (s && s->step > 0) ? s->step : 1;
    *start_deg = s ? s->start_deg : 135;
    *sweep_deg = s ? s->sweep_deg : 270;
    *thick = (s && s->thickness > 0u) ? s->thickness : (EGUI_DESKTOP ? 8u : 6u);
    *flags = s ? s->flags : EGUI_ARC_SHOW_VALUE;
}

static int16_t arc_active_sweep(int16_t min_v, int16_t max_v, int16_t val, int16_t sweep_deg)
{
    int32_t span = (int32_t)max_v - (int32_t)min_v;
    if (span <= 0) return 0;
    int32_t v = (int32_t)val - (int32_t)min_v;
    if (v < 0) v = 0;
    if (v > span) v = span;
    int32_t sw = (v * (int32_t)sweep_deg + (sweep_deg >= 0 ? span / 2 : -span / 2)) / span;
    return (int16_t)sw;
}

static void arc_apply_value(GuiCtx *ctx, GuiIdx idx, GuiArcSlot *s, int32_t raw_val)
{
    int16_t min_v = s->min_val;
    int16_t max_v = s->max_val;
    int16_t step = (s->step > 0) ? s->step : 1;
    if (raw_val < min_v) raw_val = min_v;
    if (raw_val > max_v) raw_val = max_v;

    if (step > 1) {
        int32_t off = raw_val - min_v;
        off = ((off + step / 2) / step) * step;
        raw_val = min_v + off;
        if (raw_val > max_v) raw_val = max_v;
    }

    int16_t clamped = (int16_t)raw_val;
    if (s->value == clamped) return;
    s->value = clamped;
    egui_invalidate_node(ctx, idx);
    if (s->on_change) s->on_change(idx, s->value, ctx->user_data);
}

static void arc_fmt_int(int16_t val, char *buf, uint16_t cap)
{
    if (!buf || cap == 0u) return;
    char tmp[12];
    uint16_t n = 0u;
    int32_t v = val;
    bool neg = (v < 0);
    if (neg) v = -v;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < 10u) {
            tmp[n++] = (char)('0' + (v % 10));
            v /= 10;
        }
    }
    uint16_t pos = 0u;
    if (neg && pos + 1u < cap) buf[pos++] = '-';
    while (n > 0u && pos + 1u < cap) {
        buf[pos++] = tmp[--n];
    }
    buf[pos] = '\0';
}

void egui__arc_led_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        arc_reset_slot(&ctx->arcs[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        led_reset_slot(&ctx->leds[i]);
    }
}

void egui__arc_led_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        if (ctx->arcs[i].node == idx) arc_reset_slot(&ctx->arcs[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        if (ctx->leds[i].node == idx) led_reset_slot(&ctx->leds[i]);
    }
}

bool egui__arc_is_readonly(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    return s && ((s->flags & EGUI_ARC_READONLY) != 0u);
}

void egui__arc_touch_at(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || (s->flags & EGUI_ARC_READONLY) != 0u) return;

    int16_t cx = 0, cy = 0, rad = 0;
    if (!egui_arc_geometry(ctx, idx, &cx, &cy, &rad, (int16_t *)0, (int16_t *)0)) return;
    int32_t dx = (int32_t)x - (int32_t)cx;
    int32_t dy = (int32_t)y - (int32_t)cy;
    if (dx == 0 && dy == 0) return;

    int32_t deg = arc_atan2_deg(dy, dx);
    int32_t sweep = s->sweep_deg;
    if (sweep == 0) return;

    int32_t rel = 0;
    int32_t abs_sw = sweep > 0 ? sweep : -sweep;
    if (abs_sw > 360) abs_sw = 360;

    if (sweep > 0) {
        rel = (deg - (int32_t)s->start_deg) % 360;
        if (rel < 0) rel += 360;
    } else {
        rel = ((int32_t)s->start_deg - deg) % 360;
        if (rel < 0) rel += 360;
    }

    if (abs_sw < 360 && rel > abs_sw) {
        int32_t d_end = rel - abs_sw;
        int32_t d_start = 360 - rel;
        rel = (d_end <= d_start) ? abs_sw : 0;
    }

    int32_t span = (int32_t)s->max_val - (int32_t)s->min_val;
    if (span <= 0) return;
    int32_t val = (int32_t)s->min_val + (rel * span + abs_sw / 2) / abs_sw;
    arc_apply_value(ctx, idx, s, val);
}

bool egui__arc_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || (s->flags & EGUI_ARC_READONLY) != 0u || dy == 0) return false;
    int16_t step = (s->step > 0) ? s->step : 1;
    int32_t d = (dy < 0) ? (int32_t)step : -(int32_t)step;
    arc_apply_value(ctx, idx, s, (int32_t)s->value + d);
    return true;
}

void egui__arc_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || (s->flags & EGUI_ARC_READONLY) != 0u) return;
    int16_t step = (s->step > 0) ? s->step : 1;

    if (key == EGUI_KEY_LEFT || key == EGUI_KEY_DOWN) {
        arc_apply_value(ctx, idx, s, (int32_t)s->value - step);
    } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_UP) {
        arc_apply_value(ctx, idx, s, (int32_t)s->value + step);
    } else if (key == EGUI_KEY_PAGE_DOWN) {
        arc_apply_value(ctx, idx, s, (int32_t)s->value - step * 5);
    } else if (key == EGUI_KEY_PAGE_UP) {
        arc_apply_value(ctx, idx, s, (int32_t)s->value + step * 5);
    } else if (key == EGUI_KEY_HOME) {
        arc_apply_value(ctx, idx, s, s->min_val);
    } else if (key == EGUI_KEY_END) {
        arc_apply_value(ctx, idx, s, s->max_val);
    }
}

void egui__arc_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip,
                      const GuiNode *n, const CssComputed *st)
{
    if (st->has_bg) {
        GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
        egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    }
    if (st->border_w) {
        GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w, st->border_color);
    }

    int16_t cx = 0, cy = 0, rad = 0, tx = 0, ty = 0;
    if (!egui_arc_geometry(ctx, idx, &cx, &cy, &rad, &tx, &ty)) return;

    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    int16_t min_v = 0, max_v = 100, val = 0, step = 1, start_deg = 135, sweep_deg = 270;
    uint8_t thick = 6u, flags = EGUI_ARC_SHOW_VALUE;
    arc_eff_params(s, &min_v, &max_v, &val, &step, &start_deg, &sweep_deg, &thick, &flags);
    (void)step;

    GuiColor track_c = st->border_w ? st->border_color : al_col(0xFFE2E8F0u, 0xDEFB);
    GuiColor active_c = (n->state & ST_DISABLED) ? al_col(0xFF94A3B8u, 0x9537)
                      : (st->text_color != EGUI_COLOR_WHITE) ? st->text_color
                      : al_col(0xFF2563EBu, 0x231F);

    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, start_deg, sweep_deg, track_c);
    int16_t sw = arc_active_sweep(min_v, max_v, val, sweep_deg);
    if (sw != 0) {
        egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, start_deg, sw, active_c);
    }

    if ((flags & EGUI_ARC_READONLY) == 0u && !(n->state & ST_DISABLED)) {
        int16_t tr = (int16_t)(thick / 2u + 2u);
        if (tr < 4) tr = 4;
        GuiColor focus_c = (n->state & ST_FOCUSED) ? al_col(0xFF1D4ED8u, 0x1A7B) : active_c;
        egui_draw_circle(buf, stride, tile, clip, tx, ty, tr, focus_c, true);
        if (tr >= 4) {
            egui_draw_circle(buf, stride, tile, clip, tx, ty, (int16_t)(tr / 2),
                             al_col(0xFFFFFFFFu, 0xFFFF), true);
        }
    }

    char vbuf[16];
    const char *label = n->text;
    if (!label && (flags & EGUI_ARC_SHOW_VALUE) != 0u) {
        arc_fmt_int(val, vbuf, (uint16_t)sizeof(vbuf));
        label = vbuf;
    }
    if (label && label[0]) {
        int16_t inset = (int16_t)(st->pad + st->border_w);
        GuiRect tb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        GuiColor fg = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : al_col(0xFF0F172Au, 0x0841);
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, label,
                               st->font_size, fg, TEXT_ALIGN_CENTER);
    }
}

bool egui__led_is_blinking(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s && s->on && s->blink_ms > 0u;
}

void egui__led_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip,
                      const GuiNode *n, const CssComputed *st)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    GuiColor base_c = s ? s->color
                        : (st->has_bg ? st->bg_color : al_col(0xFF22C55Eu, 0x262B));
    uint8_t bri = s ? s->brightness : 255u;
    bool on = s ? s->on : true;
    uint16_t blink_ms = s ? s->blink_ms : 0u;

    bool lit = on;
    if (on && blink_ms > 0u) {
        uint32_t half = (uint32_t)(blink_ms / 2u);
        if (half == 0u) half = 1u;
        lit = ((ctx->anim_ms % (uint32_t)blink_ms) < half);
    }

    uint8_t eff_bri = lit ? bri : 64u;
    GuiColor fill = al_scale_brightness(base_c, eff_bri);
    GuiColor rim = st->border_w ? st->border_color : al_darken_half(fill);

    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t iw = (int16_t)(n->w - inset * 2);
    int16_t ih = (int16_t)(n->h - inset * 2);
    if (iw <= 2 || ih <= 2) return;

    int16_t min_d = (iw < ih) ? iw : ih;
    int16_t max_d = (iw > ih) ? iw : ih;
    if (max_d - min_d > min_d / 2) {
        GuiRect pb = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                       (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
        uint8_t rad = (uint8_t)(min_d / 2 > 255 ? 255 : min_d / 2);
        egui_draw_rrect(buf, stride, tile, clip, pb, rad, fill);
        egui_draw_rrect_border(buf, stride, tile, clip, pb, rad, 1u, rim);
    } else {
        int16_t cx = (int16_t)(n->x + n->w / 2);
        int16_t cy = (int16_t)(n->y + n->h / 2);
        int16_t rad = (int16_t)((min_d - 1) / 2);
        if (rad < 2) rad = 2;
        egui_draw_circle(buf, stride, tile, clip, cx, cy, rad, fill, true);
        egui_draw_circle(buf, stride, tile, clip, cx, cy, rad, rim, false);
        if (lit && rad >= 5) {
            int16_t hx = (int16_t)(cx - rad / 3);
            int16_t hy = (int16_t)(cy - rad / 3);
            egui_draw_circle(buf, stride, tile, clip, hx, hy, (int16_t)(rad / 4),
                             al_col(0xFFFFFFFFu, 0xFFFF), true);
        }
    }
}

bool egui_arc_configure(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                        int16_t value, int16_t step)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || max_val <= min_val || step <= 0) return false;
    s->min_val = min_val;
    s->max_val = max_val;
    s->step = step;
    if (value < min_val) value = min_val;
    if (value > max_val) value = max_val;
    s->value = value;
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_arc_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s) return;
    arc_apply_value(ctx, idx, s, value);
}

int16_t egui_arc_get_value(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    return s ? s->value : 0;
}

void egui_arc_set_angles(GuiCtx *ctx, GuiIdx idx, int16_t start_deg, int16_t sweep_deg)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s) return;
    if (sweep_deg > 360) sweep_deg = 360;
    if (sweep_deg < -360) sweep_deg = -360;
    s->start_deg = start_deg;
    s->sweep_deg = sweep_deg;
    egui_invalidate_node(ctx, idx);
}

void egui_arc_set_thickness(GuiCtx *ctx, GuiIdx idx, uint8_t thickness)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || thickness == 0u) return;
    s->thickness = thickness;
    egui_invalidate_node(ctx, idx);
}

void egui_arc_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_arc_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    return s ? s->flags : EGUI_ARC_SHOW_VALUE;
}

void egui_arc_set_on_change(GuiCtx *ctx, GuiIdx idx,
                            void (*on_change)(GuiIdx node, int16_t value, void *user))
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s) return;
    s->on_change = on_change;
}

bool egui_arc_geometry(const GuiCtx *ctx, GuiIdx idx, int16_t *out_cx, int16_t *out_cy,
                       int16_t *out_radius, int16_t *out_thumb_x, int16_t *out_thumb_y)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ARC) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    int16_t min_v = 0, max_v = 100, val = 0, step = 1, start_deg = 135, sweep_deg = 270;
    uint8_t thick = 6u, flags = EGUI_ARC_SHOW_VALUE;
    arc_eff_params(s, &min_v, &max_v, &val, &step, &start_deg, &sweep_deg, &thick, &flags);
    (void)step;
    (void)flags;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t iw = (int16_t)(n->w - inset * 2);
    int16_t ih = (int16_t)(n->h - inset * 2);
    int16_t min_dim = (iw < ih) ? iw : ih;
    int16_t margin = (int16_t)(thick / 2u + 3u);
    int16_t rad = (int16_t)(min_dim / 2 - margin);
    if (rad < 6) return false;

    int16_t cx = (int16_t)(n->x + n->w / 2);
    int16_t cy = (int16_t)(n->y + n->h / 2);
    int16_t sw = arc_active_sweep(min_v, max_v, val, sweep_deg);
    int16_t tx = cx, ty = cy;
    egui__arc_pt(cx, cy, rad, (int32_t)start_deg + (int32_t)sw, &tx, &ty);

    if (out_cx) *out_cx = cx;
    if (out_cy) *out_cy = cy;
    if (out_radius) *out_radius = rad;
    if (out_thumb_x) *out_thumb_x = tx;
    if (out_thumb_y) *out_thumb_y = ty;
    return true;
}

bool egui_led_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, bool on, uint8_t brightness)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s) return false;
    s->color = color;
    s->on = on;
    s->brightness = brightness;
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_led_set_on(GuiCtx *ctx, GuiIdx idx, bool on)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->on == on) return;
    s->on = on;
    egui_invalidate_node(ctx, idx);
}

bool egui_led_is_on(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s ? s->on : true;
}

void egui_led_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->color == color) return;
    s->color = color;
    egui_invalidate_node(ctx, idx);
}

GuiColor egui_led_get_color(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s ? s->color : al_col(0xFF22C55Eu, 0x262B);
}

void egui_led_set_brightness(GuiCtx *ctx, GuiIdx idx, uint8_t brightness)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->brightness == brightness) return;
    s->brightness = brightness;
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_led_get_brightness(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s ? s->brightness : 255u;
}

void egui_led_set_blink(GuiCtx *ctx, GuiIdx idx, uint16_t period_ms)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->blink_ms == period_ms) return;
    s->blink_ms = period_ms;
    egui_invalidate_node(ctx, idx);
}
