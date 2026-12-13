/*
 * egui_core.c - static node pool, dirty-rectangle bookkeeping, input routing.
 * No node is ever freed to a pool other than the tail of the tree it was cut
 * from, which keeps the pool ordered by insertion (cheap focus traversal).
 */
#include "egui.h"

static bool node_alive(const GuiCtx *ctx, GuiIdx idx)
{
    return idx < ctx->node_count && !(ctx->nodes[idx].reserved & EGUI_NODE_FREE);
}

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
        n->tag = TAG_ANY; n->state = 0; n->dirty = 0; n->reserved = EGUI_NODE_FREE;
        n->class_mask = 0;
        n->parent = EGUI_NULL_IDX; n->first_child = EGUI_NULL_IDX; n->next_sibling = EGUI_NULL_IDX;
        n->x = 0; n->y = 0; n->w = 0; n->h = 0;
#if EGUI_DESKTOP
        n->scroll_x = 0; n->scroll_y = 0;
        n->content_w = 0; n->content_h = 0;
        n->input_slot = EGUI_NULL_IDX;
#endif
        n->text = (const char *)0;
        n->on_click = (void (*)(GuiIdx, void *))0;
    }
    ctx->node_count = 0;
    ctx->root = EGUI_NULL_IDX;
    ctx->free_head = EGUI_NULL_IDX;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->focused_node = EGUI_NULL_IDX;
    ctx->hovered_node = EGUI_NULL_IDX;
    ctx->sheet = sheet;
    ctx->font = (const GuiFont *)0;
#if EGUI_DESKTOP
    ctx->font_backend = (const GuiFontBackend *)0;
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        ctx->inputs[i].node = EGUI_NULL_IDX;
        ctx->inputs[i].buf = (char *)0;
        ctx->inputs[i].cap = 0;
        ctx->inputs[i].len = 0;
        ctx->inputs[i].caret = 0;
        ctx->inputs[i].sel_anchor = 0;
        ctx->inputs[i].scroll_x = 0;
        ctx->inputs[i].placeholder = (const char *)0;
        ctx->inputs[i].on_change = (void (*)(GuiIdx, const char *, void *))0;
        ctx->inputs[i].on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    ctx->ime_comp[0] = '\0';
#endif
    ctx->hal = hal;
    ctx->user_data = (void *)0;
    ctx->dirty_rect = (GuiRect) { 0, 0, (int16_t)(hal.screen_w - 1), (int16_t)(hal.screen_h - 1) };
    ctx->has_dirty = (hal.screen_w > 0 && hal.screen_h > 0);
    ctx->relayout = true;
    ctx->touch_active = false;
}

void egui_clear(GuiCtx *ctx)
{
    GuiHal hal = ctx->hal;
    const GuiStylesheet *sheet = ctx->sheet;
    const GuiFont *font = ctx->font;
#if EGUI_DESKTOP
    const GuiFontBackend *fb = ctx->font_backend;
#endif
    void *user = ctx->user_data;
    egui_init(ctx, hal, sheet);
    ctx->font = font;
#if EGUI_DESKTOP
    ctx->font_backend = fb;
#endif
    ctx->user_data = user;
}

void egui_resize(GuiCtx *ctx, int16_t w, int16_t h)
{
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    ctx->hal.screen_w = w;
    ctx->hal.screen_h = h;
    ctx->has_dirty = false;
    egui_request_relayout(ctx);
}

void egui_set_font(GuiCtx *ctx, const GuiFont *font)
{
    ctx->font = font;
    egui_request_relayout(ctx);
}

#if EGUI_DESKTOP
void egui_set_font_backend(GuiCtx *ctx, const GuiFontBackend *backend)
{
    ctx->font_backend = backend;
    egui_request_relayout(ctx);
}
#endif

void egui_set_user_data(GuiCtx *ctx, void *user)
{
    ctx->user_data = user;
}

