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
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        ctx->ranges[i].node = EGUI_NULL_IDX;
        ctx->ranges[i].min_val = 0;
        ctx->ranges[i].max_val = 100;
        ctx->ranges[i].value = 0;
        ctx->ranges[i].step = 1;
        ctx->ranges[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
    }
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        ctx->selects[i].node = EGUI_NULL_IDX;
        ctx->selects[i].options = (const char *const *)0;
        ctx->selects[i].count = 0;
        ctx->selects[i].selected = 0;
        ctx->selects[i].on_change = (void (*)(GuiIdx, uint16_t, void *))0;
    }
    ctx->open_select = EGUI_NULL_IDX;
    ctx->select_hover_item = -1;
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
    if (ctx->open_select == idx) {
        ctx->open_select = EGUI_NULL_IDX;
        ctx->select_hover_item = -1;
    }
    for (uint16_t i = 0; i < EGUI_MAX_RANGES; i++) {
        if (ctx->ranges[i].node == idx) {
            ctx->ranges[i].node = EGUI_NULL_IDX;
            ctx->ranges[i].on_change = (void (*)(GuiIdx, int16_t, void *))0;
        }
    }
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx) {
            ctx->selects[i].node = EGUI_NULL_IDX;
            ctx->selects[i].options = (const char *const *)0;
            ctx->selects[i].count = 0;
            ctx->selects[i].on_change = (void (*)(GuiIdx, uint16_t, void *))0;
        }
    }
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

static bool is_interactive_tag(uint8_t tag)
{
    return tag == TAG_BTN || tag == TAG_INPUT || tag == TAG_CHECKBOX ||
           tag == TAG_SWITCH || tag == TAG_RADIO || tag == TAG_SLIDER || tag == TAG_SELECT;
}

/* nearest node at or above `idx` that reacts to touch (a button/control or a
 * node with a click handler); disabled controls block interaction underneath. */
static GuiIdx pressable_from(const GuiCtx *ctx, GuiIdx idx)
{
    while (idx != EGUI_NULL_IDX && node_alive(ctx, idx)) {
        const GuiNode *n = &ctx->nodes[idx];
        if (is_interactive_tag(n->tag) || n->on_click) {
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
    if (is_interactive_tag(n->tag) || n->on_click) return EGUI_CURSOR_POINTER;
    return EGUI_CURSOR_DEFAULT;
}

static void set_focus(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->focused_node == idx) return;
#if EGUI_DESKTOP
    ctx->ime_comp[0] = '\0';
#endif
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

#if EGUI_DESKTOP
static void bytes_copy(char *dst, const char *src, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) dst[i] = src[i];
}

static void bytes_move(char *dst, const char *src, uint16_t n)
{
    if (dst == src || n == 0) return;
    if (dst < src) {
        for (uint16_t i = 0; i < n; i++) dst[i] = src[i];
    } else {
        for (uint16_t i = n; i > 0; i--) dst[i - 1] = src[i - 1];
    }
}

static uint16_t cstr_len_cap(const char *s, uint16_t max_len)
{
    if (!s) return 0;
    uint16_t n = 0;
    while (n < max_len && s[n]) n++;
    return n;
}

static bool utf8_is_cont(uint8_t b)
{
    return (b & 0xC0u) == 0x80u;
}

static uint16_t utf8_prev(const char *s, uint16_t pos)
{
    if (pos == 0) return 0;
    pos--;
    while (pos > 0 && utf8_is_cont((uint8_t)s[pos])) pos--;
    return pos;
}

static uint16_t utf8_next(const char *s, uint16_t len, uint16_t pos)
{
    if (pos >= len) return len;
    pos++;
    while (pos < len && utf8_is_cont((uint8_t)s[pos])) pos++;
    return pos;
}

static GuiInputSlot *get_input_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return (GuiInputSlot *)0;
    GuiIdx slot_idx = ctx->nodes[idx].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return (GuiInputSlot *)0;
    GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != idx || !slot->buf || slot->cap == 0) return (GuiInputSlot *)0;
    return slot;
}

