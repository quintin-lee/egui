/*
 * egui_arc_led.c - integer rotary arc knob (TAG_ARC) and status LED (TAG_LED).
 *
 * egui_arc (TAG_ARC) - a circular "donut" value control. The user drags the
 * thumb anywhere inside the widget: the pointer angle relative to the arc
 * start maps to a value in [min_val, max_val]. The whole math is
 * integer-only: a 33-entry tenths-of-a-degree atan lookup table gives the
 * pointer angle without a floating-point libm.
 *
 *   Creation / configuration:
 *     - Node: egui_add_node(ctx, parent, TAG_ARC, mask).
 *     - egui_arc_configure(min, max, value, step)  - range; step > 0;
 *       value is clamped into the range.
 *     - egui_arc_set_angles(start_deg, sweep_deg)  - the arc's start angle
 *       (degrees, 0 = +X axis, clockwise) and sweep. sweep > 0 is a
 *       clockwise sweep, < 0 counter-clockwise, 0 disables the control.
 *     - egui_arc_set_thickness(px)                 - ring thickness.
 *     - egui_arc_set_flags(EGUI_ARC_READONLY | EGUI_ARC_SHOW_VALUE).
 *     - egui_arc_set_on_change()                   - fires when the value
 *       lands (touch / wheel / keyboard), with ctx->user_data.
 *   Interaction:
 *     - Touch/press anywhere in the node drags the thumb (atan2 mapping);
 *       wheel and arrow keys nudge by step (PageUp/Down by 5*step,
 *       Home/End jump to the ends).
 *   Render:
 *     - egui__arc_paint() draws the CSS background/border, the full
 *       sweep as a grey track, the active portion up to the current
 *       value, the thumb (white-ringed circle at the value angle; focus
 *       ring color when focused), and the numeric value or a user label
 *       centered in the hole.
 *
 * egui_led (TAG_LED) - a simple on/off status indicator.
 *
 *   Creation / configuration:
 *     - Node: egui_add_node(ctx, parent, TAG_LED, mask).
 *     - egui_led_configure(color, on, brightness) - base look.
 *     - egui_led_set_on() / set_color() / set_brightness() /
 *       set_blink(period_ms): period 0 = steady, > 0 = square-wave blink
 *       driven by ctx->anim_ms.
 *   Render:
 *     - egui__led_paint() fills an ellipse or a circle (whichever fits the
 *       aspect ratio), brightens with the brightness factor, darkens to
 *       64% when off or during the blink low phase, and adds a rim plus a
 *       small specular highlight when lit.
 */
#include "core/egui_internal.h"

/* ----- color helpers ----- */

/*
 * al_col - pick the 32-bit ARGB or 16-bit RGB565 representation of a color
 * literal so the same call site compiles for either EGUI_COLOR_DEPTH.
 */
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

/*
 * al_scale_brightness - scale a color's RGB channels by bri/255 (0..255),
 * preserving the alpha channel (32-bit) or the exact bit pattern layout
 * (16-bit). Rounding is +127/255 (round-to-nearest).
 */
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

/* al_darken_half - shrink a color to ~59% brightness (150/255), used for
 * LED rim shading so the outline is a darker tone of the fill. */
static GuiColor al_darken_half(GuiColor c)
{
    return al_scale_brightness(c, 150u);
}

/* ----- angle math ----- */

/*
 * arc_atan2_deg - fast integer atan2 in whole degrees [0, 360).
 *
 * Computes the angle of the 2D vector (dx, dy) in screen space (Y grows
 * downward) without libm. Method:
 *  1. Take |dx|, |dy| and the ratio small/large, which lies in [0, 1].
 *  2. Scale it to fixed point (x32*256) and look up atan(i/32) in
 *     tenths of a degree from the 33-entry k_atan_q10 table,
 *     linearly interpolating between the two adjacent entries.
 *  3. Convert tenths to degrees and fold back to the first quadrant
 *     (q1 in [0, 90]), then add 0/90/180/270 per quadrant.
 * (0, 0) returns 0.
 */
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

    /* small/large in [0,1]; scale to Q8 fixed point for table lookup */
    int32_t small = (ax < ay) ? ax : ay;
    int32_t large = (ax > ay) ? ax : ay;
    int32_t scaled = (small * 32 * 256) / large;
    int32_t idx = scaled >> 8;
    int32_t frac = scaled & 255;
    if (idx >= 32) {
        idx = 32;
        frac = 0;
    }
    /* Linear interpolation between the two adjacent table entries */
    int32_t a0 = (int32_t)k_atan_q10[idx];
    int32_t a1 = (idx < 32) ? (int32_t)k_atan_q10[idx + 1] : a0;
    int32_t tenths = a0 + (((a1 - a0) * frac + 128) >> 8);
    int32_t ang0 = (tenths + 5) / 10;
    int32_t q1 = (ay > ax) ? (90 - ang0) : ang0;

    /* Fold the first-quadrant angle back into all four quadrants */
    int32_t deg = 0;
    if (dx >= 0 && dy >= 0) deg = q1;
    else if (dx < 0 && dy >= 0) deg = 180 - q1;
    else if (dx < 0 && dy < 0) deg = 180 + q1;
    else deg = 360 - q1;
    deg %= 360;
    if (deg < 0) deg += 360;
    return deg;
}

