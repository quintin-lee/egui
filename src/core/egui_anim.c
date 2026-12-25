/*
 * egui_anim.c - tooltips, toasts, easing animations, and tick loop.
 */
#include "core/egui_internal.h"

/**
 * Clear the currently displayed tooltip and mark its old rect dirty.
 * Safe to call when no tooltip is active.
 *
 * @param ctx  Context.
 * Side effects: ctx->tooltip_node reset; old tooltip rect invalidated.
 */
void egui__hide_active_tooltip(GuiCtx *ctx)
{
    if (ctx->tooltip_node != EGUI_NULL_IDX) {
        GuiRect tr;
        if (egui_tooltip_rect(ctx, &tr)) egui_invalidate(ctx, tr);
        ctx->tooltip_node = EGUI_NULL_IDX;
    }
    ctx->tooltip_hover_ms = 0;
}
/* ------------------------- tooltip & toast ------------------------- */
/**
 * Set or clear the tooltip text for a node.  Passing NULL or an
 * empty string clears the tooltip.  If the tooltip is currently
 * displayed, its old rect is invalidated.
 *
 * @param ctx   Context.
 * @param idx   Node to attach the tooltip to.
 * @param text  Tooltip string, or NULL to clear.
 * @return      true on success.
 */
bool egui_set_tooltip(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    GuiTooltipSlot *slot = (GuiTooltipSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TOOLTIPS; i++) {
        if (ctx->tooltips[i].node == idx) {
            slot = &ctx->tooltips[i];
            break;
        }
        if (!slot && ctx->tooltips[i].node == EGUI_NULL_IDX) slot = &ctx->tooltips[i];
    }
    if (!slot) return false;
    if (!text || !text[0]) {
        if (ctx->tooltip_node == idx) egui__hide_active_tooltip(ctx);
        slot->node = EGUI_NULL_IDX;
        slot->text = (const char *)0;
        return true;
    }
    slot->node = idx;
    slot->text = text;
    if (ctx->tooltip_node == idx) {
        GuiRect tr;
        if (egui_tooltip_rect(ctx, &tr)) egui_invalidate(ctx, tr);
    }
    return true;
}

/**
 * Retrieve the tooltip text bound to node `idx`, or NULL if none is registered.
 * @param ctx  Context.
 * @param idx  Live node index.
 * @return     Tooltip string pointer owned by caller, or NULL.
 */
const char *egui_get_tooltip(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return (const char *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TOOLTIPS; i++) {
        if (ctx->tooltips[i].node == idx) return ctx->tooltips[i].text;
    }
    return (const char *)0;
}

/**
 * Compute the screen-space rect of the currently displayed
 * tooltip.  The tooltip is positioned just below the anchor node
 * (or above if there is not enough room), clamped to the screen
 * with a 4-px margin.  Text is wrapped at 240 px max width
 * (or screen_w - 24 if the screen is narrower).
 *
 * @param ctx      Context.
 * @param out_rect Output: tooltip rect.
 * @return         true if a valid rect was computed.
 */
bool egui_tooltip_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    if (!ctx || !out_rect || !egui__node_alive(ctx, ctx->tooltip_node)) return false;
    const char *txt = egui_get_tooltip(ctx, ctx->tooltip_node);
    if (!txt || !txt[0]) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw <= 16 || sh <= 16) return false;

    int16_t max_text_w = (sw - 24 < 240) ? (int16_t)(sw - 24) : 240;
    if (max_text_w < 60) max_text_w = 60;
    int16_t tw = 0, th = 0;
    egui_measure_text_wrapped(ctx, txt, 12, max_text_w, &tw, &th);
    int16_t w = (int16_t)(tw + 16);
    int16_t h = (int16_t)(th + 10);

    const GuiNode *anchor = &ctx->nodes[ctx->tooltip_node];
    int16_t x = anchor->x;
    int16_t y = (int16_t)(anchor->y + anchor->h + 6);
    if (y + h > sh - 4 && anchor->y - 6 - h >= 4) {
        y = (int16_t)(anchor->y - 6 - h);
    }
    if (x + w > sw - 4) x = (int16_t)(sw - 4 - w);
    if (x < 4) x = 4;
    if (y + h > sh - 4) y = (int16_t)(sh - 4 - h);
    if (y < 4) y = 4;
    *out_rect = (GuiRect) { x, y, (int16_t)(x + w - 1), (int16_t)(y + h - 1) };
    return true;
}

/**
 * Show a toast notification with a message and kind (INFO,
 * SUCCESS, WARNING, ERROR).  The message is copied into the
 * context's toast buffer (truncated to fit).  If a toast is
 * already visible, its old rect is invalidated.
 *
 * @param ctx         Context.
 * @param msg         Message string (NUL-terminated).
 * @param kind        Toast kind.
 * @param duration_ms How long the toast stays visible (ms).
 * Side effects: invalidates old and new toast rects.
 */
