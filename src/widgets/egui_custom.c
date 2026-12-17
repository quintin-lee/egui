/*
 * egui_custom.c - Zero-malloc TAG_CUSTOM widget registry and dispatch hooks.
 */
#include "core/egui_internal.h"

#if EGUI_USE_CUSTOM_WIDGETS

static GuiCustomSlot *find_custom_slot_mut(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX) return (GuiCustomSlot *)0;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
        if (ctx->custom_slots[i].node == idx) return &ctx->custom_slots[i];
    }
    return (GuiCustomSlot *)0;
}

static const GuiCustomSlot *find_custom_slot(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || idx == EGUI_NULL_IDX) return (const GuiCustomSlot *)0;
    for (uint16_t i = 0u; i < (uint16_t)EGUI_MAX_CUSTOM_NODES; i++) {
        if (ctx->custom_slots[i].node == idx) return &ctx->custom_slots[i];
    }
    return (const GuiCustomSlot *)0;
}

static const GuiCustomWidgetOps *slot_ops(const GuiCtx *ctx, const GuiCustomSlot *slot)
{
    if (!ctx || !slot) return (const GuiCustomWidgetOps *)0;
    if (slot->type_id >= ctx->custom_type_count) return (const GuiCustomWidgetOps *)0;
    return ctx->custom_types[slot->type_id];
}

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

void *egui_custom_get_user(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CUSTOM) {
        return (void *)0;
    }
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    return slot ? slot->widget_user : (void *)0;
}

uint8_t egui_custom_get_type(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CUSTOM) {
        return (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
    }
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    return slot ? slot->type_id : (uint8_t)EGUI_CUSTOM_TYPE_INVALID;
}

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

bool egui__custom_touch(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, uint8_t phase)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_touch) return false;
    return ops->on_touch(ctx, idx, x, y, phase, slot->widget_user);
}

void egui__custom_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_hover) return;
    if (ops->on_hover(ctx, idx, x, y, slot->widget_user)) {
        egui_invalidate_node(ctx, idx);
    }
}

void egui__custom_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_clear_hover) return;
    ops->on_clear_hover(ctx, idx, slot->widget_user);
}

bool egui__custom_key(GuiCtx *ctx, GuiIdx idx, GuiKey key, bool pressed)
{
    GuiCustomSlot *slot = find_custom_slot_mut(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    if (!ops || !ops->on_key) return false;
    return ops->on_key(ctx, idx, key, pressed, slot->widget_user);
}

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

bool egui__custom_is_interactive(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    return ops ? ops->interactive : false;
}

bool egui__custom_is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiCustomSlot *slot = find_custom_slot(ctx, idx);
    const GuiCustomWidgetOps *ops = slot_ops(ctx, slot);
    return ops ? ops->focusable : false;
}

#else

typedef int egui_custom_unused_t;

#endif /* EGUI_USE_CUSTOM_WIDGETS */
