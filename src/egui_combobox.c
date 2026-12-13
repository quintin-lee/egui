/*
 * egui_combobox.c - editable & filterable combobox dropdown widget (TAG_COMBOBOX).
 */
#include "egui_internal.h"

static GuiColor combo_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static uint16_t combo_len_cap(const char *s, uint16_t max_len)
{
    if (!s) return 0u;
    uint16_t n = 0u;
    while (n < max_len && s[n]) n++;
    return n;
}

static void combo_copy(char *dst, const char *src, uint16_t n)
{
    for (uint16_t i = 0u; i < n; i++) dst[i] = src[i];
}

static void combo_move(char *dst, const char *src, uint16_t n)
{
    if (dst == src || n == 0u) return;
    if (dst < src) {
        for (uint16_t i = 0u; i < n; i++) dst[i] = src[i];
    } else {
        for (uint16_t i = n; i > 0u; i--) dst[i - 1u] = src[i - 1u];
    }
}

static char combo_tolower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool combo_contains_ci(const char *hay, const char *needle)
{
    if (!needle || !needle[0]) return true;
    if (!hay || !hay[0]) return false;
    for (uint16_t i = 0u; hay[i]; i++) {
        uint16_t j = 0u;
        while (needle[j] && hay[i + j] &&
               combo_tolower(hay[i + j]) == combo_tolower(needle[j])) {
            j++;
        }
        if (!needle[j]) return true;
    }
    return false;
}

static bool combo_str_eq(const char *a, const char *b)
{
    if (!a) a = "";
    if (!b) b = "";
    uint16_t i = 0u;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return false;
        i++;
    }
    return a[i] == b[i];
}

static void combo_reset_slot(GuiComboboxSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->buf = (char *)0;
    s->cap = 0u;
    s->len = 0u;
    s->caret = 0u;
    s->scroll_x = 0;
    s->placeholder = (const char *)0;
    s->items = (const char *const *)0;
    s->item_count = 0u;
    s->selected = -1;
    s->last_valid = -1;
    s->hover_vis = -1;
    s->scroll_item = 0u;
    s->flags = EGUI_COMBO_OPEN_ON_TYPE;
    s->on_select = (void (*)(GuiIdx, uint16_t, const char *, void *))0;
    s->on_change = (void (*)(GuiIdx, const char *, void *))0;
}

static GuiComboboxSlot *find_combo_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) {
        return (GuiComboboxSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
        if (ctx->comboboxes[i].node == idx) return &ctx->comboboxes[i];
    }
    return (GuiComboboxSlot *)0;
}

static const GuiComboboxSlot *find_combo_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) {
        return (const GuiComboboxSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
        if (ctx->comboboxes[i].node == idx) return &ctx->comboboxes[i];
    }
    return (const GuiComboboxSlot *)0;
}

static int16_t combo_arrow_x1(const GuiNode *n, const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t aw = EGUI_DESKTOP ? 24 : 20;
    int16_t ax1 = (int16_t)(n->x + n->w - 1 - inset - aw);
    if (ax1 < (int16_t)(n->x + inset)) ax1 = (int16_t)(n->x + inset);
    return ax1;
}

static void combo_sync_scroll(const GuiCtx *ctx, const GuiNode *n, GuiComboboxSlot *s)
{
    if (!s || !s->buf) return;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t text_x1 = (int16_t)(n->x + inset);
    int16_t text_x2 = (int16_t)(combo_arrow_x1(n, &st) - 2);
    int16_t inner_w = (int16_t)(text_x2 - text_x1 + 1);
    if (inner_w <= 4) return;
    int16_t cx = egui__caret_x(ctx, s->buf, s->caret, st.font_size);
    if (cx - s->scroll_x < 0) s->scroll_x = cx;
    if (cx - s->scroll_x > inner_w - 4) s->scroll_x = (int16_t)(cx - (inner_w - 4));
    if (s->scroll_x < 0) s->scroll_x = 0;
}

static bool combo_write_buf(GuiComboboxSlot *s, const char *text)
{
    if (!s || !s->buf || s->cap == 0u) return false;
    if (!text) text = "";
    if (combo_str_eq(s->buf, text)) {
        s->len = combo_len_cap(s->buf, (uint16_t)(s->cap - 1u));
        s->caret = s->len;
        return false;
    }
    uint16_t n = combo_len_cap(text, (uint16_t)(s->cap - 1u));
    if (n > 0u) combo_copy(s->buf, text, n);
    s->buf[n] = '\0';
    s->len = n;
    s->caret = n;
    return true;
}