static void toast_invalidate_all(GuiCtx *ctx)
{
    uint8_t n = egui_toast_count(ctx);
    for (uint8_t i = 0u; i < n; i++) {
        GuiRect r;
        if (egui_toast_rect_at(ctx, i, &r)) egui_invalidate(ctx, r);
    }
}

/**
 * Compute desired pixel dimensions `(out_w, out_h)` for a toast banner using wrapped 13px text.
 * @param ctx           Context for text measurement.
 * @param t             Toast slot to measure.
 * @param sw, sh        Current screen dimensions.
 * @param out_w, out_h  Computed toast width/height clamped inside the viewport.
 */
static void toast_measure_box(const GuiCtx *ctx, const GuiToastState *t,
                              int16_t sw, int16_t sh, int16_t *out_w, int16_t *out_h)
{
    int16_t max_tw = (sw - 48 < 320) ? (int16_t)(sw - 48) : 320;
    if (max_tw < 80) max_tw = 80;
    int16_t tw = 0, th = 0;
    egui_measure_text_wrapped(ctx, t->text, 13, max_tw, &tw, &th);
    int16_t w = (int16_t)(tw + 32);
    int16_t h = (int16_t)(th + 16);
    if (w > sw - 16) w = (int16_t)(sw - 16);
    if (h > sh - 16) h = (int16_t)(sh - 16);
    *out_w = w;
    *out_h = h;
}

/**
 * Push a transient toast notification onto the bottom-center toast stack, or clear all
 * active toasts when `msg` is NULL or empty. Shifts older toasts up when `EGUI_TOAST_MAX`
 * is reached and invalidates affected screen regions.
 * @param ctx          Context.
 * @param msg          Toast message string (copied into slot buffer), or NULL/"" to dismiss all.
 * @param kind         Severity style (`EGUI_TOAST_INFO`, `EGUI_TOAST_SUCCESS`, `EGUI_TOAST_WARN`,
 *                     `EGUI_TOAST_ERROR`).
 * @param duration_ms  Display lifetime in milliseconds (`0` = sticky until dismissed).
 */
void egui_toast_show(GuiCtx *ctx, const char *msg, GuiToastKind kind, uint32_t duration_ms)
{
    if (!ctx) return;
    toast_invalidate_all(ctx);
    if (!msg || !msg[0]) {
        ctx->toast_count = 0u;
        for (uint8_t ti = 0u; ti < (uint8_t)EGUI_TOAST_MAX; ti++) {
            ctx->toasts[ti].visible = false;
            ctx->toasts[ti].remaining_ms = 0u;
            ctx->toasts[ti].text[0] = '\0';
        }
        return;
    }
    if (ctx->toast_count >= (uint8_t)EGUI_TOAST_MAX) {
        for (uint8_t ti = 1u; ti < (uint8_t)EGUI_TOAST_MAX; ti++) {
            ctx->toasts[ti - 1u] = ctx->toasts[ti];
        }
        ctx->toast_count = (uint8_t)EGUI_TOAST_MAX;
    } else {
        ctx->toast_count = (uint8_t)(ctx->toast_count + 1u);
    }
    GuiToastState *t = &ctx->toasts[ctx->toast_count - 1u];
    uint16_t i = 0;
    while (i < sizeof(t->text) - 1u && msg[i]) {
        t->text[i] = msg[i];
        i++;
    }
    t->text[i] = '\0';
    t->kind = (uint8_t)kind;
    t->remaining_ms = duration_ms;
    t->elapsed_ms = 0u;
    t->total_ms = (uint16_t)(duration_ms > 65535u ? 65535u : duration_ms);
    t->visible = true;
    toast_invalidate_all(ctx);
}

/**
 * Dismiss all current toasts, invalidating their rects.
 */
void egui_toast_hide(GuiCtx *ctx)
{
    if (!ctx || ctx->toast_count == 0u) return;
    toast_invalidate_all(ctx);
    ctx->toast_count = 0u;
    for (uint8_t ti = 0u; ti < (uint8_t)EGUI_TOAST_MAX; ti++) {
        ctx->toasts[ti].visible = false;
        ctx->toasts[ti].remaining_ms = 0u;
    }
}

/**
 * @return true if at least one toast is currently displayed.
 */
bool egui_toast_is_visible(const GuiCtx *ctx)
{
    return ctx && ctx->toast_count > 0u &&
           ctx->toasts[ctx->toast_count - 1u].visible &&
           ctx->toasts[ctx->toast_count - 1u].text[0] != '\0';
}

