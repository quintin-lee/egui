/*
 * egui_roller.c - touch/wheel scrollable picker wheel widget (TAG_ROLLER).
 */
#include "egui_internal.h"

#define EGUI_ROLLER_ANIM_TAG 0x3201u

static GuiColor roller_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static GuiColor roller_blend(GuiColor fg, GuiColor bg, uint8_t alpha)
{
    uint32_t a = alpha;
    uint32_t ia = 255u - a;
#if EGUI_COLOR_DEPTH == 32
    uint32_t fr = (fg >> 16) & 0xFFu;
    uint32_t fg_c = (fg >> 8) & 0xFFu;
    uint32_t fb = fg & 0xFFu;
    uint32_t br = (bg >> 16) & 0xFFu;
    uint32_t bg_c = (bg >> 8) & 0xFFu;
    uint32_t bb = bg & 0xFFu;
    uint32_t r = (fr * a + br * ia + 127u) / 255u;
    uint32_t g = (fg_c * a + bg_c * ia + 127u) / 255u;
    uint32_t b = (fb * a + bb * ia + 127u) / 255u;
    return (GuiColor)(0xFF000000u | (r << 16) | (g << 8) | b);
#else
    uint32_t fr = (fg >> 11) & 0x1Fu;
    uint32_t fg_c = (fg >> 5) & 0x3Fu;
    uint32_t fb = fg & 0x1Fu;
    uint32_t br = (bg >> 11) & 0x1Fu;
    uint32_t bg_c = (bg >> 5) & 0x3Fu;
    uint32_t bb = bg & 0x1Fu;
    uint32_t r = (fr * a + br * ia + 127u) / 255u;
    uint32_t g = (fg_c * a + bg_c * ia + 127u) / 255u;
    uint32_t b = (fb * a + bb * ia + 127u) / 255u;
    return (GuiColor)((r << 11) | (g << 5) | b);
#endif
}

static void roller_reset_slot(GuiRollerSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->options = (const char *const *)0;
    s->count = 0u;
    s->selected = 0u;
    s->visible_rows = EGUI_DESKTOP ? 5u : 3u;
    s->flags = 0u;
    s->drag_offset = 0;
    s->drag_start_y = 0;
    s->drag_start_off = 0;
    s->dragging = false;
    s->drag_moved = false;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

static GuiRollerSlot *find_roller_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) {
        return (GuiRollerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == idx) return &ctx->rollers[i];
    }
    return (GuiRollerSlot *)0;
}

static const GuiRollerSlot *find_roller_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) {
        return (const GuiRollerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == idx) return &ctx->rollers[i];
    }
    return (const GuiRollerSlot *)0;
}

static GuiRollerSlot *ensure_roller_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) {
        return (GuiRollerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == EGUI_NULL_IDX) {
            s = &ctx->rollers[i];
            roller_reset_slot(s);
            s->node = idx;
            return s;
        }
    }
    return (GuiRollerSlot *)0;
}

static uint8_t roller_vis_rows(const GuiRollerSlot *s)
{
    uint8_t vr = s ? s->visible_rows : (EGUI_DESKTOP ? 5u : 3u);
    if (vr < 3u) vr = 3u;
    if (vr > 9u) vr = 9u;
    if ((vr & 1u) == 0u) vr++;
    return vr;
}

static bool roller_geom(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_inner,
                        int16_t *out_rh, int16_t *out_cy, uint8_t *out_vr)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    uint8_t vr = roller_vis_rows(s);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t bw = st.border_w ? (int16_t)st.border_w : 1;
    int16_t inset = (int16_t)(st.pad + bw);
    int16_t x1 = (int16_t)(n->x + inset);
    int16_t y1 = (int16_t)(n->y + inset);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t y2 = (int16_t)(n->y + n->h - 1 - inset);
    if (x2 < x1 || y2 < y1) return false;

    int16_t inner_h = (int16_t)(y2 - y1 + 1);
    int16_t rh = (int16_t)(inner_h / (int16_t)vr);
    if (rh < 12) rh = 12;
    int16_t cy = (int16_t)((y1 + y2 + 1) / 2);

    if (out_inner) *out_inner = (GuiRect){ x1, y1, x2, y2 };
    if (out_rh) *out_rh = rh;
    if (out_cy) *out_cy = cy;
    if (out_vr) *out_vr = vr;
    return true;
}

