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

uint8_t egui_toast_count(const GuiCtx *ctx)
{
    return ctx ? ctx->toast_count : 0u;
}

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
    return start_val + (int32_t)((delta * (int64_t)e) / 4096);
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
    a->node = node;
    a->ease = (uint8_t)ease;
    a->active = 1u;
    a->tag = tag;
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
        if (!t->visible || t->remaining_ms == 0u) continue;
        if (t->elapsed_ms < 160u || t->remaining_ms <= 240u || dt_ms >= t->remaining_ms) {
            anim_toast = true;
        }
        if (dt_ms >= t->remaining_ms) any_expired = true;
    }
    if (anim_toast) toast_invalidate_all(ctx);
    uint8_t out_n = 0u;
    for (uint8_t ti = 0u; ti < ctx->toast_count; ti++) {
        GuiToastState t = ctx->toasts[ti];
        if (t.visible && t.remaining_ms > 0u) {
            uint32_t el = (uint32_t)t.elapsed_ms + dt_ms;
            if (el > 65535u) t.elapsed_ms = 65535u;
            else t.elapsed_ms = (uint16_t)el;
            if (dt_ms >= t.remaining_ms) {
                t.visible = false;
                t.remaining_ms = 0u;
                continue;
            }
            t.remaining_ms -= dt_ms;
        }
        if (t.visible) ctx->toasts[out_n++] = t;
    }
    for (uint8_t ti = out_n; ti < (uint8_t)EGUI_TOAST_MAX; ti++) {
        ctx->toasts[ti].visible = false;
        ctx->toasts[ti].remaining_ms = 0u;
    }
    ctx->toast_count = out_n;
    if (anim_toast || any_expired) toast_invalidate_all(ctx);
    bool pending_tip = false;
    if (ctx->hovered_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->hovered_node)) {
        const char *tip = egui_get_tooltip(ctx, ctx->hovered_node);
        if (tip && tip[0] && ctx->tooltip_node != ctx->hovered_node) {
            uint32_t acc = (uint32_t)ctx->tooltip_hover_ms + dt_ms;
            if (acc >= EGUI_TOOLTIP_DELAY_MS) {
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
        if (sn->w <= 0 || sn->h <= 0 || egui__ancestor_hidden(ctx, i)) continue;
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

    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        GuiAnimSlot *a = &ctx->anims[i];
        if (!a->active) continue;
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
            if (on_step) on_step(ctx, anode, val, ctx->user_data);
            if (finished && on_done && (anode == EGUI_NULL_IDX || egui__node_alive(ctx, anode))) {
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
    bool has_toast = false;
    for (uint8_t ti = 0u; ti < ctx->toast_count; ti++) {
        if (ctx->toasts[ti].visible && ctx->toasts[ti].remaining_ms > 0u) {
            has_toast = true;
            break;
        }
    }
    return has_toast || pending_tip || has_spinner || has_anim;
}