/**
 * Return the number of active toast notifications currently stacked on screen.
 * @param ctx  Context.
 * @return     Active toast count (`0..EGUI_TOAST_MAX`).
 */
uint8_t egui_toast_count(const GuiCtx *ctx)
{
    return ctx ? ctx->toast_count : 0u;
}

/**
 * Compute the screen-space bounding rect for stacked toast `index` (oldest = 0, newest = count-1),
 * including the 160ms entrance slide-up offset on the newest entry.
 * @param ctx       Context.
 * @param index     Toast slot index `< ctx->toast_count`.
 * @param out_rect  Output toast rectangle.
 * @return          true if valid and visible on screen; false otherwise.
 */
bool egui_toast_rect_at(const GuiCtx *ctx, uint8_t index, GuiRect *out_rect)
{
    if (!ctx || !out_rect || index >= ctx->toast_count) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw <= 20 || sh <= 20) return false;

    int32_t cur_bottom = (int32_t)sh - 16;
    for (int16_t ti = (int16_t)ctx->toast_count - 1; ti >= (int16_t)index; ti--) {
        const GuiToastState *t = &ctx->toasts[ti];
        if (!t->visible || t->text[0] == '\0') return false;
        int16_t w = 0, h = 0;
        toast_measure_box(ctx, t, sw, sh, &w, &h);
        int32_t y1 = cur_bottom - h;
        if (ti == (int16_t)ctx->toast_count - 1 && t->elapsed_ms < 160u) {
            int32_t slide = 12 * (160 - (int32_t)t->elapsed_ms) / 160;
            y1 += slide;
        }
        if ((uint8_t)ti == index) {
            int32_t x = ((int32_t)sw - w) / 2;
            if (x < 4) x = 4;
            if (y1 < 4) y1 = 4;
            int32_t x2 = x + w - 1;
            int32_t y2 = y1 + h - 1;
            if (x2 >= sw - 4) x2 = (int32_t)sw - 5;
            if (y2 >= sh - 4) y2 = (int32_t)sh - 5;
            if (x > x2 || y1 > y2) return false;
            *out_rect = (GuiRect) { (int16_t)x, (int16_t)y1, (int16_t)x2, (int16_t)y2 };
            return true;
        }
        cur_bottom = y1 - 8;
    }
    return false;
}

/**
 * Compute the bounding rect of the most recently pushed toast notification.
 * @param ctx       Context.
 * @param out_rect  Output rect.
 * @return          true if at least one visible toast exists and fits on screen.
 */
bool egui_toast_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    if (!ctx || ctx->toast_count == 0u) return false;
    return egui_toast_rect_at(ctx, (uint8_t)(ctx->toast_count - 1u), out_rect);
}


/* ------------------------- animation ------------------------- */
/**
 * Evaluate an easing curve.  All intermediate values are computed
 * in fixed-point (12-bit fractional) to avoid floating-point on
 * MCU targets.
 *
 * @param ease        Easing function.
 * @param start_val  Start value.
 * @param end_val    End value.
 * @param elapsed_ms Elapsed time.
 * @param duration_ms Total duration (0 = instant).
 * @return            Interpolated value.
 */
int32_t egui_ease_eval(GuiEase ease, int32_t start_val, int32_t end_val,
                       uint32_t elapsed_ms, uint32_t duration_ms)
{
    if (duration_ms == 0u || elapsed_ms >= duration_ms) return end_val;
    if (elapsed_ms == 0u) return start_val;
    uint32_t t = (uint32_t)(((uint64_t)elapsed_ms * 4096u) / duration_ms);
    uint32_t e = t;
    if (ease == EGUI_EASE_OUT_QUAD) {
        uint32_t inv = 4096u - t;
        e = 4096u - ((inv * inv) >> 12);
    } else if (ease == EGUI_EASE_IN_OUT_QUAD) {
        if (t < 2048u) {
            e = (2u * t * t) >> 12;
        } else {
            uint32_t u = 4096u - t;
            e = 4096u - ((2u * u * u) >> 12);
        }
    }
    int64_t delta = (int64_t)end_val - (int64_t)start_val;
    return (int32_t)((int64_t)start_val + (delta * (int64_t)e) / 4096);
}

/**
 * Reset a GuiAnimSlot to its idle state (node = NULL, not active).
 *
 * @param a  The animation slot (mutable).
 */
static void clear_anim_slot(GuiAnimSlot *a)
{
    a->node = EGUI_NULL_IDX;
    a->ease = (uint8_t)EGUI_EASE_LINEAR;
    a->active = 0u;
    a->tag = 0u;
    a->gen = 0u;
    a->start_val = 0;
    a->end_val = 0;
    a->elapsed_ms = 0u;
    a->duration_ms = 0u;
    a->on_step = (GuiAnimStepFn)0;
    a->on_done = (GuiAnimDoneFn)0;
}