static uint16_t roller_wrap_index(int32_t raw, uint16_t count, bool infinite)
{
    if (count == 0u) return 0u;
    if (infinite) {
        int32_t m = raw % (int32_t)count;
        if (m < 0) m += (int32_t)count;
        return (uint16_t)m;
    }
    if (raw < 0) return 0u;
    if (raw >= (int32_t)count) return (uint16_t)(count - 1u);
    return (uint16_t)raw;
}

static void roller_anim_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    (void)user;
    GuiRollerSlot *s = find_roller_slot(ctx, node);
    if (!s) return;
    s->drag_offset = value;
    egui_invalidate_node(ctx, node);
}

static void roller_step(GuiCtx *ctx, GuiIdx idx, GuiRollerSlot *s, int32_t delta)
{
    if (!s || s->count == 0u) return;
    uint16_t old_sel = s->selected;
    uint16_t nxt = roller_wrap_index((int32_t)s->selected + delta, s->count,
                                     (s->flags & EGUI_ROLLER_INFINITE) != 0u);
    s->drag_offset = 0;
    if (nxt != old_sel) {
        s->selected = nxt;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, s->selected, ctx->user_data);
    } else {
        egui_invalidate_node(ctx, idx);
    }
}

void egui__roller_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        roller_reset_slot(&ctx->rollers[i]);
    }
}

void egui__roller_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == idx) {
            roller_reset_slot(&ctx->rollers[i]);
        }
    }
}

void egui__roller_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                         int32_t *out_w, int32_t *out_h)
{
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    uint8_t vr = roller_vis_rows(s);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t def_rh = EGUI_DESKTOP ? 26 : 20;
    int16_t rh = (int16_t)(lh + 8);
    if (rh < def_rh) rh = def_rh;

    int32_t max_tw = EGUI_DESKTOP ? 96 : 68;
    if (s && s->options) {
        for (uint16_t i = 0u; i < s->count; i++) {
            if (!s->options[i]) continue;
            int16_t tw = 0, th = 0;
            egui_measure_text(ctx, s->options[i], st->font_size, &tw, &th);
            int32_t padded = (int32_t)tw + (EGUI_DESKTOP ? 24 : 16);
            if (padded > max_tw) max_tw = padded;
        }
    }
    *out_w = max_tw;
    *out_h = (int32_t)vr * (int32_t)rh;
}

void egui__roller_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)x;
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    egui_anim_stop(ctx, idx, EGUI_ROLLER_ANIM_TAG);
    s->drag_start_y = y;
    s->drag_start_off = s->drag_offset;
    s->dragging = true;
    s->drag_moved = false;
}

void egui__roller_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)x;
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || !s->dragging || s->count == 0u) return;

    int32_t dy = (int32_t)y - (int32_t)s->drag_start_y;
    if (dy >= 4 || dy <= -4) s->drag_moved = true;
    if (!s->drag_moved) return;

    int16_t rh = 0;
    if (!roller_geom(ctx, idx, (GuiRect *)0, &rh, (int16_t *)0, (uint8_t *)0) || rh <= 0) return;

    int32_t off = s->drag_start_off + dy;
    if ((s->flags & EGUI_ROLLER_INFINITE) == 0u) {
        int32_t max_down = (int32_t)s->selected * rh + rh / 3;
        int32_t max_up = -((int32_t)(s->count - 1u - s->selected) * rh + rh / 3);
        if (off > max_down) off = max_down;
        if (off < max_up) off = max_up;
    }
    if (s->drag_offset != off) {
        s->drag_offset = off;
        egui_invalidate_node(ctx, idx);
    }
}