static void combo_commit_orig_item(GuiCtx *ctx, GuiIdx idx, GuiComboboxSlot *s, uint16_t orig_idx)
{
    if (!s || !s->items || orig_idx >= s->item_count) {
        egui_combobox_close(ctx);
        return;
    }
    const char *label = s->items[orig_idx] ? s->items[orig_idx] : "";
    bool text_changed = combo_write_buf(s, label);
    s->selected = (int32_t)orig_idx;
    s->last_valid = (int32_t)orig_idx;
    s->scroll_item = 0u;
    combo_sync_scroll(ctx, &ctx->nodes[idx], s);
    egui_combobox_close(ctx);
    egui_invalidate_node(ctx, idx);
    if (text_changed && s->on_change) s->on_change(idx, s->buf ? s->buf : "", ctx->user_data);
    if (s->on_select) s->on_select(idx, orig_idx, label, ctx->user_data);
}

static void combo_ensure_vis_in_view(GuiComboboxSlot *s, uint16_t fcnt)
{
    if (!s || fcnt == 0u) {
        if (s) {
            s->hover_vis = -1;
            s->scroll_item = 0u;
        }
        return;
    }
    if (s->hover_vis < 0) s->hover_vis = 0;
    if (s->hover_vis >= (int16_t)fcnt) s->hover_vis = (int16_t)(fcnt - 1u);
    uint16_t max_vis = (fcnt > EGUI_COMBO_MAX_VISIBLE) ? (uint16_t)EGUI_COMBO_MAX_VISIBLE : fcnt;
    if (s->scroll_item > fcnt - max_vis) s->scroll_item = (uint16_t)(fcnt - max_vis);
    if ((uint16_t)s->hover_vis < s->scroll_item) s->scroll_item = (uint16_t)s->hover_vis;
    if ((uint16_t)s->hover_vis >= (uint16_t)(s->scroll_item + max_vis)) {
        s->scroll_item = (uint16_t)((uint16_t)s->hover_vis - max_vis + 1u);
    }
}

static void combo_enforce_strict(GuiCtx *ctx, GuiIdx idx, GuiComboboxSlot *s)
{
    if (!s || (s->flags & EGUI_COMBO_STRICT) == 0u || !s->buf) return;
    if (s->selected >= 0 && (uint32_t)s->selected < s->item_count && s->items) {
        const char *cur_item = s->items[s->selected] ? s->items[s->selected] : "";
        if (combo_str_eq(s->buf, cur_item)) return;
    }
    int32_t first = egui_combobox_filtered_item(ctx, idx, 0u);
    if (first >= 0) {
        combo_commit_orig_item(ctx, idx, s, (uint16_t)first);
        return;
    }
    const char *restore = "";
    int32_t fallback = (s->selected >= 0) ? s->selected : s->last_valid;
    if (fallback >= 0 && (uint32_t)fallback < s->item_count && s->items && s->items[fallback]) {
        restore = s->items[fallback];
        s->selected = fallback;
    } else {
        s->selected = -1;
    }
    if (combo_write_buf(s, restore)) {
        combo_sync_scroll(ctx, &ctx->nodes[idx], s);
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, s->buf, ctx->user_data);
    }
}

void egui__combobox_init(GuiCtx *ctx)
{
    ctx->open_combo = EGUI_NULL_IDX;
    for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) combo_reset_slot(&ctx->comboboxes[i]);
}

void egui__combobox_free(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->open_combo == idx) ctx->open_combo = EGUI_NULL_IDX;
    for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
        if (ctx->comboboxes[i].node == idx) combo_reset_slot(&ctx->comboboxes[i]);
    }
}

bool egui__combobox_has_popup(const GuiCtx *ctx)
{
    return ctx && ctx->open_combo != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_combo) &&
           ctx->nodes[ctx->open_combo].tag == TAG_COMBOBOX;
}

static int16_t combo_popup_row_at(GuiRect pr, int16_t ih, uint16_t vis_cnt, int16_t y)
{
    if (ih <= 0 || vis_cnt == 0u) return -1;
    int32_t rel = (int32_t)y - (pr.y1 + 4);
    if (rel < 0) return -1;
    int32_t row = rel / ih;
    if (row < 0 || row >= (int32_t)vis_cnt) return -1;
    return (int16_t)row;
}