/**
 * Start (or restart) an animation on a node.  If an animation with
 * the same (node, tag) is already running it is reused; otherwise
 * a free slot is allocated.  A zero-duration animation fires
 * on_step and on_done immediately without storing a slot.
 *
 * @param ctx          Context.
 * @param node         Node to animate (EGUI_NULL_IDX = no node).
 * @param tag          User-defined tag (for dedup).
 * @param start_val    Start value.
 * @param end_val      End value.
 * @param duration_ms  Duration in ms (0 = instant).
 * @param ease         Easing curve.
 * @param on_step      Called every tick with the interpolated value.
 * @param on_done      Called once when the animation finishes.
 * @return              true on success, false if the pool is full.
 */
bool egui_anim_start(GuiCtx *ctx, GuiIdx node, uint16_t tag,
                     int32_t start_val, int32_t end_val, uint32_t duration_ms,
                     GuiEase ease, GuiAnimStepFn on_step, GuiAnimDoneFn on_done)
{
    if (!ctx) return false;
    if (node != EGUI_NULL_IDX && !egui__node_alive(ctx, node)) return false;
    int32_t match = -1;
    int32_t empty = -1;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node && ctx->anims[i].tag == tag) {
            match = (int32_t)i;
            break;
        }
        if (!ctx->anims[i].active && empty < 0) empty = (int32_t)i;
    }
    if (duration_ms == 0u) {
        if (match >= 0) clear_anim_slot(&ctx->anims[match]);
        if (on_step) on_step(ctx, node, end_val, ctx->user_data);
        if (on_done && (node == EGUI_NULL_IDX || egui__node_alive(ctx, node))) {
            on_done(ctx, node, ctx->user_data);
        }
        return true;
    }
    int32_t slot = (match >= 0) ? match : empty;
    if (slot < 0) return false;
    GuiAnimSlot *a = &ctx->anims[slot];
    uint16_t gen = (uint16_t)(ctx->anim_gen + 1u);
    if (gen == 0u) gen = 1u;
    ctx->anim_gen = gen;
    a->node = node;
    a->ease = (uint8_t)ease;
    a->active = 1u;
    a->tag = tag;
    a->gen = gen;
    a->start_val = start_val;
    a->end_val = end_val;
    a->elapsed_ms = 0u;
    a->duration_ms = duration_ms;
    a->on_step = on_step;
    a->on_done = on_done;
    return true;
}

/**
 * Stop a specific animation (node, tag).  The slot is cleared.
 *
 * @param ctx   Context.
 * @param node  Node.
 * @param tag   Tag.
 */
void egui_anim_stop(GuiCtx *ctx, GuiIdx node, uint16_t tag)
{
    if (!ctx) return;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node && ctx->anims[i].tag == tag) {
            clear_anim_slot(&ctx->anims[i]);
        }
    }
}

/**
 * Stop all animations on a node.
 *
 * @param ctx   Context.
 * @param node  Node.
 */
void egui_anim_stop_node(GuiCtx *ctx, GuiIdx node)
{
    if (!ctx) return;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node) {
            clear_anim_slot(&ctx->anims[i]);
        }
    }
}

/**
 * @return true if an animation with the given (node, tag) is active.
 */
bool egui_anim_is_running(const GuiCtx *ctx, GuiIdx node, uint16_t tag)
{
    if (!ctx) return false;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].node == node && ctx->anims[i].tag == tag) {
            return true;
        }
    }
    return false;
}


#if EGUI_DESKTOP
/**
 * [Desktop only] Mark node `idx`'s overlay scrollbar as recently interacted with, resetting
 * its auto-hide opacity to 255 and invalidating both the old and new scrollbar owners.
 * @param ctx  Context.
 * @param idx  Scrolled container node index.
 */
void egui__scrollbar_poke(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX || !egui__node_alive(ctx, idx)) return;
    if (ctx->sb_active_node != EGUI_NULL_IDX && ctx->sb_active_node != idx &&
        egui__node_alive(ctx, ctx->sb_active_node)) {
        egui_invalidate_node(ctx, ctx->sb_active_node);
    }
    ctx->sb_active_node = idx;
    ctx->sb_last_ms = ctx->sb_clock_ms;
    ctx->sb_alpha = 255u;
    egui_invalidate_node(ctx, idx);
}
#endif