void egui__roller_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside)
{
    (void)x;
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s) return;
    bool was_moved = s->drag_moved;
    s->dragging = false;
    s->drag_moved = false;

    if (s->count == 0u) {
        s->drag_offset = 0;
        egui_invalidate_node(ctx, idx);
        return;
    }

    int16_t rh = 0, cy = 0;
    if (!roller_geom(ctx, idx, (GuiRect *)0, &rh, &cy, (uint8_t *)0) || rh <= 0) {
        s->drag_offset = 0;
        return;
    }

    if (!was_moved) {
        if (inside) {
            int32_t rel_y = (int32_t)y - (int32_t)cy;
            int32_t half = (int32_t)rh / 2;
            int32_t step = 0;
            if (rel_y > half) {
                step = (rel_y + half) / rh;
            } else if (rel_y < -half) {
                step = -((-rel_y + half) / rh);
            }
            if (step != 0) {
                roller_step(ctx, idx, s, step);
                return;
            }
        }
        s->drag_offset = 0;
        egui_invalidate_node(ctx, idx);
        return;
    }

    int32_t off = s->drag_offset;
    int32_t steps = (off >= 0) ? -((off + rh / 2) / rh) : ((-off + rh / 2) / rh);
    uint16_t old_sel = s->selected;
    bool inf = (s->flags & EGUI_ROLLER_INFINITE) != 0u;
    uint16_t new_sel = roller_wrap_index((int32_t)old_sel + steps, s->count, inf);
    int32_t applied = inf ? steps : ((int32_t)new_sel - (int32_t)old_sel);
    int32_t residual = off + applied * (int32_t)rh;

    s->selected = new_sel;
    if (residual != 0) {
        if (!egui_anim_start(ctx, idx, EGUI_ROLLER_ANIM_TAG, residual, 0, 120u,
                             EGUI_EASE_OUT_QUAD, roller_anim_step, (GuiAnimDoneFn)0)) {
            s->drag_offset = 0;
        } else {
            s->drag_offset = residual;
        }
    } else {
        s->drag_offset = 0;
    }
    egui_invalidate_node(ctx, idx);
    if (new_sel != old_sel && s->on_change) {
        s->on_change(idx, s->selected, ctx->user_data);
    }
}

bool egui__roller_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || s->count == 0u || dy == 0) return false;
    roller_step(ctx, idx, s, (dy > 0) ? 1 : -1);
    return true;
}

void egui__roller_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || s->count == 0u) return;
    int32_t vr = (int32_t)roller_vis_rows(s);

    switch (key) {
    case EGUI_KEY_UP:
    case EGUI_KEY_LEFT:
        roller_step(ctx, idx, s, -1);
        break;
    case EGUI_KEY_DOWN:
    case EGUI_KEY_RIGHT:
        roller_step(ctx, idx, s, 1);
        break;
    case EGUI_KEY_PAGE_UP:
        roller_step(ctx, idx, s, -vr);
        break;
    case EGUI_KEY_PAGE_DOWN:
        roller_step(ctx, idx, s, vr);
        break;
    case EGUI_KEY_HOME:
        egui_roller_set_selected(ctx, idx, 0u);
        break;
    case EGUI_KEY_END:
        egui_roller_set_selected(ctx, idx, (uint16_t)(s->count - 1u));
        break;
    default:
        break;
    }
}