/* ----- slot lifecycle ----- */

/*
 * arc_reset_slot - reset a GuiArcSlot to defaults: value 0 in [0, 100]
 * with step 1, a 135-degree start and a 270-degree clockwise sweep,
 * desktop 8px / embedded 6px ring thickness, value display on.
 */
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

/*
 * led_reset_slot - reset a GuiLedSlot to defaults: green
 * (0xFF22C55E / RGB565 0x262B), fully bright, on, no blinking.
 */
static void led_reset_slot(GuiLedSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->color = al_col(0xFF22C55Eu, 0x262B);
    s->brightness = 255u;
    s->on = true;
    s->blink_ms = 0u;
}

/*
 * find_arc_slot / find_arc_slot_c - locate the arc slot bound to a live
 * TAG_ARC node (mutable / const context); NULL if unbound or pool-miss.
 */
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

/*
 * ensure_arc_slot - find or lazily claim a free slot for the node,
 * resetting it to defaults first. NULL on slot exhaustion or a
 * non-TAG_ARC node.
 */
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

/*
 * find_led_slot / find_led_slot_c - locate the LED slot bound to a live
 * TAG_LED node (mutable / const context); NULL if unbound or pool-miss.
 */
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

/*
 * ensure_led_slot - find or lazily claim a free LED slot, resetting it
 * to defaults first. NULL on slot exhaustion or a non-TAG_LED node.
 */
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

/* ----- arc geometry / value helpers ----- */

/*
 * arc_eff_params - fill the caller's out-params with the effective arc
 * parameters, substituting the same defaults as arc_reset_slot() when the
 * node has no slot yet. Guarantees step > 0 and a positive thickness so
 * callers can divide/scale without re-checking.
 */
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

/*
 * arc_active_sweep - fraction of `sweep_deg` covered by the current
 * value. The value is clamped into [min_v, max_v]; with a positive span
 * the result is (v - min) / span * sweep_deg (rounding to nearest via
 * span/2; the sign of the addend follows the sweep direction so a
 * counter-clockwise arc gets a negative active sweep).
 */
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

/*
 * arc_apply_value - clamp `raw_val` into [min_val, max_val], snap to the
 * value grid (multiples of step from min_val, rounded to the nearest
 * multiple), and commit it. On a real change: the node is invalidated and
 * on_change fires with the stored ctx->user_data.
 */