bool egui__combobox_popup_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (!egui__combobox_has_popup(ctx)) return false;
    GuiIdx open = ctx->open_combo;
    GuiComboboxSlot *s = find_combo_slot(ctx, open);
    if (!s) {
        egui_combobox_close(ctx);
        return false;
    }

    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    bool has_pr = egui_combobox_popup_rect(ctx, open, &pr, &ih, &vis);
    bool in_popup = has_pr && egui__pt_in_rect(pr, x, y);

    if (pressed) {
        if (!ctx->touch_active) {
            if (in_popup) {
                ctx->touch_active = true;
                ctx->touch_node = open;
                int16_t row = combo_popup_row_at(pr, ih, vis, y);
                s->hover_vis = (row >= 0) ? (int16_t)(s->scroll_item + (uint16_t)row) : -1;
                egui_invalidate(ctx, pr);
                return true;
            }
            const GuiNode *n = &ctx->nodes[open];
            GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
            if (egui__pt_in_rect(nb, x, y)) {
                CssComputed st;
                egui_resolve_style(ctx, n, &st);
                int16_t ax1 = combo_arrow_x1(n, &st);
                if (x >= ax1 || (s->flags & EGUI_COMBO_READONLY) != 0u) {
                    egui_combobox_close(ctx);
                    ctx->touch_active = true;
                    ctx->touch_node = EGUI_NULL_IDX;
                    return true;
                }
                egui__set_focus(ctx, open);
                egui__combobox_touch_down(ctx, open, x, y);
                ctx->touch_active = true;
                ctx->touch_node = open;
                return true;
            }
            combo_enforce_strict(ctx, open, s);
            egui_combobox_close(ctx);
            ctx->touch_active = true;
            ctx->touch_node = EGUI_NULL_IDX;
            return true;
        }
        if (ctx->touch_node == open && in_popup) {
            int16_t row = combo_popup_row_at(pr, ih, vis, y);
            int16_t nv = (row >= 0) ? (int16_t)(s->scroll_item + (uint16_t)row) : -1;
            if (nv != s->hover_vis) {
                s->hover_vis = nv;
                egui_invalidate(ctx, pr);
            }
        }
        return true;
    }

    bool release_on_popup = (ctx->touch_node == open && in_popup);
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    if (release_on_popup) {
        int16_t row = combo_popup_row_at(pr, ih, vis, y);
        if (row >= 0) {
            uint16_t vis_i = (uint16_t)(s->scroll_item + (uint16_t)row);
            int32_t orig = egui_combobox_filtered_item(ctx, open, vis_i);
            if (orig >= 0) combo_commit_orig_item(ctx, open, s, (uint16_t)orig);
        }
    }
    return true;
}

bool egui__combobox_popup_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (!egui__combobox_has_popup(ctx)) return false;
    GuiIdx open = ctx->open_combo;
    GuiComboboxSlot *s = find_combo_slot(ctx, open);
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    if (s && egui_combobox_popup_rect(ctx, open, &pr, &ih, &vis) && egui__pt_in_rect(pr, x, y)) {
        int16_t row = combo_popup_row_at(pr, ih, vis, y);
        int16_t nv = (row >= 0) ? (int16_t)(s->scroll_item + (uint16_t)row) : -1;
        if (nv != s->hover_vis) {
            s->hover_vis = nv;
            egui_invalidate(ctx, pr);
        }
        return true;
    }
    if (s && s->hover_vis != -1 && egui_combobox_popup_rect(ctx, open, &pr, &ih, &vis)) {
        s->hover_vis = -1;
        egui_invalidate(ctx, pr);
    }
    return false;
}

bool egui__combobox_popup_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy)
{
    if (!egui__combobox_has_popup(ctx) || dy == 0) return false;
    GuiIdx open = ctx->open_combo;
    GuiComboboxSlot *s = find_combo_slot(ctx, open);
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    if (!s || !egui_combobox_popup_rect(ctx, open, &pr, &ih, &vis) || !egui__pt_in_rect(pr, x, y)) {
        return false;
    }
    uint16_t fcnt = egui_combobox_filtered_count(ctx, open);
    if (fcnt <= vis) return true;
    int32_t max_s = (int32_t)(fcnt - vis);
    int32_t delta = (dy > 0) ? 1 : -1;
    int32_t nxt = (int32_t)s->scroll_item + delta;
    if (nxt < 0) nxt = 0;
    if (nxt > max_s) nxt = max_s;
    if ((uint16_t)nxt != s->scroll_item) {
        s->scroll_item = (uint16_t)nxt;
        egui_invalidate(ctx, pr);
    }
    return true;
}