static int16_t input_caret_x(const GuiCtx *ctx, const char *utf8, uint16_t byte_pos,
                             uint8_t font_size)
{
    if (!utf8 || byte_pos == 0) return 0;
    if (ctx->font_backend && ctx->font_backend->caret_x) {
        return ctx->font_backend->caret_x(ctx->font_backend->user, utf8, byte_pos, font_size);
    }
    if (ctx->font) {
        int32_t total = 0;
        for (uint16_t i = 0; i < byte_pos && utf8[i]; i++) {
            uint8_t ch = (uint8_t)utf8[i];
            if (utf8_is_cont(ch)) continue;
            uint16_t adv = ctx->font->max_width;
            if (ch >= ctx->font->first_code && ch <= ctx->font->last_code) {
                adv = ctx->font->adv[ch - ctx->font->first_code];
            }
            total += adv;
        }
        return (int16_t)(total > 32767 ? 32767 : total);
    }
    return (int16_t)(byte_pos * 8);
}

static uint16_t input_hit_byte(const GuiCtx *ctx, const char *utf8, int16_t target_x,
                               uint8_t font_size)
{
    if (!utf8 || target_x <= 0) return 0;
    if (ctx->font_backend && ctx->font_backend->hit_byte) {
        return ctx->font_backend->hit_byte(ctx->font_backend->user, utf8, target_x, font_size);
    }
    uint16_t len = cstr_len_cap(utf8, 0xFFFEu);
    if (ctx->font) {
        int32_t cur_x = 0;
        uint16_t i = 0;
        while (i < len) {
            uint16_t nxt = utf8_next(utf8, len, i);
            uint8_t ch = (uint8_t)utf8[i];
            uint16_t adv = ctx->font->max_width;
            if (ch >= ctx->font->first_code && ch <= ctx->font->last_code) {
                adv = ctx->font->adv[ch - ctx->font->first_code];
            }
            if (target_x < cur_x + (int32_t)adv / 2) return i;
            cur_x += adv;
            i = nxt;
        }
        return len;
    }
    uint16_t approx = (uint16_t)(target_x / 8);
    return approx > len ? len : approx;
}

static void input_sync_scroll(const GuiCtx *ctx, const GuiNode *n, GuiInputSlot *slot)
{
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    if (inner_w <= 4) return;
    int16_t cx = input_caret_x(ctx, slot->buf, slot->caret, st.font_size);
    if (cx - slot->scroll_x < 0) slot->scroll_x = cx;
    if (cx - slot->scroll_x > inner_w - 4) slot->scroll_x = (int16_t)(cx - (inner_w - 4));
    if (slot->scroll_x < 0) slot->scroll_x = 0;
}

static void slot_delete_range(GuiInputSlot *slot, uint16_t a, uint16_t b)
{
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    if (b > slot->len) b = slot->len;
    if (a >= b) return;
    uint16_t tail = (uint16_t)(slot->len - b);
    bytes_move(slot->buf + a, slot->buf + b, (uint16_t)(tail + 1));
    slot->len = (uint16_t)(slot->len - (b - a));
    slot->caret = a;
    slot->sel_anchor = a;
}

static bool scroll_node_by(GuiCtx *ctx, GuiIdx idx, int16_t dx, int16_t dy)
{
    if (!node_alive(ctx, idx)) return false;
    GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return false;
    if (st.overflow != OVERFLOW_SCROLL && st.overflow != OVERFLOW_AUTO) return false;

    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;
    int16_t max_sx = (n->content_w > inner_w) ? (int16_t)(n->content_w - inner_w) : 0;
    int16_t max_sy = (n->content_h > inner_h) ? (int16_t)(n->content_h - inner_h) : 0;

    int32_t nsx = (int32_t)n->scroll_x + dx;
    int32_t nsy = (int32_t)n->scroll_y + dy;
    if (nsx < 0) nsx = 0;
    if (nsx > max_sx) nsx = max_sx;
    if (nsy < 0) nsy = 0;
    if (nsy > max_sy) nsy = max_sy;

    if (nsx == n->scroll_x && nsy == n->scroll_y) return false;
    n->scroll_x = (int16_t)nsx;
    n->scroll_y = (int16_t)nsy;
    egui_layout_subtree(ctx, idx);
    egui_invalidate_node(ctx, idx);
    return true;
}