void egui__roller_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip,
                        const GuiNode *n, const CssComputed *st)
{
    GuiColor bg = st->has_bg ? st->bg_color : roller_col(0xFFFFFFFFu, 0xFFFF);
    GuiColor bd = st->border_w ? st->border_color : roller_col(0xFFCBD5E1u, 0xBDF7);
    if (n->state & ST_FOCUSED) bd = roller_col(0xFF2563EBu, 0x231F);

    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad,
                           st->border_w ? st->border_w : 1u, bd);

    GuiRect inner;
    int16_t rh = 0, cy = 0;
    uint8_t vr = 0u;
    if (!roller_geom(ctx, idx, &inner, &rh, &cy, &vr)) return;

    GuiRect body_clip;
    if (!egui__rect_intersect(inner, *clip, &body_clip)) return;

    GuiColor sel_band = roller_col(0xFFEFF6FFu, 0xE71F);
    GuiColor sel_line = roller_col(0xFF2563EBu, 0x231F);
    GuiRect band = { inner.x1, (int16_t)(cy - rh / 2), inner.x2, (int16_t)(cy - rh / 2 + rh - 1) };
    GuiRect band_draw;
    if (egui__rect_intersect(band, body_clip, &band_draw)) {
        egui_draw_rect(buf, stride, tile, &body_clip, band_draw, sel_band);
        egui_draw_line(buf, stride, tile, &body_clip, band.x1, band.y1, band.x2, band.y1, 1u, sel_line);
        egui_draw_line(buf, stride, tile, &body_clip, band.x1, band.y2, band.x2, band.y2, 1u, sel_line);
    }

    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    if (!s || !s->options || s->count == 0u) return;

    bool inf = (s->flags & EGUI_ROLLER_INFINITE) != 0u;
    int32_t base_shift = 0;
    int32_t sub_off = s->drag_offset;
    if (sub_off >= rh || sub_off <= -rh) {
        base_shift = -(sub_off / rh);
        sub_off %= rh;
    }

    int32_t half_rows = (int32_t)(vr / 2u) + 1;
    GuiColor fg_base = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : roller_col(0xFF0F172Au, 0x0841);
    GuiColor fg_dim = roller_blend(fg_base, bg, 110u);
    uint8_t fs = st->font_size ? st->font_size : 0u;

    for (int32_t k = -half_rows; k <= half_rows; k++) {
        int32_t raw_i = (int32_t)s->selected + base_shift + k;
        uint16_t opt_i = 0u;
        if (inf) {
            opt_i = roller_wrap_index(raw_i, s->count, true);
        } else {
            if (raw_i < 0 || raw_i >= (int32_t)s->count) continue;
            opt_i = (uint16_t)raw_i;
        }
        const char *label = s->options[opt_i];
        if (!label || !label[0]) continue;

        int32_t row_cy = (int32_t)cy + k * (int32_t)rh + sub_off;
        GuiRect rr = { inner.x1, (int16_t)(row_cy - rh / 2), inner.x2,
                       (int16_t)(row_cy - rh / 2 + rh - 1) };
        if (rr.y2 < body_clip.y1 || rr.y1 > body_clip.y2) continue;

        int32_t dist = row_cy - (int32_t)cy;
        if (dist < 0) dist = -dist;
        GuiColor col = (dist <= rh / 3) ? fg_base : fg_dim;
        egui_paint_str_in_rect(ctx, buf, stride, tile, &body_clip, rr,
                               label, fs, col, TEXT_ALIGN_CENTER);
    }
}

bool egui_roller_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                             uint16_t count, uint16_t selected)
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return false;
    s->options = options;
    s->count = count;
    s->selected = (count > 0u && selected < count) ? selected : 0u;
    s->drag_offset = 0;
    s->dragging = false;
    s->drag_moved = false;
    egui_anim_stop(ctx, idx, EGUI_ROLLER_ANIM_TAG);
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_roller_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || s->count == 0u) return;
    if (index >= s->count) index = (uint16_t)(s->count - 1u);
    egui_anim_stop(ctx, idx, EGUI_ROLLER_ANIM_TAG);
    s->drag_offset = 0;
    if (s->selected == index) {
        egui_invalidate_node(ctx, idx);
        return;
    }
    s->selected = index;
    egui_invalidate_node(ctx, idx);
    if (s->on_change) s->on_change(idx, s->selected, ctx->user_data);
}

uint16_t egui_roller_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    return s ? s->selected : 0u;
}

void egui_roller_set_visible_rows(GuiCtx *ctx, GuiIdx idx, uint8_t rows)
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    if (rows < 3u) rows = 3u;
    if (rows > 9u) rows = 9u;
    if ((rows & 1u) == 0u) rows++;
    s->visible_rows = rows;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

void egui_roller_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_roller_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

void egui_roller_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    s->on_change = on_change;
}

bool egui_roller_row_rect(const GuiCtx *ctx, GuiIdx idx, int8_t rel_row, GuiRect *out_rect)
{
    if (!out_rect) return false;
    GuiRect inner;
    int16_t rh = 0, cy = 0;
    if (!roller_geom(ctx, idx, &inner, &rh, &cy, (uint8_t *)0)) return false;

    int32_t row_cy = (int32_t)cy + (int32_t)rel_row * (int32_t)rh;
    int32_t y1 = row_cy - (int32_t)rh / 2;
    int32_t y2 = y1 + (int32_t)rh - 1;
    if (y2 < inner.y1 || y1 > inner.y2) return false;
    if (y1 < inner.y1) y1 = inner.y1;
    if (y2 > inner.y2) y2 = inner.y2;

    out_rect->x1 = inner.x1;
    out_rect->y1 = (int16_t)y1;
    out_rect->x2 = inner.x2;
    out_rect->y2 = (int16_t)y2;
    return true;
}