static GuiIdx alloc_node_slot(GuiCtx *ctx)
{
    if (ctx->free_head != EGUI_NULL_IDX) {
        GuiIdx idx = ctx->free_head;
        ctx->free_head = ctx->nodes[idx].next_sibling;
        return idx;
    }
    if (ctx->node_count < EGUI_MAX_NODES) return ctx->node_count++;
    return EGUI_NULL_IDX;
}

GuiIdx egui_add_node(GuiCtx *ctx, GuiIdx parent, uint8_t tag, GuiClassMask class_mask)
{
    if (parent == EGUI_NULL_IDX) {
        if (ctx->root != EGUI_NULL_IDX) return EGUI_NULL_IDX;
    } else if (!node_alive(ctx, parent)) {
        return EGUI_NULL_IDX;
    }

    GuiIdx idx = alloc_node_slot(ctx);
    if (idx == EGUI_NULL_IDX) return EGUI_NULL_IDX;

    if (parent == EGUI_NULL_IDX) {
        ctx->root = idx;
        ctx->dirty_rect = (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                      (int16_t)(ctx->hal.screen_h - 1) };
        ctx->has_dirty = true;
    } else {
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
#if EGUI_DESKTOP
    n->scroll_x = 0; n->scroll_y = 0;
    n->content_w = 0; n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
#endif
    n->text = (const char *)0;
    n->on_click = (void (*)(GuiIdx, void *))0;
    n->dirty = DIRTY_LAYOUT | DIRTY_PAINT;
    ctx->relayout = true;
    return idx;
}

static void free_subtree(GuiCtx *ctx, GuiIdx idx)
{
    GuiNode *n = &ctx->nodes[idx];
    GuiIdx c = n->first_child;
    while (c != EGUI_NULL_IDX) {
        GuiIdx next = ctx->nodes[c].next_sibling;
        free_subtree(ctx, c);
        c = next;
    }
    egui_invalidate_node(ctx, idx);
    if (ctx->pressed_node == idx) ctx->pressed_node = EGUI_NULL_IDX;
    if (ctx->touch_node == idx) {
        ctx->touch_node = EGUI_NULL_IDX;
        ctx->touch_active = false;
    }
    if (ctx->focused_node == idx) ctx->focused_node = EGUI_NULL_IDX;
    if (ctx->hovered_node == idx) ctx->hovered_node = EGUI_NULL_IDX;
#if EGUI_DESKTOP
    if (n->input_slot < EGUI_MAX_INPUTS) {
        ctx->inputs[n->input_slot].node = EGUI_NULL_IDX;
        ctx->inputs[n->input_slot].buf = (char *)0;
    }
    n->scroll_x = 0; n->scroll_y = 0;
    n->content_w = 0; n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
#endif
    n->tag = TAG_ANY;
    n->state = 0;
    n->dirty = 0;
    n->reserved = EGUI_NODE_FREE;
    n->class_mask = 0;
    n->parent = EGUI_NULL_IDX;
    n->first_child = EGUI_NULL_IDX;
    n->x = n->y = n->w = n->h = 0;
#if EGUI_DESKTOP
    n->scroll_x = 0; n->scroll_y = 0;
    n->content_w = 0; n->content_h = 0;
    n->input_slot = EGUI_NULL_IDX;
#endif
    n->text = (const char *)0;
    n->on_click = (void (*)(GuiIdx, void *))0;
    n->next_sibling = ctx->free_head;
    ctx->free_head = idx;
}

void egui_remove_node(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (idx == ctx->root) {
        ctx->root = EGUI_NULL_IDX;
    } else if (n->parent != EGUI_NULL_IDX) {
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
    n->parent = EGUI_NULL_IDX;
    n->next_sibling = EGUI_NULL_IDX;
    free_subtree(ctx, idx);
    egui_request_relayout(ctx);
}

void egui_set_text(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    /* the pointer is stored, not copied: callers pass static/const strings.
     * A width change can resize an auto-sized node, which needs a relayout. */
    bool resize = ctx->font && egui_text_width(ctx->font, n->text) != egui_text_width(ctx->font, text);
    egui_invalidate_node(ctx, idx);
    n->text = text;
    if (resize) egui_request_relayout(ctx);
    else egui_invalidate_node(ctx, idx);
}

void egui_set_on_click(GuiCtx *ctx, GuiIdx idx, void (*on_click)(GuiIdx node, void *user))
{
    if (!node_alive(ctx, idx)) return;
    ctx->nodes[idx].on_click = on_click;
}

void egui_set_size(GuiCtx *ctx, GuiIdx idx, int16_t w, int16_t h)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    egui_invalidate_node(ctx, idx);
    n->w = w;
    n->h = h;
    n->reserved |= EGUI_SIZE_PINNED;
    egui_invalidate_node(ctx, idx);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.position != POS_ABSOLUTE) egui_request_relayout(ctx);
}