static GuiIdx find_first_scrollable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return EGUI_NULL_IDX;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return EGUI_NULL_IDX;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if (st.display == 1) return EGUI_NULL_IDX;
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if ((st.overflow == OVERFLOW_SCROLL || st.overflow == OVERFLOW_AUTO) &&
        n->content_h > inner_h) {
        return idx;
    }
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        GuiIdx found = find_first_scrollable(ctx, c);
        if (found != EGUI_NULL_IDX) return found;
    }
    return EGUI_NULL_IDX;
}
#endif

static void activate_toggle_or_radio(GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return;
    GuiNode *n = &ctx->nodes[idx];
    if (n->tag == TAG_CHECKBOX || n->tag == TAG_SWITCH) {
        egui_toggle_state(ctx, idx, ST_CHECKED);
    } else if (n->tag == TAG_RADIO) {
        if (n->parent != EGUI_NULL_IDX && node_alive(ctx, n->parent)) {
            for (GuiIdx sib = ctx->nodes[n->parent].first_child; sib != EGUI_NULL_IDX;
                 sib = ctx->nodes[sib].next_sibling) {
                if (sib != idx && ctx->nodes[sib].tag == TAG_RADIO) {
                    egui_set_state(ctx, sib, ST_CHECKED, false);
                }
            }
        }
        egui_set_state(ctx, idx, ST_CHECKED, true);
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
            /* focus follows the finger on touch devices */
            if (hit != EGUI_NULL_IDX && is_interactive_tag(ctx->nodes[hit].tag)) {
                set_focus(ctx, hit);
            }
#if EGUI_DESKTOP
            if (hit != EGUI_NULL_IDX && ctx->nodes[hit].tag == TAG_INPUT) {
                GuiInputSlot *slot = get_input_slot(ctx, hit);
                if (slot) {
                    const GuiNode *in = &ctx->nodes[hit];
                    CssComputed st;
                    egui_resolve_style(ctx, in, &st);
                    int16_t inset = (int16_t)(st.pad + st.border_w);
                    int16_t rel_x = (int16_t)(x - (in->x + inset) + slot->scroll_x);
                    uint16_t pos = input_hit_byte(ctx, slot->buf, rel_x, st.font_size);
                    slot->caret = pos;
                    slot->sel_anchor = pos;
                    ctx->ime_comp[0] = '\0';
                    input_sync_scroll(ctx, in, slot);
                    egui_invalidate_node(ctx, hit);
                }
            }
#endif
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
        !(ctx->nodes[target].state & ST_DISABLED) && hit == target) {
        activate_toggle_or_radio(ctx, target);
        if (ctx->nodes[target].on_click) ctx->nodes[target].on_click(target, ctx->user_data);
    }
}

static bool is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (!is_interactive_tag(n->tag)) return false;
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
#if EGUI_DESKTOP
    if (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN) {
        if (!pressed) return;
        GuiIdx sc = EGUI_NULL_IDX;
        for (GuiIdx cur = ctx->focused_node; cur != EGUI_NULL_IDX && node_alive(ctx, cur);
             cur = ctx->nodes[cur].parent) {
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[cur], &cst);
            if (cst.overflow == OVERFLOW_SCROLL || cst.overflow == OVERFLOW_AUTO) {
                sc = cur;
                break;
            }
        }
        if (sc == EGUI_NULL_IDX) sc = find_first_scrollable(ctx, ctx->root);
        if (sc != EGUI_NULL_IDX) {
            int16_t step = (int16_t)(ctx->nodes[sc].h * 3 / 4);
            if (step < 40) step = 40;
            scroll_node_by(ctx, sc, 0, (key == EGUI_KEY_PAGE_DOWN) ? step : (int16_t)(-step));
        }
        return;
    }