void egui__combobox_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)y;
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s) return;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t ax1 = combo_arrow_x1(n, &st);
    if (x >= ax1 || (s->flags & EGUI_COMBO_READONLY) != 0u) {
        if (ctx->open_combo == idx) egui_combobox_close(ctx);
        else egui_combobox_open(ctx, idx);
        return;
    }
    if (s->buf) {
        int16_t inset = (int16_t)(st.pad + st.border_w);
        int16_t rel_x = (int16_t)(x - (n->x + inset) + s->scroll_x);
        s->caret = egui__hit_byte(ctx, s->buf, s->len, rel_x, st.font_size);
        combo_sync_scroll(ctx, n, s);
        egui_invalidate_node(ctx, idx);
    }
}

void egui__combobox_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s) return;
    bool ro = (s->flags & EGUI_COMBO_READONLY) != 0u;
    uint16_t fcnt = egui_combobox_filtered_count(ctx, idx);

    if (key == EGUI_KEY_DOWN || key == EGUI_KEY_UP) {
        if (fcnt == 0u) return;
        if (ctx->open_combo != idx) {
            egui_combobox_open(ctx, idx);
        }
        int32_t cur = s->hover_vis;
        if (cur < 0) cur = (key == EGUI_KEY_DOWN) ? 0 : (int32_t)fcnt - 1;
        else cur += (key == EGUI_KEY_DOWN) ? 1 : -1;
        if (cur < 0) cur = 0;
        if (cur >= (int32_t)fcnt) cur = (int32_t)fcnt - 1;
        s->hover_vis = (int16_t)cur;
        combo_ensure_vis_in_view(s, fcnt);
        GuiRect pr;
        if (egui_combobox_popup_rect(ctx, idx, &pr, (int16_t *)0, (uint16_t *)0)) {
            egui_invalidate(ctx, pr);
        }
        egui_invalidate_node(ctx, idx);
        return;
    }

    if (key == EGUI_KEY_ENTER) {
        if (ctx->open_combo == idx && fcnt > 0u) {
            uint16_t pick_vis = (s->hover_vis >= 0 && (uint16_t)s->hover_vis < fcnt)
                                    ? (uint16_t)s->hover_vis
                                    : 0u;
            int32_t orig = egui_combobox_filtered_item(ctx, idx, pick_vis);
            if (orig >= 0) combo_commit_orig_item(ctx, idx, s, (uint16_t)orig);
        } else {
            combo_enforce_strict(ctx, idx, s);
        }
        return;
    }

    if (!s->buf) return;
    bool changed = false;
    if (key == EGUI_KEY_BACKSPACE) {
        if (ro || s->caret == 0u) return;
        uint16_t prev = egui__utf8_prev(s->buf, s->caret);
        uint16_t tail = (uint16_t)(s->len - s->caret);
        combo_move(s->buf + prev, s->buf + s->caret, (uint16_t)(tail + 1u));
        s->len = (uint16_t)(s->len - (s->caret - prev));
        s->caret = prev;
        changed = true;
    } else if (key == EGUI_KEY_DELETE) {
        if (ro || s->caret >= s->len) return;
        uint16_t nxt = egui__utf8_next(s->buf, s->len, s->caret);
        uint16_t tail = (uint16_t)(s->len - nxt);
        combo_move(s->buf + s->caret, s->buf + nxt, (uint16_t)(tail + 1u));
        s->len = (uint16_t)(s->len - (nxt - s->caret));
        changed = true;
    } else if (key == EGUI_KEY_LEFT) {
        if (s->caret > 0u) s->caret = egui__utf8_prev(s->buf, s->caret);
    } else if (key == EGUI_KEY_RIGHT) {
        if (s->caret < s->len) s->caret = egui__utf8_next(s->buf, s->len, s->caret);
    } else if (key == EGUI_KEY_HOME) {
        s->caret = 0u;
    } else if (key == EGUI_KEY_END) {
        s->caret = s->len;
    } else {
        return;
    }

    if (changed) {
        s->selected = -1;
        s->scroll_item = 0u;
        uint16_t new_cnt = egui_combobox_filtered_count(ctx, idx);
        s->hover_vis = (new_cnt > 0u) ? 0 : -1;
        if ((s->flags & EGUI_COMBO_OPEN_ON_TYPE) != 0u) {
            if (new_cnt > 0u) egui_combobox_open(ctx, idx);
            else if (ctx->open_combo == idx) egui_combobox_close(ctx);
        }
    }
    combo_sync_scroll(ctx, &ctx->nodes[idx], s);
    egui_invalidate_node(ctx, idx);
    if (changed && s->on_change) s->on_change(idx, s->buf, ctx->user_data);
}