void egui_add_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx)) return;
    GuiClassMask next = (GuiClassMask)(ctx->nodes[idx].class_mask | cls);
    if (next != ctx->nodes[idx].class_mask) {
        ctx->nodes[idx].class_mask = next;
        egui_request_relayout(ctx);
    }
}

void egui_remove_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx)) return;
    GuiClassMask next = (GuiClassMask)(ctx->nodes[idx].class_mask & (GuiClassMask)~cls);
    if (next != ctx->nodes[idx].class_mask) {
        ctx->nodes[idx].class_mask = next;
        egui_request_relayout(ctx);
    }
}

void egui_toggle_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls)
{
    if (!node_alive(ctx, idx) || cls == 0) return;
    ctx->nodes[idx].class_mask ^= cls;
    egui_request_relayout(ctx);
}

void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on)
{
    if (!node_alive(ctx, idx)) return;
    uint8_t s = ctx->nodes[idx].state;
    if (on) s |= state_bit; else s &= (uint8_t)~state_bit;
    if (s != ctx->nodes[idx].state) {
        ctx->nodes[idx].state = s;
        egui_invalidate_node(ctx, idx); /* state change only repaints the node */
    }
}

void egui_toggle_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit)
{
    if (!node_alive(ctx, idx)) return;
    egui_set_state(ctx, idx, state_bit, (ctx->nodes[idx].state & state_bit) == 0);
}

void egui_invalidate(GuiCtx *ctx, GuiRect r)
{
    if (ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) return;
    if (!rect_valid(r)) return;
    if (r.x1 < 0) r.x1 = 0;
    if (r.y1 < 0) r.y1 = 0;
    if (r.x2 >= ctx->hal.screen_w) r.x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (r.y2 >= ctx->hal.screen_h) r.y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (!rect_valid(r)) return;
    if (!ctx->has_dirty) {
        ctx->dirty_rect = r;
        ctx->has_dirty = true;
    } else {
        rect_merge(&ctx->dirty_rect, r);
    }
}

void egui_invalidate_node(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return;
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

static GuiIdx prev_sibling(const GuiCtx *ctx, GuiIdx parent, GuiIdx idx)
{
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (ctx->nodes[c].next_sibling == idx) return c;
    }
    return EGUI_NULL_IDX;
}

static GuiIdx hit_test_node(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, GuiRect clip);

static GuiIdx hit_test_children(const GuiCtx *ctx, GuiIdx parent, int16_t x, int16_t y,
                                GuiRect clip, bool want_abs)
{
    GuiIdx last = EGUI_NULL_IDX;
    for (GuiIdx c = ctx->nodes[parent].first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        last = c;
    }
    for (GuiIdx c = last; c != EGUI_NULL_IDX; c = prev_sibling(ctx, parent, c)) {
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1) continue;
        bool is_abs = (cst.position == POS_ABSOLUTE);
        if (is_abs != want_abs) continue;
        GuiIdx hit = hit_test_node(ctx, c, x, y, clip);
        if (hit != EGUI_NULL_IDX) return hit;
    }
    return EGUI_NULL_IDX;
}