/* ------------------------- tick loop ------------------------- */
/**
 * Advance all time-based state in the context by @p dt_ms.  This
 * is called once per frame by the render loop.  It handles:
 *   - toast countdown and auto-hide
 *   - tooltip hover delay (shows the tooltip after
 *     EGUI_TOOLTIP_DELAY_MS of continuous hover)
 *   - spinner / blinking-LED invalidation
 *   - animation advancement (easing, on_step, on_done)
 *
 * @param ctx    Context.
 * @param dt_ms  Frame delta in milliseconds.
 * @return       true if the context has pending visual work
 *               (toast, tooltip, spinner, or animation still active).
 * Side effects: invalidates nodes; fires animation callbacks.
 */
bool egui_tick(GuiCtx *ctx, uint32_t dt_ms)
{
    if (!ctx) return false;
    if (dt_ms > 0u) {
        if (dt_ms > (uint32_t)EGUI_DBLCLICK_MS ||
            ctx->click_age_ms > (uint32_t)EGUI_DBLCLICK_MS - dt_ms) {
            ctx->click_age_ms = (uint32_t)EGUI_DBLCLICK_MS + 1u;
        } else {
            ctx->click_age_ms += dt_ms;
        }
    }
    bool any_expired = false;
    bool anim_toast = false;
    for (uint8_t ti = 0u; ti < ctx->toast_count; ti++) {
        GuiToastState *t = &ctx->toasts[ti];
        if (!t->visible) continue;
        if (t->remaining_ms == 0u) {
            if (t->elapsed_ms < 160u) anim_toast = true;
            continue;
        }
        if (t->elapsed_ms < 160u || t->remaining_ms <= 240u || dt_ms >= t->remaining_ms) {
            anim_toast = true;
        }
        if (dt_ms >= t->remaining_ms) any_expired = true;
    }
    if (anim_toast) toast_invalidate_all(ctx);
    uint8_t out_n = 0u;
    for (uint8_t ti = 0u; ti < ctx->toast_count; ti++) {
        GuiToastState t = ctx->toasts[ti];
        if (t.visible) {
            if (t.remaining_ms > 0u) {
                uint64_t el = (uint64_t)t.elapsed_ms + (uint64_t)dt_ms;
                t.elapsed_ms = (el > 65535ull) ? 65535u : (uint16_t)el;
                if (dt_ms >= t.remaining_ms) {
                    t.visible = false;
                    t.remaining_ms = 0u;
                    continue;
                }
                t.remaining_ms -= dt_ms;
            } else if (t.elapsed_ms < 160u) {
                uint64_t el = (uint64_t)t.elapsed_ms + (uint64_t)dt_ms;
                t.elapsed_ms = (el > 160ull) ? 160u : (uint16_t)el;
            }
            ctx->toasts[out_n++] = t;
        }
    }
    for (uint8_t ti = out_n; ti < (uint8_t)EGUI_TOAST_MAX; ti++) {
        ctx->toasts[ti].visible = false;
        ctx->toasts[ti].remaining_ms = 0u;
    }
    ctx->toast_count = out_n;
    if (anim_toast || any_expired) toast_invalidate_all(ctx);
    bool pending_tip = false;
    if (ctx->tooltip_node != EGUI_NULL_IDX &&
        (!egui__node_alive(ctx, ctx->tooltip_node) ||
         egui__ancestor_hidden_in_overlay(ctx, ctx->tooltip_node))) {
        egui__hide_active_tooltip(ctx);
    }
    if (ctx->hovered_node != EGUI_NULL_IDX &&
        (!egui__node_alive(ctx, ctx->hovered_node) ||
         egui__ancestor_hidden_in_overlay(ctx, ctx->hovered_node))) {
        egui__clear_hover(ctx);
    }
    if (ctx->hovered_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->hovered_node)) {
        const char *tip = egui_get_tooltip(ctx, ctx->hovered_node);
        if (tip && tip[0] && ctx->tooltip_node != ctx->hovered_node) {
            uint64_t acc = (uint64_t)ctx->tooltip_hover_ms + (uint64_t)dt_ms;
            if (acc >= (uint64_t)EGUI_TOOLTIP_DELAY_MS) {
                ctx->tooltip_hover_ms = (uint16_t)EGUI_TOOLTIP_DELAY_MS;
                ctx->tooltip_node = ctx->hovered_node;
                GuiRect tr;
                if (egui_tooltip_rect(ctx, &tr)) egui_invalidate(ctx, tr);
            } else {
                ctx->tooltip_hover_ms = (uint16_t)acc;
                pending_tip = true;
            }
        }
    }
    bool has_spinner = false;
    bool modal_open = egui_modal_is_open(ctx);
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!egui__node_alive(ctx, i)) continue;
        uint8_t t = ctx->nodes[i].tag;