static void arc_apply_value(GuiCtx *ctx, GuiIdx idx, GuiArcSlot *s, int32_t raw_val)
{
    int16_t min_v = s->min_val;
    int16_t max_v = s->max_val;
    int16_t step = (s->step > 0) ? s->step : 1;
    if (raw_val < min_v) raw_val = min_v;
    if (raw_val > max_v) raw_val = max_v;

    /* Snap to the step grid: round (raw - min) to the nearest multiple of
     * step, add min back, and re-clamp (rounding up can overshoot max). */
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

/*
 * arc_fmt_int - render `val` into `buf` as a decimal string, writing at
 * most cap bytes including the terminator. No heap, no stdio; digits are
 * built backwards in a 12-byte scratch buffer and copied out reversed.
 */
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

/* ----- init / free ----- */

/*
 * egui__arc_led_init - initialize every arc and LED slot in `ctx` to
 * their empty defaults. Called once at context creation.
 */
void egui__arc_led_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        arc_reset_slot(&ctx->arcs[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        led_reset_slot(&ctx->leds[i]);
    }
}

/*
 * egui__arc_led_free - release the arc / LED slot bound to node `idx`
 * when that node is destroyed.
 */
void egui__arc_led_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ARCS; i++) {
        if (ctx->arcs[i].node == idx) arc_reset_slot(&ctx->arcs[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_LEDS; i++) {
        if (ctx->leds[i].node == idx) led_reset_slot(&ctx->leds[i]);
    }
}

/* ----- arc interaction ----- */

/*
 * egui__arc_is_readonly - true when the EGUI_ARC_READONLY flag is set on
 * this arc (or the slot does not exist yet, in which case any value
 * write would be ignored anyway).
 */
bool egui__arc_is_readonly(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    return s && ((s->flags & EGUI_ARC_READONLY) != 0u);
}

/*
 * egui__arc_touch_at - drag handling: map the pointer position to a value.
 *
 * The pointer is converted to an angle with arc_atan2_deg(), then to a
 * relative angle from the arc start going in the sweep direction. A
 * pointer in the "gap" beyond the sweep end snaps to whichever end
 * (start or full sweep) is closer, so dragging across the gap never
 * jumps the value. The relative angle is scaled to the value range with
 * the same rounding as arc_active_sweep() and committed via
 * arc_apply_value(). No-op for read-only arcs or zero sweeps.
 */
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

    /* Relative angle from the arc start, going in the sweep's direction */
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

    /* Pointer past the sweep end (in the gap): snap to the nearer end */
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

/*
 * egui__arc_wheel - mouse-wheel nudge. `dy < 0` (wheel up) increases the
 * value by one step, `dy > 0` decreases it. Returns true when the wheel
 * was consumed (non-readonly arc), false otherwise.
 */
bool egui__arc_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || (s->flags & EGUI_ARC_READONLY) != 0u || dy == 0) return false;
    int16_t step = (s->step > 0) ? s->step : 1;
    int32_t d = (dy < 0) ? (int32_t)step : -(int32_t)step;
    arc_apply_value(ctx, idx, s, (int32_t)s->value + d);
    return true;
}

/*
 * egui__arc_key - keyboard nudges.
 *
 *   LEFT / DOWN   : -1 step
 *   RIGHT / UP    : +1 step
 *   PAGE_DOWN/UP  : -/+ 5 steps
 *   HOME / END    : jump to min_val / max_val
 *
 * All are clamped/stepped through arc_apply_value(). No-op when readonly.
 */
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

/* ----- arc paint ----- */

/*
 * egui__arc_paint - render the arc knob.
 *
 * 1. CSS background (rounded rect) and border.
 * 2. Geometry via egui_arc_geometry() (center, radius, thumb position).
 * 3. Full-sweep grey track, then the active sweep up to the current
 *    value in the text color (or disabled grey when ST_DISABLED).
 * 4. Interactive thumb: a filled circle at the value angle, with a
 *    white inner dot; its color is the blue focus ring when the node
 *    has keyboard focus. Skipped for readonly/disabled arcs.
 * 5. Value or label: the node's text (n->text) if set, otherwise the
 *    formatted value when EGUI_ARC_SHOW_VALUE is on; centered in the
 *    content box.
 */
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

    /* Track = a CSS border color when available, else the neutral grey */
    GuiColor track_c = st->border_w ? st->border_color : al_col(0xFFE2E8F0u, 0xDEFB);
    GuiColor active_c = (n->state & ST_DISABLED) ? al_col(0xFF94A3B8u, 0x9537)
                      : (st->text_color != EGUI_COLOR_WHITE) ? st->text_color
                      : al_col(0xFF2563EBu, 0x231F);

    egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, start_deg, sweep_deg, track_c);
    int16_t sw = arc_active_sweep(min_v, max_v, val, sweep_deg);
    if (sw != 0) {
        egui_draw_arc(buf, stride, tile, clip, cx, cy, rad, thick, start_deg, sw, active_c);
    }

    /* Interactive thumb at the value angle, with an inner white dot */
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

/* ----- LED ----- */

/*
 * egui__led_is_blinking - true when the LED is on AND a blink period is
 * configured (used by the frame loop to mark the node dirty each frame
 * so the blink phase advances visually).
 */
bool egui__led_is_blinking(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s && s->on && s->blink_ms > 0u;
}

/*
 * egui__led_paint - render the status LED.
 *
 * Shape: an ellipse when the content box is clearly non-square (the
 * difference between the short and long side exceeds half the short
 * side), otherwise a circle. The fill is the base color scaled by the
 * brightness factor: full `s->brightness` when lit, 64/255 when off or
 * in the blink low phase (computed from ctx->anim_ms % blink_ms with a
 * minimum half-period of 1 ms). A rim (CSS border color, else a
 * darkened fill) outlines the shape; lit circles of radius >= 5 get a
 * small white specular highlight offset up-left.
 */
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

    /* Square-wave blink: lit during the first half of each period */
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
    /* Clearly non-square: draw a rounded rectangle filling the box */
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