#endif
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !is_focusable(ctx, f)) return;
#if EGUI_DESKTOP
    if (ctx->nodes[f].tag == TAG_INPUT) {
        if (!pressed) return;
        GuiInputSlot *slot = get_input_slot(ctx, f);
        if (!slot) return;
        bool changed = false;
        switch (key) {
        case EGUI_KEY_BACKSPACE:
            ctx->ime_comp[0] = '\0';
            if (slot->caret != slot->sel_anchor) {
                slot_delete_range(slot, slot->caret, slot->sel_anchor);
                changed = true;
            } else if (slot->caret > 0) {
                uint16_t prev = utf8_prev(slot->buf, slot->caret);
                slot_delete_range(slot, prev, slot->caret);
                changed = true;
            }
            break;
        case EGUI_KEY_DELETE:
            ctx->ime_comp[0] = '\0';
            if (slot->caret != slot->sel_anchor) {
                slot_delete_range(slot, slot->caret, slot->sel_anchor);
                changed = true;
            } else if (slot->caret < slot->len) {
                uint16_t nxt = utf8_next(slot->buf, slot->len, slot->caret);
                slot_delete_range(slot, slot->caret, nxt);
                changed = true;
            }
            break;
        case EGUI_KEY_LEFT:
            ctx->ime_comp[0] = '\0';
            if (slot->caret != slot->sel_anchor) {
                slot->caret = (slot->caret < slot->sel_anchor) ? slot->caret : slot->sel_anchor;
            } else if (slot->caret > 0) {
                slot->caret = utf8_prev(slot->buf, slot->caret);
            }
            slot->sel_anchor = slot->caret;
            break;
        case EGUI_KEY_RIGHT:
            ctx->ime_comp[0] = '\0';
            if (slot->caret != slot->sel_anchor) {
                slot->caret = (slot->caret > slot->sel_anchor) ? slot->caret : slot->sel_anchor;
            } else if (slot->caret < slot->len) {
                slot->caret = utf8_next(slot->buf, slot->len, slot->caret);
            }
            slot->sel_anchor = slot->caret;
            break;
        case EGUI_KEY_HOME:
            ctx->ime_comp[0] = '\0';
            slot->caret = 0;
            slot->sel_anchor = 0;
            break;
        case EGUI_KEY_END:
            ctx->ime_comp[0] = '\0';
            slot->caret = slot->len;
            slot->sel_anchor = slot->len;
            break;
        case EGUI_KEY_SELECT_ALL:
            ctx->ime_comp[0] = '\0';
            slot->sel_anchor = 0;
            slot->caret = slot->len;
            break;
        case EGUI_KEY_ENTER:
            ctx->ime_comp[0] = '\0';
            if (slot->on_submit) slot->on_submit(f, slot->buf, ctx->user_data);
            return;
        default:
            return;
        }
        input_sync_scroll(ctx, &ctx->nodes[f], slot);
        egui_invalidate_node(ctx, f);
        if (changed && slot->on_change) slot->on_change(f, slot->buf, ctx->user_data);
        return;
    }
#endif
    if (key != EGUI_KEY_ENTER && key != EGUI_KEY_SPACE) return;
    if (pressed) {
        if (!(ctx->nodes[f].state & ST_PRESSED)) {
            ctx->nodes[f].state |= ST_PRESSED;
            egui_invalidate_node(ctx, f);
        }
    } else if (ctx->nodes[f].state & ST_PRESSED) {
        ctx->nodes[f].state &= (uint8_t)~ST_PRESSED;
        egui_invalidate_node(ctx, f);
        activate_toggle_or_radio(ctx, f);
        if (ctx->nodes[f].on_click) ctx->nodes[f].on_click(f, ctx->user_data);
    }
}

#if EGUI_DESKTOP
void egui_input_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dx, int16_t dy)
{
    if (ctx->root == EGUI_NULL_IDX || (dx == 0 && dy == 0)) return;
    GuiIdx cur = egui_hit_test(ctx, x, y);
    while (cur != EGUI_NULL_IDX && node_alive(ctx, cur)) {
        if (scroll_node_by(ctx, cur, dx, dy)) return;
        cur = ctx->nodes[cur].parent;
    }
}

bool egui_input_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap, const char *placeholder)
{
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_INPUT || !buf || cap == 0) {
        return false;
    }
    GuiNode *n = &ctx->nodes[idx];
    GuiIdx slot_idx = n->input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) {
        for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
            if (ctx->inputs[i].node == EGUI_NULL_IDX) {
                slot_idx = i;
                break;
            }
        }
    }
    if (slot_idx >= EGUI_MAX_INPUTS) return false;

    uint16_t len = cstr_len_cap(buf, (uint16_t)(cap - 1));
    buf[len] = '\0';
    GuiInputSlot *slot = &ctx->inputs[slot_idx];
    slot->node = idx;
    slot->buf = buf;
    slot->cap = cap;
    slot->len = len;
    slot->caret = len;
    slot->sel_anchor = len;
    slot->scroll_x = 0;
    slot->placeholder = placeholder;
    n->input_slot = slot_idx;
    n->text = buf;
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_input_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, const char *text, void *user),
                              void (*on_submit)(GuiIdx node, const char *text, void *user))
{
    GuiInputSlot *slot = get_input_slot(ctx, idx);
    if (!slot) return;
    slot->on_change = on_change;
    slot->on_submit = on_submit;
}