static GuiIdx hit_test_node(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, GuiRect clip)
{
    if (!node_alive(ctx, idx)) return EGUI_NULL_IDX;
    if (x < clip.x1 || x > clip.x2 || y < clip.y1 || y > clip.y2) return EGUI_NULL_IDX;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return EGUI_NULL_IDX;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return EGUI_NULL_IDX;

    GuiRect child_clip = clip;
    bool children_ok = true;
    if (st.overflow != OVERFLOW_VISIBLE) {
        int16_t inset = (int16_t)(st.pad + st.border_w);
        int16_t ix1 = (int16_t)(n->x + inset);
        int16_t iy1 = (int16_t)(n->y + inset);
        int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
        int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
        if (ix1 > child_clip.x1) child_clip.x1 = ix1;
        if (iy1 > child_clip.y1) child_clip.y1 = iy1;
        if (ix2 < child_clip.x2) child_clip.x2 = ix2;
        if (iy2 < child_clip.y2) child_clip.y2 = iy2;
        children_ok = (child_clip.x1 <= child_clip.x2 && child_clip.y1 <= child_clip.y2);
    }

    if (children_ok) {
        /* absolute overlays paint after flow siblings and win hits first */
        GuiIdx hit = hit_test_children(ctx, idx, x, y, child_clip, true);
        if (hit != EGUI_NULL_IDX) return hit;
        hit = hit_test_children(ctx, idx, x, y, child_clip, false);
        if (hit != EGUI_NULL_IDX) return hit;
    }
    if (x >= n->x && x < n->x + n->w && y >= n->y && y < n->y + n->h) return idx;
    return EGUI_NULL_IDX;
}

GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (ctx->root == EGUI_NULL_IDX || ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) {
        return EGUI_NULL_IDX;
    }
    GuiRect screen = { 0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1) };
    return hit_test_node(ctx, ctx->root, x, y, screen);
}

/* nearest node at or above `idx` that reacts to touch (a button or a node
 * with a click handler); disabled controls block interaction underneath. */
static GuiIdx pressable_from(const GuiCtx *ctx, GuiIdx idx)
{
    while (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        const GuiNode *n = &ctx->nodes[idx];
        if (n->tag == TAG_BTN || n->tag == TAG_INPUT || n->on_click) {
            return (n->state & ST_DISABLED) ? EGUI_NULL_IDX : idx;
        }
        idx = n->parent;
    }
    return EGUI_NULL_IDX;
}

static void set_hover(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->hovered_node == idx) return;
    if (ctx->hovered_node != EGUI_NULL_IDX && node_alive(ctx, ctx->hovered_node)) {
        ctx->nodes[ctx->hovered_node].state &= (uint8_t)~ST_HOVERED;
        egui_invalidate_node(ctx, ctx->hovered_node);
    }
    ctx->hovered_node = idx;
    if (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        ctx->nodes[idx].state |= ST_HOVERED;
        egui_invalidate_node(ctx, idx);
    }
}

void egui_input_pointer_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    GuiIdx hit = pressable_from(ctx, egui_hit_test(ctx, x, y));
    set_hover(ctx, hit);
}

void egui_input_pointer_leave(GuiCtx *ctx)
{
    set_hover(ctx, EGUI_NULL_IDX);
}

GuiCursor egui_get_cursor(const GuiCtx *ctx)
{
    if (!node_alive(ctx, ctx->hovered_node)) return EGUI_CURSOR_DEFAULT;
    const GuiNode *n = &ctx->nodes[ctx->hovered_node];
    if (n->state & ST_DISABLED) return EGUI_CURSOR_DEFAULT;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.cursor != EGUI_CURSOR_DEFAULT) return (GuiCursor)st.cursor;
    if (n->tag == TAG_INPUT) return EGUI_CURSOR_TEXT;
    if (n->tag == TAG_BTN || n->on_click) return EGUI_CURSOR_POINTER;
    return EGUI_CURSOR_DEFAULT;
}

static void set_focus(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->focused_node == idx) return;
    if (ctx->focused_node != EGUI_NULL_IDX && node_alive(ctx, ctx->focused_node)) {
        ctx->nodes[ctx->focused_node].state &= (uint8_t)~ST_FOCUSED;
        egui_invalidate_node(ctx, ctx->focused_node);
    }
    ctx->focused_node = idx;
    if (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        ctx->nodes[idx].state |= ST_FOCUSED;
        egui_invalidate_node(ctx, idx);
    }
}