#if EGUI_USE_ARC_LED
        if (t != TAG_SPINNER && !(t == TAG_LED && egui__led_is_blinking(ctx, i))) continue;
#else
        if (t != TAG_SPINNER) continue;
#endif
        const GuiNode *sn = &ctx->nodes[i];
        if (sn->w <= 0 || sn->h <= 0 || egui__ancestor_hidden_in_overlay(ctx, i)) continue;
        GuiIdx ov_anc = egui__node_overlay_ancestor(ctx, i);
        if (ov_anc != EGUI_NULL_IDX) {
            bool ov_active = egui__modal_contains(ctx, ov_anc)
#if EGUI_USE_POPOVER_DRAWER
                             || (egui_popover_is_open(ctx) && ctx->popover.node == ov_anc) ||
                             (egui_drawer_is_open(ctx) && ctx->drawer.node == ov_anc)
#endif
                             ;
            if (!ov_active) continue;
        } else if (modal_open) {
            continue;
        }
        has_spinner = true;
        if (dt_ms > 0u) egui_invalidate_node(ctx, i);
    }
    if (has_spinner && dt_ms > 0u) ctx->anim_ms += dt_ms;

    uint16_t snap_gen[EGUI_MAX_ANIMS];
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        snap_gen[i] = ctx->anims[i].active ? ctx->anims[i].gen : 0u;
    }
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (snap_gen[i] == 0u) continue;
        GuiAnimSlot *a = &ctx->anims[i];
        if (!a->active || a->gen != snap_gen[i]) continue;
        if (a->node != EGUI_NULL_IDX && !egui__node_alive(ctx, a->node)) {
            clear_anim_slot(a);
            continue;
        }
        if (dt_ms > 0u) {
            uint32_t rem = a->duration_ms - a->elapsed_ms;
            if (dt_ms >= rem) a->elapsed_ms = a->duration_ms;
            else a->elapsed_ms += dt_ms;
            int32_t val = egui_ease_eval((GuiEase)a->ease, a->start_val, a->end_val,
                                         a->elapsed_ms, a->duration_ms);
            bool finished = (a->elapsed_ms >= a->duration_ms);
            GuiIdx anode = a->node;
            GuiAnimStepFn on_step = a->on_step;
            GuiAnimDoneFn on_done = a->on_done;
            if (finished) clear_anim_slot(a);
            bool anode_removed = false;
            if (on_step) {
                GuiIdx prev_tick_node = ctx->anim_tick_node;
                bool prev_tick_removed = ctx->anim_tick_node_removed;
                ctx->anim_tick_node = anode;
                ctx->anim_tick_node_removed = false;
                on_step(ctx, anode, val, ctx->user_data);
                anode_removed = ctx->anim_tick_node_removed;
                ctx->anim_tick_node = prev_tick_node;
                ctx->anim_tick_node_removed = prev_tick_removed;
            }
            if (finished && on_done && !anode_removed &&
                (anode == EGUI_NULL_IDX || egui__node_alive(ctx, anode))) {
                on_done(ctx, anode, ctx->user_data);
            }
        }
    }
    bool has_anim = false;
    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active) {
            has_anim = true;
            break;
        }
    }
#if EGUI_DESKTOP
    ctx->sb_clock_ms += dt_ms;
    if (ctx->sb_active_node != EGUI_NULL_IDX) {
        if (!egui__node_alive(ctx, ctx->sb_active_node)) {
            ctx->sb_active_node = EGUI_NULL_IDX;
            ctx->sb_alpha = 0u;
        } else if (ctx->sb_hover_node == ctx->sb_active_node ||
                   ctx->sb_drag_node == ctx->sb_active_node) {
            ctx->sb_last_ms = ctx->sb_clock_ms;
            if (ctx->sb_alpha != 255u) {
                ctx->sb_alpha = 255u;
                egui_invalidate_node(ctx, ctx->sb_active_node);
            }
        } else {
            uint32_t age = ctx->sb_clock_ms - ctx->sb_last_ms;
            uint8_t new_a = 0u;
            if (age < 900u) {
                new_a = 255u;
            } else if (age < 1200u) {
                new_a = (uint8_t)(((1200u - age) * 255u) / 300u);
            }
            if (new_a != ctx->sb_alpha) {
                ctx->sb_alpha = new_a;
                egui_invalidate_node(ctx, ctx->sb_active_node);
            }
            if (new_a == 0u) {
                ctx->sb_active_node = EGUI_NULL_IDX;
            }
        }
    }
#endif
#if EGUI_USE_TRANSITIONS
    bool has_trans = false;