void egui_input_text(GuiCtx *ctx, const char *utf8)
{
    if (!utf8 || !utf8[0]) return;
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !is_focusable(ctx, f) || ctx->nodes[f].tag != TAG_INPUT) return;
    GuiInputSlot *slot = get_input_slot(ctx, f);
    if (!slot) return;

    ctx->ime_comp[0] = '\0';
    if (slot->caret != slot->sel_anchor) slot_delete_range(slot, slot->caret, slot->sel_anchor);

    uint16_t avail = (uint16_t)((slot->cap - 1 > slot->len) ? (slot->cap - 1 - slot->len) : 0);
    uint16_t src_len = cstr_len_cap(utf8, avail);
    if (utf8[src_len] != '\0') {
        while (src_len > 0 && utf8_is_cont((uint8_t)utf8[src_len])) src_len--;
    }
    if (src_len == 0) return;

    uint16_t tail = (uint16_t)(slot->len - slot->caret);
    bytes_move(slot->buf + slot->caret + src_len, slot->buf + slot->caret, (uint16_t)(tail + 1));
    bytes_copy(slot->buf + slot->caret, utf8, src_len);
    slot->len = (uint16_t)(slot->len + src_len);
    slot->caret = (uint16_t)(slot->caret + src_len);
    slot->sel_anchor = slot->caret;

    input_sync_scroll(ctx, &ctx->nodes[f], slot);
    egui_invalidate_node(ctx, f);
    if (slot->on_change) slot->on_change(f, slot->buf, ctx->user_data);
}

void egui_input_set_composition(GuiCtx *ctx, const char *utf8)
{
    uint16_t max_len = (uint16_t)(sizeof(ctx->ime_comp) - 1);
    uint16_t n = cstr_len_cap(utf8, max_len);
    if (utf8 && utf8[n] != '\0') {
        while (n > 0 && utf8_is_cont((uint8_t)utf8[n])) n--;
    }
    if (n > 0) bytes_copy(ctx->ime_comp, utf8, n);
    ctx->ime_comp[n] = '\0';
    if (ctx->focused_node != EGUI_NULL_IDX && node_alive(ctx, ctx->focused_node) &&
        ctx->nodes[ctx->focused_node].tag == TAG_INPUT) {
        egui_invalidate_node(ctx, ctx->focused_node);
    }
}

bool egui_input_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end)
{
    if (!node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_INPUT) return false;
    GuiIdx slot_idx = ctx->nodes[idx].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return false;
    const GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != idx || slot->caret == slot->sel_anchor) return false;
    uint16_t a = slot->sel_anchor < slot->caret ? slot->sel_anchor : slot->caret;
    uint16_t b = slot->sel_anchor > slot->caret ? slot->sel_anchor : slot->caret;
    if (start) *start = a;
    if (end) *end = b;
    return true;
}

bool egui_input_get_ime_rect(const GuiCtx *ctx, GuiRect *out)
{
    if (!out) return false;
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !node_alive(ctx, f) || ctx->nodes[f].tag != TAG_INPUT) return false;
    GuiIdx slot_idx = ctx->nodes[f].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return false;
    const GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != f || !slot->buf) return false;

    const GuiNode *n = &ctx->nodes[f];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t cx = input_caret_x(ctx, slot->buf, slot->caret, st.font_size);
    int16_t x1 = (int16_t)(n->x + inset + cx - slot->scroll_x);
    int16_t y1 = (int16_t)(n->y + (n->h - lh) / 2);
    out->x1 = x1;
    out->y1 = y1;
    out->x2 = (int16_t)(x1 + 2);
    out->y2 = (int16_t)(y1 + lh);
    return true;
}
#endif