void egui__combobox_text(GuiCtx *ctx, GuiIdx idx, const char *utf8)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || !s->buf || !utf8 || !utf8[0] || (s->flags & EGUI_COMBO_READONLY) != 0u) return;

    uint16_t avail = (s->cap > 1u && s->cap - 1u > s->len) ? (uint16_t)(s->cap - 1u - s->len) : 0u;
    uint16_t src_len = combo_len_cap(utf8, avail);
    if (utf8[src_len] != '\0') {
        while (src_len > 0u && (((uint8_t)utf8[src_len] & 0xC0u) == 0x80u)) src_len--;
    }
    if (src_len == 0u) return;

    uint16_t tail = (uint16_t)(s->len - s->caret);
    combo_move(s->buf + s->caret + src_len, s->buf + s->caret, (uint16_t)(tail + 1u));
    combo_copy(s->buf + s->caret, utf8, src_len);
    s->len = (uint16_t)(s->len + src_len);
    s->caret = (uint16_t)(s->caret + src_len);
    s->selected = -1;
    s->scroll_item = 0u;

    uint16_t new_cnt = egui_combobox_filtered_count(ctx, idx);
    s->hover_vis = (new_cnt > 0u) ? 0 : -1;
    if ((s->flags & EGUI_COMBO_OPEN_ON_TYPE) != 0u) {
        if (new_cnt > 0u) egui_combobox_open(ctx, idx);
        else if (ctx->open_combo == idx) egui_combobox_close(ctx);
    }

    combo_sync_scroll(ctx, &ctx->nodes[idx], s);
    egui_invalidate_node(ctx, idx);
    if (s->on_change) s->on_change(idx, s->buf, ctx->user_data);
}

GuiCursor egui__combobox_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    if (!s || (s->flags & EGUI_COMBO_READONLY) != 0u) return EGUI_CURSOR_POINTER;
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    int16_t ax1 = combo_arrow_x1(&ctx->nodes[idx], &st);
    return (ctx->pointer_x >= ax1) ? EGUI_CURSOR_POINTER : EGUI_CURSOR_TEXT;
}

#if EGUI_DESKTOP
bool egui__combobox_ime_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out)
{
    if (!out) return false;
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    if (!s || !s->buf) return false;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t cx = egui__caret_x(ctx, s->buf, s->caret, st.font_size);
    int16_t x1 = (int16_t)(n->x + inset + cx - s->scroll_x);
    int16_t y1 = (int16_t)(n->y + (n->h - lh) / 2);
    out->x1 = x1;
    out->y1 = y1;
    out->x2 = (int16_t)(x1 + 2);
    out->y2 = (int16_t)(y1 + lh);
    return true;
}
#endif

