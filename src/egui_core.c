/*
 * egui_core.c - static node pool, dirty-rectangle bookkeeping, input routing.
 * No node is ever freed to a pool other than the tail of the tree it was cut
 * from, which keeps the pool ordered by insertion (cheap focus traversal).
 */
#include "egui.h"

static bool rect_valid(GuiRect r)
{
    return r.x1 <= r.x2 && r.y1 <= r.y2;
}

static void rect_merge(GuiRect *dst, GuiRect src)
{
    if (src.x1 < dst->x1) dst->x1 = src.x1;
    if (src.y1 < dst->y1) dst->y1 = src.y1;
    if (src.x2 > dst->x2) dst->x2 = src.x2;
    if (src.y2 > dst->y2) dst->y2 = src.y2;
}

void egui_init(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet)
{
    for (uint16_t i = 0; i < EGUI_MAX_NODES; i++) {
        GuiNode *n = &ctx->nodes[i];
        n->tag = TAG_ANY; n->state = 0; n->dirty = 0; n->reserved = 0;
        n->class_mask = 0;
        n->parent = EGUI_NULL_IDX; n->first_child = EGUI_NULL_IDX; n->next_sibling = EGUI_NULL_IDX;
        n->x = 0; n->y = 0; n->w = 0; n->h = 0;
        n->text = (const char *)0;
        n->on_click = (void (*)(GuiIdx, void *))0;
    }
    ctx->node_count = 0;
    ctx->root = EGUI_NULL_IDX;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->focused_node = EGUI_NULL_IDX;
    ctx->sheet = sheet;
    ctx->font = (const GuiFont *)0;
    ctx->hal = hal;
    ctx->dirty_rect = (GuiRect) { 0, 0, (int16_t)(hal.screen_w - 1), (int16_t)(hal.screen_h - 1) };
    ctx->has_dirty = true;
    ctx->relayout = true;
}

GuiIdx egui_add_node(GuiCtx *ctx, GuiIdx parent, uint8_t tag, uint16_t class_mask)
{
    if (ctx->node_count >= EGUI_MAX_NODES) return EGUI_NULL_IDX;

    GuiIdx idx;
    if (parent == EGUI_NULL_IDX) {
        if (ctx->root != EGUI_NULL_IDX) return EGUI_NULL_IDX;
        idx = ctx->node_count++;
        ctx->root = idx;
        ctx->dirty_rect = (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                      (int16_t)(ctx->hal.screen_h - 1) };
        ctx->has_dirty = true;
    } else {
        if (parent >= ctx->node_count) return EGUI_NULL_IDX;
        idx = ctx->node_count++;
        GuiNode *par = &ctx->nodes[parent];
        if (par->first_child == EGUI_NULL_IDX) {
            par->first_child = idx;
        } else {
            GuiIdx c = par->first_child;
            while (ctx->nodes[c].next_sibling != EGUI_NULL_IDX) c = ctx->nodes[c].next_sibling;
            ctx->nodes[c].next_sibling = idx;
        }
    }

    GuiNode *n = &ctx->nodes[idx];
    n->tag = tag;
    n->class_mask = class_mask;
    n->state = 0;
    n->reserved = 0;
    n->parent = parent;
    n->first_child = EGUI_NULL_IDX;
    n->next_sibling = EGUI_NULL_IDX;
    n->x = n->y = n->w = n->h = 0;
    n->text = (const char *)0;
    n->on_click = (void (*)(GuiIdx, void *))0;
    n->dirty = DIRTY_LAYOUT | DIRTY_PAINT;
    ctx->relayout = true;
    return idx;
}

void egui_remove_node(GuiCtx *ctx, GuiIdx idx)
{
    if (idx == EGUI_NULL_IDX || idx >= ctx->node_count) return;
    if (idx == ctx->root) { ctx->root = EGUI_NULL_IDX; return; }
    GuiNode *n = &ctx->nodes[idx];
    if (n->parent != EGUI_NULL_IDX) {
        GuiNode *par = &ctx->nodes[n->parent];
        if (par->first_child == idx) {
            par->first_child = n->next_sibling;
        } else {
            for (GuiIdx c = par->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
                if (ctx->nodes[c].next_sibling == idx) {
                    ctx->nodes[c].next_sibling = n->next_sibling;
                    break;
                }
            }
        }
    }
    /* orphan the subtree: children keep indices, parent link is severed */
    n->parent = EGUI_NULL_IDX;
    n->next_sibling = EGUI_NULL_IDX;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->relayout = true;
}

void egui_set_text(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    if (idx >= ctx->node_count) return;
    GuiNode *n = &ctx->nodes[idx];
    /* the pointer is stored, not copied: callers pass static/const strings.
     * A width change can resize an auto-sized node, which needs a relayout. */
    bool resize = ctx->font && egui_text_width(ctx->font, n->text) != egui_text_width(ctx->font, text);
    egui_invalidate_node(ctx, idx);
    n->text = text;
    if (resize) egui_request_relayout(ctx);
    else egui_invalidate_node(ctx, idx);
}

void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on)
{
    if (idx >= ctx->node_count) return;
    uint8_t s = ctx->nodes[idx].state;
    if (on) s |= state_bit; else s &= (uint8_t)~state_bit;
    if (s != ctx->nodes[idx].state) {
        ctx->nodes[idx].state = s;
        egui_invalidate_node(ctx, idx); /* state change only repaints the node */
    }
}