/* ----- egui_arc public API ----- */

/*
 * egui_arc_configure - set the value range. Returns false when the slot
 * cannot be obtained or when max_val <= min_val or step <= 0 (invalid
 * range). `value` is clamped into the range before storing.
 */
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

/*
 * egui_arc_set_value - programmatic value write, clamped/stepped via
 * arc_apply_value(); fires on_change on a real change.
 */
void egui_arc_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s) return;
    arc_apply_value(ctx, idx, s, value);
}

/*
 * egui_arc_get_value - read the current value (0 when the slot is not
 * bound yet).
 */
int16_t egui_arc_get_value(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiArcSlot *s = find_arc_slot_c(ctx, idx);
    return s ? s->value : 0;
}

/*
 * egui_arc_set_angles - set the start angle (degrees, 0 = +X, clockwise)
 * and sweep (positive = clockwise, negative = counter-clockwise),
 * clamped to [-360, 360]. A zero sweep disables the control.
 */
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

/*
 * egui_arc_set_thickness - set the ring thickness in px (0 ignored).
 */
void egui_arc_set_thickness(GuiCtx *ctx, GuiIdx idx, uint8_t thickness)
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s || thickness == 0u) return;
    s->thickness = thickness;
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_arc_set_flags / egui_arc_get_flags - read/write the EGUI_ARC_*
 * flag byte. get_flags returns the EGUI_ARC_SHOW_VALUE default when no
 * slot exists yet.
 */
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

/*
 * egui_arc_set_on_change - install the value-change callback
 * (node, new_value, user); NULL clears it.
 */
void egui_arc_set_on_change(GuiCtx *ctx, GuiIdx idx,
                            void (*on_change)(GuiIdx node, int16_t value, void *user))
{
    GuiArcSlot *s = ensure_arc_slot(ctx, idx);
    if (!s) return;
    s->on_change = on_change;
}

/*
 * egui_arc_geometry - resolved geometry of the arc for this frame:
 * center (cx, cy) of the content box, the usable radius (half the short
 * content side minus half the thickness + 3px margin, >= 6), and the
 * thumb position on the ring at the current value angle. Out-params may
 * be NULL. Returns false for a dead/unlaid-out node or a radius under 6.
 */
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
    /* Reserve room for the ring stroke: half the thickness + 3px margin */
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

/* ----- egui_led public API ----- */

/*
 * egui_led_configure - set the LED base color, on/off state and
 * brightness (0..255) in one call. Returns true when the slot exists.
 */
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

/*
 * egui_led_set_on - turn the LED on/off; no-op when already in that
 * state (skips the repaint).
 */
void egui_led_set_on(GuiCtx *ctx, GuiIdx idx, bool on)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->on == on) return;
    s->on = on;
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_led_is_on - read the on/off state (true when unconfigured).
 */
bool egui_led_is_on(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s ? s->on : true;
}

/*
 * egui_led_set_color - change the LED's base color; no-op when unchanged.
 */
void egui_led_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->color == color) return;
    s->color = color;
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_led_get_color - read the LED's base color (default green when
 * unconfigured).
 */
GuiColor egui_led_get_color(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s ? s->color : al_col(0xFF22C55Eu, 0x262B);
}

/*
 * egui_led_set_brightness - set the brightness factor 0..255; no-op when
 * unchanged.
 */
void egui_led_set_brightness(GuiCtx *ctx, GuiIdx idx, uint8_t brightness)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->brightness == brightness) return;
    s->brightness = brightness;
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_led_get_brightness - read the brightness factor (default 255).
 */
uint8_t egui_led_get_brightness(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiLedSlot *s = find_led_slot_c(ctx, idx);
    return s ? s->brightness : 255u;
}

/*
 * egui_led_set_blink - set the blink period in ms (0 = steady). The
 * frame loop uses egui__led_is_blinking() to keep the node dirty while
 * blinking. No-op when the period is unchanged.
 */
void egui_led_set_blink(GuiCtx *ctx, GuiIdx idx, uint16_t period_ms)
{
    GuiLedSlot *s = ensure_led_slot(ctx, idx);
    if (!s || s->blink_ms == period_ms) return;
    s->blink_ms = period_ms;
    egui_invalidate_node(ctx, idx);
}