void egui__combobox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    GuiColor bg = st->has_bg ? st->bg_color : combo_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor bd = st->border_w ? st->border_color : combo_col(0xFF94A3B8u, 0x8C71u);
    if (n->state & ST_FOCUSED) bd = combo_col(0xFF2563EBu, 0x231Fu);

    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad,
                           st->border_w ? st->border_w : 1u, bd);

    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t ax1 = combo_arrow_x1(n, st);

    GuiRect text_box = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                         (int16_t)(ax1 - 2), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect tclip;
    if (text_box.x2 >= text_box.x1 && egui__rect_intersect(text_box, *clip, &tclip)) {
        GuiColor fg = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : combo_col(0xFF0F172Au, 0x0841u);
        GuiColor ph_c = combo_col(0xFF94A3B8u, 0x94B2u);
        int16_t lh = egui_font_line_height(ctx, st->font_size);
        int16_t pen_y = (int16_t)(n->y + (n->h - lh) / 2);
        int16_t sx = s ? s->scroll_x : 0;
        if (s && s->buf && s->len > 0u) {
            egui__paint_str_at(ctx, buf, stride, tile, &tclip,
                               (int16_t)(text_box.x1 - sx), pen_y,
                               s->buf, st->font_size, fg);
        } else if (s && s->placeholder && s->placeholder[0]) {
            egui__paint_str_at(ctx, buf, stride, tile, &tclip,
                               text_box.x1, pen_y,
                               s->placeholder, st->font_size, ph_c);
        }
        if ((n->state & ST_FOCUSED) != 0u && s && (s->flags & EGUI_COMBO_READONLY) == 0u) {
            int16_t cx_rel = (s->buf && s->caret > 0u)
                                 ? egui__caret_x(ctx, s->buf, s->caret, st->font_size)
                                 : 0;
            int16_t cx = (int16_t)(text_box.x1 + cx_rel - sx);
            GuiRect caret_r = { cx, pen_y, (int16_t)(cx + 1), (int16_t)(pen_y + lh - 1) };
            egui_draw_rect(buf, stride, tile, &tclip, caret_r, fg);
        }
    }

    int16_t div_x = (int16_t)(ax1 - 1);
    if (div_x > n->x + inset && n->h > 8) {
        egui_draw_line(buf, stride, tile, clip, div_x, (int16_t)(n->y + 4),
                       div_x, (int16_t)(n->y + n->h - 5), 1u,
                       combo_col(0xFFE2E8F0u, 0xDEFBu));
    }

    int16_t acx = (int16_t)((ax1 + n->x + n->w - 1 - inset) / 2);
    int16_t acy = (int16_t)(n->y + n->h / 2);
    GuiColor chev_c = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : combo_col(0xFF475569u, 0x5AEBu);
    if (ctx->open_combo == idx) {
        egui_draw_line(buf, stride, tile, clip, (int16_t)(acx - 4), (int16_t)(acy + 2),
                       acx, (int16_t)(acy - 2), 2u, chev_c);
        egui_draw_line(buf, stride, tile, clip, acx, (int16_t)(acy - 2),
                       (int16_t)(acx + 4), (int16_t)(acy + 2), 2u, chev_c);
    } else {
        egui_draw_line(buf, stride, tile, clip, (int16_t)(acx - 4), (int16_t)(acy - 2),
                       acx, (int16_t)(acy + 2), 2u, chev_c);
        egui_draw_line(buf, stride, tile, clip, acx, (int16_t)(acy + 2),
                       (int16_t)(acx + 4), (int16_t)(acy - 2), 2u, chev_c);
    }
}

void egui__combobox_paint_popup(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui__combobox_has_popup(ctx)) return;
    GuiIdx idx = ctx->open_combo;
    GuiRect pr;
    int16_t ih = 0;
    uint16_t vis = 0u;
    if (!egui_combobox_popup_rect(ctx, idx, &pr, &ih, &vis) || vis == 0u) return;

    GuiRect pclip;
    if (!egui__rect_intersect(pr, tile, &pclip)) return;
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    if (!s || !s->items) return;

    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    GuiColor bg = st.has_bg ? st.bg_color : combo_col(0xFFFFFFFFu, 0xFFFFu);
#if EGUI_COLOR_DEPTH == 32
    if (((bg >> 24) & 0xFFu) < 240u) bg |= 0xFF000000u;
#endif
    GuiColor edge = st.border_w ? st.border_color : combo_col(0xFF94A3B8u, 0x8C71u);
    uint8_t rad = st.radius ? st.radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, &tile, &pclip, pr, rad, bg);
    egui_draw_rrect_border(buf, stride, &tile, &pclip, pr, rad, 1u, edge);

    uint16_t fcnt = egui_combobox_filtered_count(ctx, idx);
    bool has_sb = (fcnt > vis);
    int16_t right_pad = has_sb ? 8 : 4;
    int16_t text_pad = (st.pad > 0) ? (int16_t)st.pad : 6;
    GuiColor fg = (st.text_color != EGUI_COLOR_WHITE)
                      ? st.text_color
                      : combo_col(0xFF0F172Au, 0x0841u);
    GuiColor hi_c = combo_col(0x262563EBu, 0xD6BFu);
    GuiColor sel_c = combo_col(0x402563EBu, 0xAD5Fu);

    for (uint16_t r = 0u; r < vis; r++) {
        uint16_t vis_i = (uint16_t)(s->scroll_item + r);
        int32_t orig = egui_combobox_filtered_item(ctx, idx, vis_i);
        if (orig < 0) break;

        int16_t ry1 = (int16_t)(pr.y1 + 4 + (int32_t)r * ih);
        int16_t ry2 = (int16_t)(ry1 + ih - 1);
        GuiRect row = { (int16_t)(pr.x1 + 4), ry1, (int16_t)(pr.x2 - right_pad), ry2 };
        GuiRect rclip;
        if (!egui__rect_intersect(row, pclip, &rclip)) continue;
        if (orig == s->selected || (int16_t)vis_i == s->hover_vis) {
            GuiColor hc = (orig == s->selected) ? sel_c : hi_c;
            egui_draw_rrect(buf, stride, &tile, &rclip, row, 4u, hc);
        }
        GuiRect tb = { (int16_t)(row.x1 + text_pad), row.y1,
                       (int16_t)(row.x2 - text_pad), row.y2 };
        const char *label = s->items[orig] ? s->items[orig] : "";
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, tb, label,
                               st.font_size, fg, TEXT_ALIGN_LEFT);
    }

    if (has_sb) {
        int16_t tr_x1 = (int16_t)(pr.x2 - 5);
        int16_t tr_y1 = (int16_t)(pr.y1 + 4);
        int16_t tr_y2 = (int16_t)(pr.y2 - 4);
        int32_t tr_h = (int32_t)tr_y2 - tr_y1 + 1;
        if (tr_h > 8) {
            int32_t th_h = (tr_h * (int32_t)vis) / (int32_t)fcnt;
            if (th_h < 8) th_h = 8;
            int32_t max_s = (int32_t)(fcnt - vis);
            int32_t th_y1 = tr_y1 + ((tr_h - th_h) * (int32_t)s->scroll_item) / max_s;
            GuiRect thumb = { tr_x1, (int16_t)th_y1, (int16_t)(tr_x1 + 2),
                              (int16_t)(th_y1 + th_h - 1) };
            egui_draw_rect(buf, stride, &tile, &pclip, thumb, combo_col(0xFF94A3B8u, 0x94B2u));
        }
    }
}

