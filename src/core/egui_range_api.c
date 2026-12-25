/*
 * egui_range_api.c - slider/spinbox/range, select, and image public APIs.
 */
#include "core/egui_internal.h"

/* ------------------------- range / slider helpers ------------------------- */
/**
 * Determine which part of a SPINBOX is hit by a screen x coordinate:
 * -1 = left (decrement) button, 0 = value field, 1 = right
 * (increment) button.  The button width is clamped to [20, 32] px
 * and at most one-third of the inner width.
 *
 * @param ctx  Context.
 * @param idx  SPINBOX node.
 * @param x    Screen x.
 * @return     -1, 0, or 1.
 */
int8_t egui__spinbox_hit_part(const GuiCtx *ctx, GuiIdx idx, int16_t x)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SPINBOX) return 0;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t bw_pad = (int16_t)st.border_w;
    int16_t x1 = (int16_t)(n->x + bw_pad);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - bw_pad);
    int16_t iw = (int16_t)(x2 - x1 + 1);
    int16_t ih = (int16_t)(n->h - bw_pad * 2);
    int16_t btn_w = ih;
    if (btn_w < 20) btn_w = 20;
    if (btn_w > 32) btn_w = 32;
    if (btn_w > iw / 3) btn_w = (int16_t)(iw / 3);
    if (btn_w <= 0) return 0;
    if (x >= x1 && x < x1 + btn_w) return -1;
    if (x <= x2 && x > x2 - btn_w) return 1;
    return 0;
}

GuiRangeSlot *egui__find_range_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (GuiRangeSlot *)0;
}

static const GuiRangeSlot *find_range_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) return &ctx->ranges[i];
    }
    return (const GuiRangeSlot *)0;
}

GuiRangeSlot *egui__ensure_range_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiRangeSlot *s = egui__find_range_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx)) return (GuiRangeSlot *)0;
    uint8_t tag = ctx->nodes[idx].tag;
    if (tag != TAG_PROGRESS && tag != TAG_SLIDER && tag != TAG_SPINBOX) return (GuiRangeSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == EGUI_NULL_IDX) {
            ctx->ranges[i].node = idx;
            ctx->ranges[i].min_val = 0;
            ctx->ranges[i].max_val = 100;
            ctx->ranges[i].value = 0;
            ctx->ranges[i].step = 1;
            ctx->ranges[i].high_value = 100;
            ctx->ranges[i].dual = 0u;
            ctx->ranges[i].active_thumb = 0u;
            ctx->ranges[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
            ctx->ranges[i].on_range_change = (void (*)(GuiIdx, int16_t, int16_t, void *))0;
            return &ctx->ranges[i];
        }
    }
    return (GuiRangeSlot *)0;
}

GuiSelectSlot *egui__find_select_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiSelectSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (GuiSelectSlot *)0;
}

const GuiSelectSlot *egui__find_select_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiSelectSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) return &ctx->selects[i];
    }
    return (const GuiSelectSlot *)0;
}

/**
 * Clamp @p v to the [s->min_val, s->max_val] range.
 * @param s  The range slot (read-only).
 * @param v  Value to clamp.
 * @return   Clamped value as int16_t.
 */
static int16_t clamp_range_val(const GuiRangeSlot *s, int32_t v)
{
    if (v < s->min_val) v = s->min_val;
    if (v > s->max_val) v = s->max_val;
    return (int16_t)v;
}

/**
 * Set the slider value to @p v (clamped), enforcing dual-thumb
 * constraints (low <= high).  Fires on_change (single) or
 * on_range_change (dual) when the value actually changes.
 *
 * @param ctx  Context.
 * @param idx  SLIDER node.
 * @param s    The range slot (mutable).
 * @param v    New value.
 * Side effects: invalidates node; fires the appropriate callback.
 */