#endif
    bool has_toast = false;
    for (uint8_t ti = 0u; ti < ctx->toast_count; ti++) {
        if (ctx->toasts[ti].visible &&
            (ctx->toasts[ti].remaining_ms > 0u || ctx->toasts[ti].elapsed_ms < 160u)) {
            has_toast = true;
            break;
        }
    }
#if EGUI_DESKTOP
    bool has_sb = (ctx->sb_active_node != EGUI_NULL_IDX);
#else
    bool has_sb = false;
#endif
#if EGUI_USE_TRANSITIONS
    has_trans = egui__transition_tick(ctx, dt_ms);
    return has_toast || pending_tip || has_spinner || has_anim || has_sb || has_trans;
#else
    return has_toast || pending_tip || has_spinner || has_anim || has_sb;
#endif
}

#if EGUI_USE_TRANSITIONS
/** Reset a single CSS transition slot to unused (`EGUI_NULL_IDX`). */
static void clear_trans_slot(GuiTransitionSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->mask = 0u;
    s->from_opinv = 0u;
    s->from_bg = 0u;
    s->from_fg = 0u;
    s->from_border = 0u;
    s->elapsed_ms = 0u;
    s->duration_ms = 0u;
}

/** Recompute `ctx->trans_active_count` so fast paths can skip style interpolation when 0. */
static void refresh_trans_count(GuiCtx *ctx)
{
    uint8_t cnt = 0u;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        if (ctx->transitions[i].node != EGUI_NULL_IDX) cnt++;
    }
    ctx->trans_active_count = cnt;
}

/** Initialize all CSS transition slots in `ctx` during context setup. */
void egui__transition_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        clear_trans_slot(&ctx->transitions[i]);
    }
    ctx->trans_active_count = 0u;
}

/** Cancel and release any active CSS transition owned by `idx` (e.g. on node removal). */
void egui__transition_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX) return;
    bool changed = false;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        if (ctx->transitions[i].node == idx) {
            clear_trans_slot(&ctx->transitions[i]);
            changed = true;
        }
    }
    if (changed) refresh_trans_count(ctx);
}

/** Public wrapper stopping any running CSS transition on node `idx`. */
void egui_transition_stop_node(GuiCtx *ctx, GuiIdx idx)
{
    egui__transition_free(ctx, idx);
}

/**
 * Return true if node `idx` currently has an in-flight CSS property transition.
 * @param ctx  Context.
 * @param idx  Target node index.
 * @return     true if an active transition slot tracks `idx`.
 */
bool egui_transition_is_running(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        if (ctx->transitions[i].node == idx) return true;
    }
    return false;
}

/**
 * Capture node `idx`'s current resolved style (including any in-progress transition blend)
 * right before mutating its `class_mask` or `state` bits so interruptions stay smooth.
 * @param ctx   Context.
 * @param idx   Target node index.
 * @param snap  Output snapshot populated before class/state mutation.
 */
void egui__transition_begin(const GuiCtx *ctx, GuiIdx idx, EguiTransSnap *snap)
{
    if (!snap) return;
    snap->valid = false;
    if (!ctx || !ctx->sheet || !egui__node_alive(ctx, idx)) return;
    egui_resolve_style(ctx, &ctx->nodes[idx], &snap->before);
    snap->valid = true;
}

#define EGUI_TRANS_INTERNAL_BORDER 0x08u

/**
 * Re-resolve node `idx`'s target style after a class/state change and start or retarget a
 * transition slot if any property masked by `transition_mask` changed.
 * @param ctx   Context.
 * @param idx   Target node index.
 * @param snap  Pre-mutation style snapshot captured by `egui__transition_begin`.
 */