bool egui_combobox_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap,
                        const char *placeholder)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX || !buf || cap == 0u) {
        return false;
    }
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    bool fresh = (s == (GuiComboboxSlot *)0);
    if (fresh) {
        for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
            if (ctx->comboboxes[i].node == EGUI_NULL_IDX) {
                s = &ctx->comboboxes[i];
                combo_reset_slot(s);
                s->node = idx;
                break;
            }
        }
    }
    if (!s) return false;

    uint16_t len = combo_len_cap(buf, (uint16_t)(cap - 1u));
    buf[len] = '\0';
    s->buf = buf;
    s->cap = cap;
    s->len = len;
    s->caret = len;
    s->scroll_x = 0;
    s->placeholder = placeholder;
    combo_sync_scroll(ctx, &ctx->nodes[idx], s);
    egui_invalidate_node(ctx, idx);
    return true;
}

bool egui_combobox_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *items, uint16_t count)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) return false;
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s) {
        for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
            if (ctx->comboboxes[i].node == EGUI_NULL_IDX) {
                s = &ctx->comboboxes[i];
                combo_reset_slot(s);
                s->node = idx;
                break;
            }
        }
    }
    if (!s) return false;
    s->items = items;
    s->item_count = items ? count : 0u;
    if (s->selected >= (int32_t)s->item_count) s->selected = -1;
    if (s->last_valid >= (int32_t)s->item_count) s->last_valid = -1;
    s->scroll_item = 0u;
    s->hover_vis = -1;
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_combobox_set_text(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || !s->buf) return;
    if (combo_write_buf(s, text)) {
        s->selected = -1;
        s->scroll_item = 0u;
        combo_sync_scroll(ctx, &ctx->nodes[idx], s);
        egui_invalidate_node(ctx, idx);
    }
}

const char *egui_combobox_get_text(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    return (s && s->buf) ? s->buf : "";
}

void egui_combobox_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s) return;
    if (item_idx < 0 || !s->items || (uint32_t)item_idx >= s->item_count) {
        s->selected = -1;
        s->last_valid = -1;
        egui_invalidate_node(ctx, idx);
        return;
    }
    s->selected = item_idx;
    s->last_valid = item_idx;
    if (s->buf) {
        const char *label = s->items[item_idx] ? s->items[item_idx] : "";
        combo_write_buf(s, label);
        combo_sync_scroll(ctx, &ctx->nodes[idx], s);
    }
    egui_invalidate_node(ctx, idx);
}

int32_t egui_combobox_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    return s ? s->selected : -1;
}

void egui_combobox_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || s->flags == flags) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_combobox_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