void egui__slider_apply_value(GuiCtx *ctx, GuiIdx idx, GuiRangeSlot *s, int32_t v)
{
    int16_t nv = clamp_range_val(s, v);
    if (s->dual) {
        if (s->active_thumb == 0u) {
            if (nv > s->high_value) nv = s->high_value;
            if (nv == s->value) return;
            s->value = nv;
        } else {
            if (nv < s->value) nv = s->value;
            if (nv == s->high_value) return;
            s->high_value = nv;
        }
        egui_invalidate_node(ctx, idx);
        if (s->on_range_change) s->on_range_change(idx, s->value, s->high_value, ctx->user_data);
        return;
    }
    if (nv == s->value) return;
    s->value = nv;
    egui_invalidate_node(ctx, idx);
    if (s->on_change) s->on_change(idx, nv, ctx->user_data);
}

/**
 * Map a screen x coordinate to a slider value.  For dual-mode
 * sliders, @p pick_thumb selects which thumb to move (the one
 * closest to x).  The value is stepped to the nearest multiple of
 * s->step when step > 1.
 *
 * @param ctx        Context.
 * @param idx        SLIDER node.
 * @param x          Screen x coordinate.
 * @param pick_thumb true when starting a drag (pick closest thumb);
 *                   false when continuing a drag (use active_thumb).
 */
void egui__slider_update_from_x(GuiCtx *ctx, GuiIdx idx, int16_t x, bool pick_thumb)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return;
    GuiRangeSlot *s = egui__ensure_range_slot(ctx, idx);
    if (!s || s->max_val <= s->min_val) return;

    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad_x + st.border_w);
    int16_t tr = 8;
    int16_t tx1 = (int16_t)(n->x + inset + tr);
    int16_t tx2 = (int16_t)(n->x + n->w - 1 - inset - tr);
    if (tx2 <= tx1) {
        tx1 = (int16_t)(n->x + inset);
        tx2 = (int16_t)(n->x + n->w - 1 - inset);
    }
    int32_t span = (int32_t)tx2 - tx1;
    if (span <= 0) return;

    int32_t rng = (int32_t)s->max_val - s->min_val;
    if (s->dual && pick_thumb) {
        int32_t lo_x = (int32_t)tx1 + span * ((int32_t)s->value - s->min_val) / rng;
        int32_t hi_x = (int32_t)tx1 + span * ((int32_t)s->high_value - s->min_val) / rng;
        int32_t dlo = (x >= lo_x) ? (x - lo_x) : (lo_x - x);
        int32_t dhi = (x >= hi_x) ? (x - hi_x) : (hi_x - x);
        if (dlo < dhi)
            s->active_thumb = 0u;
        else if (dhi < dlo)
            s->active_thumb = 1u;
        else
            s->active_thumb = (x >= hi_x) ? 1u : 0u;
    }

    int32_t rel = (int32_t)x - tx1;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    int32_t raw = s->min_val + (rng * rel + span / 2) / span;
    if (s->step > 1) {
        int32_t off = raw - s->min_val;
        off = ((off + s->step / 2) / s->step) * s->step;
        raw = s->min_val + off;
    }
    egui__slider_apply_value(ctx, idx, s, raw);
}

/* ------------------------- range / slider / select / image setters ------------------------- */
/**
 * Configure a single-value range widget (SLIDER, SPINBOX, or
 * PROGRESS).  Resets dual-mode state.  Values are clamped to
 * [min_val, max_val]; step is clamped to >= 1.
 *
 * @param ctx     Context.
 * @param idx     Range widget node.
 * @param min_val Minimum value.
 * @param max_val Maximum value (clamped to >= min_val).
 * @param value   Initial value (clamped to [min_val, max_val]).
 * @param step    Step size (clamped to >= 1).
 * @return         true on success.
 */
