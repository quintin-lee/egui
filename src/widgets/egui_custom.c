/*
 * egui_custom.c - Zero-malloc TAG_CUSTOM widget registry and dispatch hooks.
 *
 * Applications register a `GuiCustomWidgetOps` vtable via `egui_custom_register()`
 * and bind instances with `egui_add_custom_node()` or `egui_custom_bind()`. Slots are
 * statically allocated in `ctx->custom_slots[]` (`EGUI_MAX_CUSTOM_NODES`) and preserve
 * type registrations across `egui_clear()`.
 */
#include "core/egui_internal.h"

#if EGUI_USE_CUSTOM_WIDGETS

/** Find mutable custom widget slot bound to `idx`, or NULL. */
static GuiCustomSlot *find_custom_slot_mut(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX) return (GuiCustomSlot *)0;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
        if (ctx->custom_slots[i].node == idx) return &ctx->custom_slots[i];
    }
    return (GuiCustomSlot *)0;
}

/** Find read-only custom widget slot bound to `idx`, or NULL. */
static const GuiCustomSlot *find_custom_slot(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX) return (const GuiCustomSlot *)0;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
        if (ctx->custom_slots[i].node == idx) return &ctx->custom_slots[i];
    }
    return (const GuiCustomSlot *)0;
}

/** Resolve the `GuiCustomWidgetOps` vtable registered for `slot->type_id`, or NULL. */
static const GuiCustomWidgetOps *slot_ops(const GuiCtx *ctx, const GuiCustomSlot *slot)
{
    if (!ctx || !slot) return (const GuiCustomWidgetOps *)0;
    if (slot->type_id >= ctx->custom_type_count) return (const GuiCustomWidgetOps *)0;
    return ctx->custom_types[slot->type_id];
}

/** Reset custom widget type registry and all node slots during `egui_init`. */
void egui__custom_init(GuiCtx *ctx)
{
    if (!ctx) return;
    ctx->custom_type_count = 0u;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_TYPES; i++) {
        ctx->custom_types[i] = (const GuiCustomWidgetOps *)0;
    }
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
        ctx->custom_slots[i].node = EGUI_NULL_IDX;
        ctx->custom_slots[i].type_id = (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
        ctx->custom_slots[i].reserved = 0u;
        ctx->custom_slots[i].widget_user = (void *)0;
    }
}

/**
 * Release the custom slot for destroyed node `idx` and queue its `ops->on_destroy` callback
 * into `def` so user destructors execute safely outside tree unlink loops.
 */
void egui__custom_free(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    if (!slot) return;
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    void *wuser = slot->widget_user;

    /* Clear slot before deferring on_destroy so re-entrant callers see a free slot. */
    slot->node = EGUI_NULL_IDX;
    slot->type_id = (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
    slot->reserved = 0u;
    slot->widget_user = (void *)0;

    if (def && ops && ops->on_destroy &&
        def->custom_destroy_count < (uint16_t)EGUI_MAX_CUSTOM_NODES) {
        def->custom_destroy[def->custom_destroy_count++] = (EguiCustomDeferred) {
            .node = idx,
            .widget_user = wuser,
            .on_destroy = ops->on_destroy,
        };
    }
}

/**
 * Register a custom widget ops vtable in `ctx` and return its type ID,
 * or `EGUI_CUSTOM_TYPE_INVALID` if `EGUI_MAX_CUSTOM_TYPES` is exhausted.
 */
uint8_t egui_custom_register(GuiCtx *ctx, const GuiCustomWidgetOps *ops)
{
    if (!ctx || !ops) return (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
    if (ctx->custom_type_count >= (uint8_t)EGUI_MAX_CUSTOM_TYPES) {
        return (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
    }
    uint8_t id = ctx->custom_type_count;
    ctx->custom_types[id] = ops;
    ctx->custom_type_count = (uint8_t)(id + 1u);
    return id;
}

/**
 * Bind an existing live `TAG_CUSTOM` node `idx` to registered `type_id` and per-instance
 * `widget_user` pointer, requesting relayout and invalidating the node.
 */
bool egui_custom_bind(GuiCtx *ctx, GuiIdx idx, uint8_t type_id, void *widget_user)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CUSTOM) return false;
    if (type_id >= ctx->custom_type_count || !ctx->custom_types[type_id]) return false;

    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    if (!slot) {
        for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
            if (ctx->custom_slots[i].node == EGUI_NULL_IDX) {
                slot = &ctx->custom_slots[i];
                break;
            }
        }
    }
    if (!slot) return false;

    slot->node = idx;
    slot->type_id = type_id;
    slot->reserved = 0u;
    slot->widget_user = widget_user;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Allocate a `TAG_CUSTOM` node under `parent`, set optional initial `text`, and bind it to
 * `type_id` and `widget_user`; cleans up the allocated node if slot binding fails.
 */
GuiIdx egui_add_custom_node(GuiCtx *ctx, GuiIdx parent, uint8_t type_id,
                            GuiClassMask cls, const char *text, void *widget_user)
{
    if (!ctx || type_id >= ctx->custom_type_count || !ctx->custom_types[type_id]) {
        return EGUI_NULL_IDX;
    }
    GuiIdx idx = egui_add_node(ctx, parent, TAG_CUSTOM, cls);
    if (idx == EGUI_NULL_IDX) return EGUI_NULL_IDX;
    if (text) egui_set_text(ctx, idx, text);
    if (!egui_custom_bind(ctx, idx, type_id, widget_user)) {
        egui_remove_node(ctx, idx);
        return EGUI_NULL_IDX;
    }
    return idx;
}

/** Return the opaque `widget_user` pointer bound to `TAG_CUSTOM` node `idx`, or NULL. */
void *egui_custom_get_user(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CUSTOM) {
        return (void *)0;
    }
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    return slot ? slot->widget_user : (void *)0;
}