void egui_toggle_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit)
{
    if (idx >= ctx->node_count) return;
    egui_set_state(ctx, idx, state_bit, (ctx->nodes[idx].state & state_bit) == 0);
}

void egui_invalidate(GuiCtx *ctx, GuiRect r)
{
    if (!rect_valid(r)) return;
    if (r.x1 < 0) r.x1 = 0;
    if (r.y1 < 0) r.y1 = 0;
    if (r.x2 >= ctx->hal.screen_w) r.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (r.y2 >= ctx->hal.screen_h) r.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (!ctx->has_dirty) {
        ctx->dirty_rect = r;
        ctx->has_dirty = true;
    } else {
        rect_merge(&ctx->dirty_rect, r);
    }
}

void egui_invalidate_node(GuiCtx *ctx, GuiIdx idx)
{
    if (idx >= ctx->node_count) return;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return;
    egui_invalidate(ctx, (GuiRect) { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) });
}

bool egui_request_relayout(GuiCtx *ctx)
{
    ctx->relayout = true;
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    return true;
}

static GuiIdx prev_sibling(const GuiCtx *ctx, GuiIdx parent, GuiIdx idx);

static GuiIdx child_at(GuiCtx *ctx, GuiIdx parent, int16_t x, int16_t y)
{
    /* reverse order: last drawn child paints on top and wins the hit test */
    GuiIdx last = EGUI_NULL_IDX;
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (ctx->nodes[c].w > 0 && ctx->nodes[c].h > 0) last = c;
    }
    for (GuiIdx c = last; c != EGUI_NULL_IDX; c = prev_sibling(ctx, parent, c)) {
        GuiNode *n = &ctx->nodes[c];
        if (x >= n->x && x < n->x + n->w && y >= n->y && y < n->y + n->h) return c;
    }
    return EGUI_NULL_IDX;
}

static GuiIdx prev_sibling(const GuiCtx *ctx, GuiIdx parent, GuiIdx idx)
{
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (ctx->nodes[c].next_sibling == idx) return c;
    }
    return EGUI_NULL_IDX;
}

GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y)
{
    GuiIdx hit = ctx->root;
    while (hit != EGUI_NULL_IDX) {
        GuiIdx child = child_at(ctx, hit, x, y);
        if (child == EGUI_NULL_IDX) break;
        hit = child;
    }
    return hit;
}

/* nearest node at or above `idx` that reacts to touch (a button or a node
 * with a click handler); plain boxes and labels are never "pressed" */
static GuiIdx pressable_from(const GuiCtx *ctx, GuiIdx idx)
{
    while (idx != EGUI_NULL_IDX) {
        const GuiNode *n = &ctx->nodes[idx];
        if (n->tag == TAG_BTN || n->on_click) return idx;
        idx = n->parent;
    }
    return EGUI_NULL_IDX;
}

static void set_focus(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->focused_node == idx) return;
    if (ctx->focused_node != EGUI_NULL_IDX) {
        ctx->nodes[ctx->focused_node].state &= (uint8_t)~ST_FOCUSED;
        egui_invalidate_node(ctx, ctx->focused_node);
    }
    ctx->focused_node = idx;
    if (idx != EGUI_NULL_IDX) {
        ctx->nodes[idx].state |= ST_FOCUSED;
        egui_invalidate_node(ctx, idx);
    }
}

void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    GuiIdx hit = pressable_from(ctx, egui_hit_test(ctx, x, y));

    if (pressed) {
        if (ctx->pressed_node != hit) {
            if (ctx->pressed_node != EGUI_NULL_IDX) {
                ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                egui_invalidate_node(ctx, ctx->pressed_node);
            }
            ctx->pressed_node = hit;
            if (hit != EGUI_NULL_IDX) {
                ctx->nodes[hit].state |= ST_PRESSED;
                egui_invalidate_node(ctx, hit);
            }
        }
        /* focus follows the finger on touch devices, buttons only */
        if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_BTN) set_focus(ctx, hit);
        return;
    }

    if (ctx->pressed_node != EGUI_NULL_IDX) {
        GuiIdx p = ctx->pressed_node;
        ctx->pressed_node = EGUI_NULL_IDX;
        ctx->nodes[p].state &= (uint8_t)~ST_PRESSED;
        egui_invalidate_node(ctx, p);
        if (p == hit && ctx->nodes[p].on_click) ctx->nodes[p].on_click(p, (void *)0);
    }
}

GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from)
{
    /* focusable == TAG_BTN; walk in insertion order, wrap around */
    GuiIdx first = EGUI_NULL_IDX, next = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (ctx->nodes[i].tag != TAG_BTN || ctx->nodes[i].parent == EGUI_NULL_IDX) continue;
        if (first == EGUI_NULL_IDX) first = i;
        if (from == EGUI_NULL_IDX) return first;
        if (i > from && next == EGUI_NULL_IDX) next = i;
    }
    return (next != EGUI_NULL_IDX) ? next : first;
}

void egui_input_focus_next(GuiCtx *ctx)
{
    GuiIdx nxt = egui_focus_next_from(ctx, ctx->focused_node);
    if (nxt == EGUI_NULL_IDX || nxt == ctx->focused_node) return;
    set_focus(ctx, nxt);
}