bool egui_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val, int16_t value,
                    int16_t step)
{
    GuiRangeSlot *s = egui__ensure_range_slot(ctx, idx);
    if (!s) return false;
    if (max_val < min_val) max_val = min_val;
    if (step < 1) step = 1;
    s->min_val = min_val;
    s->max_val = max_val;
    s->step = step;
    s->dual = 0u;
    s->active_thumb = 0u;
    s->value = clamp_range_val(s, value);
    s->high_value = s->max_val;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Set the value of a single-value range widget, clamped to range.
 *
 * @param ctx    Context.
 * @param idx    Range widget node.
 * @param value  New value.
 * Side effects: invalidates the node if the value changed.
 */
void egui_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value)
{
    GuiRangeSlot *s = egui__ensure_range_slot(ctx, idx);
    if (!s) return;
    int16_t nv = clamp_range_val(s, value);
    if (s->dual && nv > s->high_value) nv = s->high_value;
    if (nv != s->value) {
        s->value = nv;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current value of a range widget, or 0 if not found.
 */
int16_t egui_get_value(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRangeSlot *s = find_range_slot_c(ctx, idx);
    return s ? s->value : 0;
}

/**
 * Set the value-change callback on a range widget.
 *
 * @param ctx       Context.
 * @param idx       Range widget node.
 * @param on_change Callback, or NULL.
 */
void egui_set_on_value_change(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, int16_t value, void *user))
{
    GuiRangeSlot *s = egui__ensure_range_slot(ctx, idx);
    if (s) s->on_change = on_change;
}

/**
 * Enable dual-thumb mode on a SLIDER.  The two thumbs represent
 * the low and high ends of a range; the constraint low <= high is
 * enforced.  @p low and @p high are clamped to the widget's
 * configured [min_val, max_val].
 *
 * @param ctx   Context.
 * @param idx   SLIDER node.
 * @param low   Initial low value.
 * @param high  Initial high value.
 * @return      true on success.
 */
bool egui_slider_set_dual(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return false;
    GuiRangeSlot *s = egui__ensure_range_slot(ctx, idx);
    if (!s) return false;
    int16_t lo = clamp_range_val(s, low);
    int16_t hi = clamp_range_val(s, high);
    if (lo > hi) {
        int16_t t = lo;
        lo = hi;
        hi = t;
    }
    s->dual = 1u;
    s->value = lo;
    s->high_value = hi;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * @return true if the slider is in dual-thumb mode.
 */
bool egui_slider_is_dual(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRangeSlot *s = find_range_slot_c(ctx, idx);
    return s && s->dual != 0u;
}

/**
 * Update both thumb values of a dual-mode slider.  Values are
 * clamped and the constraint low <= high is enforced.
 *
 * @param ctx   Context.
 * @param idx   SLIDER node.
 * @param low   New low value.
 * @param high  New high value.
 * Side effects: invalidates the node if values changed.
 */
void egui_slider_set_values(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high)
{
    GuiRangeSlot *s = egui__find_range_slot(ctx, idx);
    if (!s || !s->dual) return;
    int16_t lo = clamp_range_val(s, low);
    int16_t hi = clamp_range_val(s, high);
    if (lo > hi) {
        int16_t t = lo;
        lo = hi;
        hi = t;
    }
    if (s->value != lo || s->high_value != hi) {
        s->value = lo;
        s->high_value = hi;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Get the two thumb values of a slider.  For single-value sliders
 * both out_low and out_high are set to the same value.
 *
 * @param ctx      Context.
 * @param idx      SLIDER node.
 * @param out_low  Output: low value.
 * @param out_high Output: high value.
 * @return          true on success.
 */
bool egui_slider_get_values(const GuiCtx *ctx, GuiIdx idx, int16_t *out_low, int16_t *out_high)
{
    const GuiRangeSlot *s = find_range_slot_c(ctx, idx);
    if (!s) return false;
    if (out_low) *out_low = s->value;
    if (out_high) *out_high = s->dual ? s->high_value : s->value;
    return true;
}

/**
 * Set the dual-value change callback on a SLIDER.  Fired whenever
 * either thumb moves.
 *
 * @param ctx       Context.
 * @param idx       SLIDER node.
 * @param on_change Callback (node, low, high, user_data).
 */
void egui_slider_set_on_range_change(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_change)(GuiIdx node, int16_t low, int16_t high,
                                                       void *user))
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SLIDER) return;
    GuiRangeSlot *s = egui__ensure_range_slot(ctx, idx);
    if (s) s->on_range_change = on_change;
}

/**
 * Configure the options array for a SELECT widget.  The options
 * array must outlive the node.  @p selected is the initial index
 * (clamped to [0, count-1]).
 *
 * @param ctx       Context.
 * @param idx       SELECT node.
 * @param options   Array of option strings (NUL-terminated).
 * @param count     Number of options.
 * @param selected  Initial selected index.
 * @return          true on success.
 */
bool egui_select_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options, uint16_t count,
                             uint16_t selected)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SELECT) return false;
    GuiSelectSlot *s = egui__find_select_slot(ctx, idx);
    if (!s) {
        for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
            if (ctx->selects[i].node == EGUI_NULL_IDX) {
                s = &ctx->selects[i];
                s->node = idx;
                s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (!s) return false;
    bool was_open = (ctx->open_select == idx);
    GuiRect old_pr = {0, 0, -1, -1};
    int16_t old_ih = 0;
    bool had_old_pr = was_open && egui_select_popup_rect(ctx, idx, &old_pr, &old_ih);
    if (had_old_pr) egui_invalidate(ctx, old_pr);
    s->options = options;
    s->count = options ? count : 0u;
    s->selected = (s->count > 0u && selected < s->count) ? selected : 0u;
    if (was_open) {
        if (s->count == 0u) {
            ctx->open_select = EGUI_NULL_IDX;
            ctx->select_hover_item = -1;
            ctx->select_scroll = 0u;
        } else {
            if (ctx->select_scroll >= s->count) ctx->select_scroll = 0u;
            if (ctx->select_hover_item >= (int16_t)s->count) ctx->select_hover_item = -1;
            GuiRect new_pr;
            int16_t new_ih = 0;
            if (egui_select_popup_rect(ctx, idx, &new_pr, &new_ih)) egui_invalidate(ctx, new_pr);
        }
    }
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * @return the currently selected index, or 0 if not found.
 */
uint16_t egui_select_get_index(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiSelectSlot *s = egui__find_select_slot_c(ctx, idx);
    return s ? s->selected : 0;
}

/**
 * Set the selected index of a SELECT widget (clamped to range).
 *
 * @param ctx    Context.
 * @param idx    SELECT node.
 * @param index  New index.
 * Side effects: invalidates the node if the index changed.
 */
void egui_select_set_index(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiSelectSlot *s = egui__find_select_slot(ctx, idx);
    if (!s || s->count == 0) return;
    if (index >= s->count) index = (uint16_t)(s->count - 1);
    if (s->selected != index) {
        s->selected = index;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Set the change callback on a SELECT widget.
 *
 * @param ctx       Context.
 * @param idx       SELECT node.
 * @param on_change Callback (node, index, user_data).
 */
void egui_select_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SELECT) return;
    GuiSelectSlot *s = egui__find_select_slot(ctx, idx);
    if (!s) {
        for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
            if (ctx->selects[i].node == EGUI_NULL_IDX) {
                s = &ctx->selects[i];
                s->node = idx;
                s->options = (const char *const *)0;
                s->count = 0;
                s->selected = 0;
                break;
            }
        }
    }
    if (s) s->on_change = on_change;
}

/**
 * Bind an image to an IMAGE node.  The image data must outlive
 * the node.
 *
 * @param ctx  Context.
 * @param idx  IMAGE node.
 * @param img  Pointer to the image description.
 * @return     true on success.
 */
bool egui_image_set(GuiCtx *ctx, GuiIdx idx, const GuiImage *img)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_IMAGE) return false;
    GuiImageSlot *slot = (GuiImageSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        if (ctx->images[i].node == idx) {
            slot = &ctx->images[i];
            break;
        }
        if (!slot && ctx->images[i].node == EGUI_NULL_IDX) slot = &ctx->images[i];
    }
    if (!slot) return false;
    slot->node = idx;
    slot->img = img;
    ctx->relayout = true;
    egui_invalidate_node(ctx, idx);
    return true;
}

const GuiImage *egui_image_get(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return (const GuiImage *)0;
    for (uint16_t i = 0; i < EGUI_MAX_IMAGES; i++) {
        if (ctx->images[i].node == idx) return ctx->images[i].img;
    }
    return (const GuiImage *)0;
}