/** Return the registered custom `type_id` bound to `idx`, or `EGUI_CUSTOM_TYPE_INVALID`. */
uint8_t egui_custom_get_type(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CUSTOM) {
        return (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
    }
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    return slot ? slot->type_id : (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
}

/** Measure content size of `TAG_CUSTOM` node `idx` via `ops->measure` or `ops->default_w/h`. */
void egui__custom_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                          int16_t avail_w, int32_t *out_w, int32_t *out_h)
{
    if (!out_w || !out_h) return;
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops) return;
    if (ops->measure) {
        ops->measure(ctx, idx, st, avail_w, out_w, out_h, slot->widget_user);
        return;
    }
    if (*out_w < (int32_t)ops->default_w) *out_w = (int32_t)ops->default_w;
    if (*out_h < (int32_t)ops->default_h) *out_h = (int32_t)ops->default_h;
}

/**
 * Paint CSS background/border for `TAG_CUSTOM` node `idx`, compute content rect clipped to
 * `clip`, and invoke `ops->paint` if present.
 */
void egui__custom_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip,
                        const GuiNode *n, const CssComputed *st)
{
    if (!ctx || !buf || !tile || !clip || !n || !st) return;
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui__paint_background(ctx, buf, stride, clip, &nb, st, tile);
    if (st->border_w) egui__paint_border(buf, stride, clip, &nb, st, tile);

    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->paint) return;

    int16_t ins_x = (int16_t)(st->pad_x + st->border_w);
    int16_t ins_y = (int16_t)(st->pad + st->border_w);
    GuiRect cb = { (int16_t)(n->x + ins_x), (int16_t)(n->y + ins_y),
                   (int16_t)(n->x + n->w - 1 - ins_x), (int16_t)(n->y + n->h - 1 - ins_y) };
    if (cb.x1 > cb.x2 || cb.y1 > cb.y2) return;
    GuiRect inner_clip;
    if (!egui__rect_intersect(cb, *clip, &inner_clip)) return;
    ops->paint(ctx, idx, buf, stride, tile, &inner_clip, cb, st, slot->widget_user);
}

/** Dispatch touch down/drag/up phase (`EGUI_TOUCH_*`) to `ops->on_touch`. */
bool egui__custom_touch(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, uint8_t phase)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_touch) return false;
    return ops->on_touch(ctx, idx, x, y, phase, slot->widget_user);
}

/** Dispatch pointer hover motion to `ops->on_hover` and invalidate when it returns true. */
void egui__custom_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_hover) return;
    if (ops->on_hover(ctx, idx, x, y, slot->widget_user)) {
        egui_invalidate_node(ctx, idx);
    }
}

/** Notify `ops->on_clear_hover` when pointer exits `TAG_CUSTOM` node `idx`. */
void egui__custom_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_clear_hover) return;
    ops->on_clear_hover(ctx, idx, slot->widget_user);
}

/** Dispatch key event to `ops->on_key`; returns true if consumed. */
bool egui__custom_key(GuiCtx *ctx, GuiIdx idx, GuiKey key, bool pressed)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_key) return false;
    return ops->on_key(ctx, idx, key, pressed, slot->widget_user);
}

/** Query desired mouse cursor via `ops->cursor`, defaulting to pointer if interactive. */
GuiCursor egui__custom_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (ops && ops->cursor) return ops->cursor(ctx, idx, slot->widget_user);
    if ((ops && ops->interactive) || (egui__node_alive(ctx, idx) && ctx->nodes[idx].on_click)) {
        return EGUI_CURSOR_POINTER;
    }
    return EGUI_CURSOR_DEFAULT;
}

/** Return true if bound `TAG_CUSTOM` vtable sets `interactive == true`. */
bool egui__custom_is_interactive(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    return ops ? ops->interactive : false;
}

/** Return true if bound `TAG_CUSTOM` vtable sets `focusable == true`. */
bool egui__custom_is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    return ops ? ops->focusable : false;
}

#else

typedef int egui_custom_unused_t;

#endif /* EGUI_USE_CUSTOM_WIDGETS */