void egui_combobox_open(GuiCtx *ctx, GuiIdx idx)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || s->item_count == 0u) return;
    uint16_t fcnt = egui_combobox_filtered_count(ctx, idx);
    if (fcnt == 0u) return;

    egui__close_select_popup(ctx);
    if (ctx->open_combo != EGUI_NULL_IDX && ctx->open_combo != idx) {
        egui_combobox_close(ctx);
    }
    ctx->open_combo = idx;
    if (s->hover_vis < 0 || (uint16_t)s->hover_vis >= fcnt) s->hover_vis = 0;
    combo_ensure_vis_in_view(s, fcnt);
    GuiRect pr;
    if (egui_combobox_popup_rect(ctx, idx, &pr, (int16_t *)0, (uint16_t *)0)) {
        egui_invalidate(ctx, pr);
    }
    egui_invalidate_node(ctx, idx);
}

void egui_combobox_close(GuiCtx *ctx)
{
    if (!ctx || ctx->open_combo == EGUI_NULL_IDX) return;
    GuiIdx old = ctx->open_combo;
    GuiRect pr;
    if (egui_combobox_popup_rect(ctx, old, &pr, (int16_t *)0, (uint16_t *)0)) {
        egui_invalidate(ctx, pr);
    }
    GuiComboboxSlot *s = find_combo_slot(ctx, old);
    if (s) s->hover_vis = -1;
    ctx->open_combo = EGUI_NULL_IDX;
    if (egui__node_alive(ctx, old)) egui_invalidate_node(ctx, old);
}

bool egui_combobox_is_open(const GuiCtx *ctx, GuiIdx idx)
{
    return egui__combobox_has_popup(ctx) && ctx->open_combo == idx;
}

uint16_t egui_combobox_filtered_count(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    if (!s || !s->items || s->item_count == 0u) return 0u;
    const char *needle = (s->buf && s->buf[0]) ? s->buf : "";
    uint16_t cnt = 0u;
    for (uint16_t i = 0u; i < s->item_count; i++) {
        if (combo_contains_ci(s->items[i], needle)) cnt++;
    }
    return cnt;
}

int32_t egui_combobox_filtered_item(const GuiCtx *ctx, GuiIdx idx, uint16_t visible_idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    if (!s || !s->items || s->item_count == 0u) return -1;
    const char *needle = (s->buf && s->buf[0]) ? s->buf : "";
    uint16_t matched = 0u;
    for (uint16_t i = 0u; i < s->item_count; i++) {
        if (!combo_contains_ci(s->items[i], needle)) continue;
        if (matched == visible_idx) return (int32_t)i;
        matched++;
    }
    return -1;
}

bool egui_combobox_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect,
                              int16_t *out_item_h, uint16_t *out_visible_count)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return false;
    uint16_t fcnt = egui_combobox_filtered_count(ctx, idx);
    if (fcnt == 0u) return false;

    uint16_t vis = (fcnt > EGUI_COMBO_MAX_VISIBLE) ? (uint16_t)EGUI_COMBO_MAX_VISIBLE : fcnt;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t ih = (int16_t)(lh + 10);
    int16_t min_ih = EGUI_DESKTOP ? 24 : 20;
    if (ih < min_ih) ih = min_ih;
    int32_t ph = (int32_t)vis * ih + 8;

    int16_t x1 = n->x;
    int16_t x2 = (int16_t)(n->x + n->w - 1);
    int16_t y1 = (int16_t)(n->y + n->h + 3);
    int16_t y2 = (int16_t)(y1 + ph - 1);
    if (y2 >= ctx->hal.screen_h && (int32_t)n->y - 3 - ph >= 0) {
        y2 = (int16_t)(n->y - 3);
        y1 = (int16_t)(y2 - ph + 1);
    }
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= ctx->hal.screen_w) x2 = (int16_t)(ctx->hal.screen_w - 1);
    if (y2 >= ctx->hal.screen_h) y2 = (int16_t)(ctx->hal.screen_h - 1);
    if (x1 > x2 || y1 > y2) return false;

    if (out_rect) *out_rect = (GuiRect) { x1, y1, x2, y2 };
    if (out_item_h) *out_item_h = ih;
    if (out_visible_count) *out_visible_count = vis;
    return true;
}

void egui_combobox_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_select)(GuiIdx node, uint16_t item_idx,
                                                   const char *text, void *user),
                                 void (*on_change)(GuiIdx node, const char *text, void *user))
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s) {
        if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) return;
        for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
            if (ctx->comboboxes[i].node == EGUI_NULL_IDX) {
                s = &ctx->comboboxes[i];
                combo_reset_slot(s);
                s->node = idx;
                break;
            }
        }
    }
    if (!s) return;
    s->on_select = on_select;
    s->on_change = on_change;
}