void egui__transition_commit(GuiCtx *ctx, GuiIdx idx, const EguiTransSnap *snap)
{
    if (!ctx || !snap || !snap->valid || !egui__node_alive(ctx, idx)) return;
    CssComputed after;
    egui__resolve_style_raw(ctx, &ctx->nodes[idx], &after);

    uint8_t mask = after.transition_mask ? after.transition_mask : snap->before.transition_mask;
    uint8_t cs = after.transition_cs ? after.transition_cs : snap->before.transition_cs;
    if (mask == 0u || cs == 0u) return;

    uint8_t active_mask = 0u;
    if (mask & EGUI_TRANS_BG) {
        if (snap->before.has_bg && after.has_bg &&
            snap->before.bg_color != after.bg_color) {
            active_mask |= (uint8_t)EGUI_TRANS_BG;
        }
        if (snap->before.border_w > 0u && after.border_w > 0u &&
            snap->before.border_color != after.border_color) {
            active_mask |= (uint8_t)EGUI_TRANS_INTERNAL_BORDER;
        }
    }
    if ((mask & EGUI_TRANS_COLOR) && snap->before.text_color != after.text_color) {
        active_mask |= (uint8_t)EGUI_TRANS_COLOR;
    }
    if ((mask & EGUI_TRANS_OPACITY) && snap->before.opacity_inv != after.opacity_inv) {
        active_mask |= (uint8_t)EGUI_TRANS_OPACITY;
    }
    if (active_mask == 0u) {
        egui__transition_free(ctx, idx);
        return;
    }

    GuiTransitionSlot *slot = (GuiTransitionSlot *)0;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        if (ctx->transitions[i].node == idx) {
            slot = &ctx->transitions[i];
            break;
        }
        if (!slot && ctx->transitions[i].node == EGUI_NULL_IDX) {
            slot = &ctx->transitions[i];
        }
    }
    if (!slot) return;

    slot->node = idx;
    slot->mask = active_mask;
    slot->from_opinv = snap->before.opacity_inv;
    slot->from_bg = snap->before.bg_color;
    slot->from_fg = snap->before.text_color;
    slot->from_border = snap->before.border_color;
    slot->elapsed_ms = 0u;
    slot->duration_ms = (uint16_t)cs * 10u;
    refresh_trans_count(ctx);
    egui_invalidate_node(ctx, idx);
}

/**
 * Interpolate `out` between the stored `from_*` values and newly resolved target values using
 * quadratic ease-out when `n` has an active transition slot.
 * @param ctx  Context owning `transitions[]`.
 * @param n    Node inside `ctx->nodes[]`.
 * @param out  Resolved `CssComputed` struct updated in-place.
 */
void egui__transition_apply(const GuiCtx *ctx, const GuiNode *n, CssComputed *out)
{
    if (!ctx || !n || !out || ctx->trans_active_count == 0u) return;
    if (n < ctx->nodes || n >= &ctx->nodes[ctx->node_count]) return;
    GuiIdx idx = (GuiIdx)(n - ctx->nodes);
    const GuiTransitionSlot *slot = (const GuiTransitionSlot *)0;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        if (ctx->transitions[i].node == idx) {
            slot = &ctx->transitions[i];
            break;
        }
    }
    if (!slot || slot->duration_ms == 0u) return;

    int32_t t = egui_ease_eval(EGUI_EASE_OUT_QUAD, 0, 255, slot->elapsed_ms, slot->duration_ms);
    if (t < 0) t = 0;
    if (t > 255) t = 255;
    uint8_t mix = (uint8_t)t;

    if ((slot->mask & EGUI_TRANS_BG) && out->has_bg) {
        out->bg_color = egui__color_lerp(slot->from_bg, out->bg_color, mix);
    }
    if ((slot->mask & EGUI_TRANS_INTERNAL_BORDER) && out->border_w > 0u) {
        out->border_color = egui__color_lerp(slot->from_border, out->border_color, mix);
    }
    if (slot->mask & EGUI_TRANS_COLOR) {
        out->text_color = egui__color_lerp(slot->from_fg, out->text_color, mix);
    }
    if (slot->mask & EGUI_TRANS_OPACITY) {
        int32_t op = egui_ease_eval(EGUI_EASE_OUT_QUAD, (int32_t)slot->from_opinv,
                                    (int32_t)out->opacity_inv,
                                    slot->elapsed_ms, slot->duration_ms);
        out->opacity_inv = (uint8_t)(op < 0 ? 0 : (op > 255 ? 255 : op));
    }
}

/**
 * Advance all active CSS transitions by `dt_ms`, invalidating animated nodes and releasing
 * finished slots.
 * @param ctx    Context.
 * @param dt_ms  Elapsed frame time in milliseconds.
 * @return       true if one or more transitions remain active after this step.
 */
bool egui__transition_tick(GuiCtx *ctx, uint32_t dt_ms)
{
    if (!ctx || ctx->trans_active_count == 0u) return false;
    bool changed = false;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_TRANSITIONS; i++) {
        GuiTransitionSlot *s = &ctx->transitions[i];
        if (s->node == EGUI_NULL_IDX) continue;
        if (!egui__node_alive(ctx, s->node)) {
            clear_trans_slot(s);
            changed = true;
            continue;
        }
        if (dt_ms > 0u) {
            uint64_t el = (uint64_t)s->elapsed_ms + (uint64_t)dt_ms;
            s->elapsed_ms = (el >= (uint64_t)s->duration_ms) ? s->duration_ms : (uint16_t)el;
            egui_invalidate_node(ctx, s->node);
            if (s->elapsed_ms >= s->duration_ms) {
                clear_trans_slot(s);
                changed = true;
            }
        }
    }
    if (changed) refresh_trans_count(ctx);
    return ctx->trans_active_count > 0u;
}
#endif