void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    GuiIdx hit = pressable_from(ctx, egui_hit_test(ctx, x, y));

    if (pressed) {
        if (!ctx->touch_active) {
            ctx->touch_active = true;
            ctx->touch_node = hit;
            if (ctx->pressed_node != hit) {
                if (ctx->pressed_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pressed_node)) {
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
        } else {
            GuiIdx want = (ctx->touch_node != EGUI_NULL_IDX && node_alive(ctx, ctx->touch_node) &&
                           !(ctx->nodes[ctx->touch_node].state & ST_DISABLED) &&
                           hit == ctx->touch_node)
                              ? ctx->touch_node
                              : EGUI_NULL_IDX;
            if (ctx->pressed_node != want) {
                if (ctx->pressed_node != EGUI_NULL_IDX && node_alive(ctx, ctx->pressed_node)) {
                    ctx->nodes[ctx->pressed_node].state &= (uint8_t)~ST_PRESSED;
                    egui_invalidate_node(ctx, ctx->pressed_node);
                }
                ctx->pressed_node = want;
                if (want != EGUI_NULL_IDX) {
                    ctx->nodes[want].state |= ST_PRESSED;
                    egui_invalidate_node(ctx, want);
                }
            }
        }
        return;
    }

    GuiIdx target = ctx->touch_node;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (ctx->pressed_node != EGUI_NULL_IDX) {
        GuiIdx p = ctx->pressed_node;
        ctx->pressed_node = EGUI_NULL_IDX;
        if (node_alive(ctx, p)) {
            ctx->nodes[p].state &= (uint8_t)~ST_PRESSED;
            egui_invalidate_node(ctx, p);
        }
    }
    if (target != EGUI_NULL_IDX && node_alive(ctx, target) &&
        !(ctx->nodes[target].state & ST_DISABLED) && hit == target &&
        ctx->nodes[target].on_click) {
        ctx->nodes[target].on_click(target, ctx->user_data);
    }
}

static bool is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->tag != TAG_BTN) return false;
    if (idx != ctx->root && n->parent == EGUI_NULL_IDX) return false;
    if (n->w <= 0 || n->h <= 0) return false;
    if (n->state & ST_DISABLED) return false;
    return true;
}

GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from)
{
    /* focusable == visible, enabled TAG_BTN; walk in pool order, wrap around */
    GuiIdx first = EGUI_NULL_IDX, next = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!is_focusable(ctx, i)) continue;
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

GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from)
{
    GuiIdx last = EGUI_NULL_IDX, prev = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!is_focusable(ctx, i)) continue;
        last = i;
        if (from != EGUI_NULL_IDX && i < from) prev = i;
    }
    return (prev != EGUI_NULL_IDX) ? prev : last;
}

void egui_input_focus_prev(GuiCtx *ctx)
{
    GuiIdx prv = egui_focus_prev_from(ctx, ctx->focused_node);
    if (prv == EGUI_NULL_IDX || prv == ctx->focused_node) return;
    set_focus(ctx, prv);
}

void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    if (key == EGUI_KEY_TAB) {
        if (pressed) egui_input_focus_next(ctx);
        return;
    }
    if (key == EGUI_KEY_SHIFT_TAB) {
        if (pressed) egui_input_focus_prev(ctx);
        return;
    }
    if (key != EGUI_KEY_ENTER && key != EGUI_KEY_SPACE) return;
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !is_focusable(ctx, f)) return;
    if (pressed) {
        if (!(ctx->nodes[f].state & ST_PRESSED)) {
            ctx->nodes[f].state |= ST_PRESSED;
            egui_invalidate_node(ctx, f);
        }
    } else if (ctx->nodes[f].state & ST_PRESSED) {
        ctx->nodes[f].state &= (uint8_t)~ST_PRESSED;
        egui_invalidate_node(ctx, f);
        if (ctx->nodes[f].on_click) ctx->nodes[f].on_click(f, ctx->user_data);
    }
}