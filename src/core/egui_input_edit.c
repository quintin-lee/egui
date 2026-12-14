/*
 * egui_input_edit.c - text input editing, caret/selection, and IME API.
 */
#include "core/egui_internal.h"

GuiInputSlot *egui__get_input_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiInputSlot *)0;
#if EGUI_DESKTOP
    GuiIdx slot_idx = ctx->nodes[idx].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return (GuiInputSlot *)0;
    GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != idx || !slot->buf || slot->cap == 0) return (GuiInputSlot *)0;
    return slot;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            GuiInputSlot *slot = &ctx->inputs[i];
            return (slot->buf && slot->cap > 0) ? slot : (GuiInputSlot *)0;
        }
    }
    return (GuiInputSlot *)0;
#endif
}

static const GuiInputSlot *get_input_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiInputSlot *)0;
#if EGUI_DESKTOP
    GuiIdx slot_idx = ctx->nodes[idx].input_slot;
    if (slot_idx >= EGUI_MAX_INPUTS) return (const GuiInputSlot *)0;
    const GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (slot->node != idx || !slot->buf || slot->cap == 0) return (const GuiInputSlot *)0;
    return slot;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            const GuiInputSlot *slot = &ctx->inputs[i];
            return (slot->buf && slot->cap > 0) ? slot : (const GuiInputSlot *)0;
        }
    }
    return (const GuiInputSlot *)0;
#endif
}

/**
 * Compute the pixel x offset of the caret at byte position
 * @p byte_pos in a UTF-8 string.  Uses the font backend (desktop)
 * or the bitmap font advance table (MCU).  Falls back to a
 * fixed 8-px-per-char estimate when no font is set.
 *
 * @param ctx       Context.
 * @param utf8      UTF-8 string.
 * @param byte_pos  Byte index of the caret.
 * @param font_size Font size (used by backend).
 * @return          Pixel x offset.
 */
static int16_t input_caret_x(const GuiCtx *ctx, const char *utf8, uint16_t byte_pos,
                             uint8_t font_size)
{
    if (!utf8 || byte_pos == 0) return 0;
#if EGUI_DESKTOP
    if (ctx->font_backend && ctx->font_backend->caret_x) {
        return ctx->font_backend->caret_x(ctx->font_backend->user, utf8, byte_pos, font_size);
    }
#else
    (void)font_size;
#endif
    if (ctx->font) {
        int32_t total = 0;
        for (uint16_t i = 0; i < byte_pos && utf8[i]; i++) {
            uint8_t ch = (uint8_t)utf8[i];
            if ((ch & 0xC0u) == 0x80u) continue;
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

/**
 * Find the byte offset of the character under @p target_x in a
 * UTF-8 string (used for input-field click-to-position-caret).
 *
 * @param ctx       Context.
 * @param utf8      UTF-8 string.
 * @param target_x  Screen-relative x, in px.
 * @param font_size Font size.
 * @return          Byte index of the hit character.
 */
static uint16_t input_hit_byte(const GuiCtx *ctx, const char *utf8, int16_t target_x,
                               uint8_t font_size)
{
    if (!utf8 || target_x <= 0) return 0;
#if EGUI_DESKTOP
    if (ctx->font_backend && ctx->font_backend->hit_byte) {
        return ctx->font_backend->hit_byte(ctx->font_backend->user, utf8, target_x, font_size);
    }
#else
    (void)font_size;
#endif
    uint16_t len = egui__cstr_len_cap(utf8, 0xFFFEu);
    if (ctx->font) {
        int32_t cur_x = 0;
        uint16_t i = 0;
        while (i < len) {
            uint16_t nxt = egui__utf8_next(utf8, len, i);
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

/**
 * Return the pixel width of a single asterisk ('*') character,
 * used for password-field masking.  Falls back to 8 px if the font
 * does not have an entry.
 *
 * @param ctx       Context.
 * @param font_size Font size.
 * @return          Width in px.
 */
static int16_t input_star_w(const GuiCtx *ctx, uint8_t font_size)
{
    int16_t w = input_caret_x(ctx, "*", 1u, font_size);
    return w > 0 ? w : 8;
}

/**
 * Compute the caret x position for an input slot, accounting for
 * password masking (asterisk width x code-point count).
 *
 * @param ctx       Context.
 * @param slot      The input slot.
 * @param byte_pos  Byte index of the caret.
 * @param font_size Font size.
 * @return          Pixel x offset.
 */
static int16_t input_caret_x_slot(const GuiCtx *ctx, const GuiInputSlot *slot, uint16_t byte_pos,
                                  uint8_t font_size)
{
    if (!slot || !slot->buf || byte_pos == 0u) return 0;
    if (byte_pos > slot->len) byte_pos = slot->len;
    if ((slot->flags & EGUI_INPUT_PASSWORD) != 0u) {
        int32_t cps = 0;
        for (uint16_t i = 0u; i < byte_pos && slot->buf[i]; i++) {
            if (((uint8_t)slot->buf[i] & 0xC0u) != 0x80u) cps++;
        }
        int32_t total = cps * (int32_t)input_star_w(ctx, font_size);
        return (int16_t)(total > 32767 ? 32767 : total);
    }
    return input_caret_x(ctx, slot->buf, byte_pos, font_size);
}

/**
 * Find the byte offset under a screen x in an input slot,
 * accounting for password masking.
 *
 * @param ctx       Context.
 * @param slot      The input slot.
 * @param target_x  Screen-relative x, in px.
 * @param font_size Font size.
 * @return          Byte index.
 */
uint16_t egui__input_hit_byte_slot(const GuiCtx *ctx, const GuiInputSlot *slot,
                                    int16_t target_x, uint8_t font_size)
{
    if (!slot || !slot->buf || target_x <= 0) return 0u;
    if ((slot->flags & EGUI_INPUT_PASSWORD) != 0u) {
        int16_t sw = input_star_w(ctx, font_size);
        int32_t cur_x = 0;
        uint16_t i = 0u;
        while (i < slot->len) {
            uint16_t nxt = egui__utf8_next(slot->buf, slot->len, i);
            if (target_x < cur_x + (int32_t)sw / 2) return i;
            cur_x += sw;
            i = nxt;
        }
        return slot->len;
    }
    return input_hit_byte(ctx, slot->buf, target_x, font_size);
}

/**
 * Adjust the input slot's horizontal scroll so the caret is
 * visible within the inner content area.  Scrolls left if the
 * caret is off the left edge, scrolls right if off the right edge.
 *
 * @param ctx   Context.
 * @param n     The INPUT node.
 * @param slot  The input slot (mutable).
 */
void egui__input_sync_scroll(const GuiCtx *ctx, const GuiNode *n, GuiInputSlot *slot)
{
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    if (inner_w <= 4) return;
    int16_t cx = input_caret_x_slot(ctx, slot, slot->caret, st.font_size);
    if (cx - slot->scroll_x < 0) slot->scroll_x = cx;
    if (cx - slot->scroll_x > inner_w - 4) slot->scroll_x = (int16_t)(cx - (inner_w - 4));
    if (slot->scroll_x < 0) slot->scroll_x = 0;
}

/**
 * Delete bytes [a, b) from the input buffer, compacting the tail.
 * The caret and selection anchor are set to @p a.
 *
 * @param slot  The input slot (mutable).
 * @param a     Start byte index (inclusive).
 * @param b     End byte index (exclusive).
 * Side effects: rewrites slot->buf, slot->len, slot->caret,
 *   slot->sel_anchor.
 */
void egui__slot_delete_range(GuiInputSlot *slot, uint16_t a, uint16_t b)
{
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    if (b > slot->len) b = slot->len;
    if (a >= b) return;
    uint16_t tail = (uint16_t)(slot->len - b);
    egui__bytes_move(slot->buf + a, slot->buf + b, (uint16_t)(tail + 1));
    slot->len = (uint16_t)(slot->len - (b - a));
    slot->caret = a;
    slot->sel_anchor = a;
}

/* ------------------------- input (text) field API ------------------------- */
/**
 * Bind a caller-owned character buffer to an INPUT node.  The
 * buffer must remain valid for the lifetime of the node.  A new
 * input slot is allocated from the ctx->inputs[] pool if one is
 * not already associated with the node.
 *
 * @param ctx        Context.
 * @param idx        INPUT node.
 * @param buf        Caller-owned buffer (must outlive the node).
 * @param cap        Buffer capacity in bytes (>= 1).
 * @param placeholder  Placeholder text, or NULL.
 * @return           true on success, false on error.
 * Side effects: allocates a slot; sets n->text = buf; invalidates
 *   the node.
 */
bool egui_input_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap, const char *placeholder)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_INPUT || !buf || cap == 0) {
        return false;
    }
    GuiNode *n = &ctx->nodes[idx];
    uint16_t slot_idx = EGUI_MAX_INPUTS;
#if EGUI_DESKTOP
    slot_idx = n->input_slot;
#else
    for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
        if (ctx->inputs[i].node == idx) {
            slot_idx = i;
            break;
        }
    }
#endif
    bool fresh = (slot_idx >= EGUI_MAX_INPUTS);
    if (fresh) {
        for (uint16_t i = 0; i < EGUI_MAX_INPUTS; i++) {
            if (ctx->inputs[i].node == EGUI_NULL_IDX) {
                slot_idx = i;
                break;
            }
        }
    }
    if (slot_idx >= EGUI_MAX_INPUTS) return false;

    uint16_t len = egui__cstr_len_cap(buf, (uint16_t)(cap - 1));
    buf[len] = '\0';
    GuiInputSlot *slot = &ctx->inputs[slot_idx];
    if (fresh) {
        slot->flags = 0u;
        slot->filter = (GuiInputFilterFn)0;
        slot->on_change = (void (*)(GuiIdx, const char *, void *))0;
        slot->on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    slot->node = idx;
    slot->buf = buf;
    slot->cap = cap;
    slot->len = len;
    slot->caret = len;
    slot->sel_anchor = len;
    slot->scroll_x = 0;
    slot->placeholder = placeholder;
#if EGUI_DESKTOP
    n->input_slot = (GuiIdx)slot_idx;
#endif
    n->text = buf;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Set the on_change and on_submit callbacks for an INPUT node.
 *
 * @param ctx       Context.
 * @param idx       INPUT node.
 * @param on_change Called after every content change.
 * @param on_submit Called on Enter.
 */
void egui_input_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, const char *text, void *user),
                              void (*on_submit)(GuiIdx node, const char *text, void *user))
{
    GuiInputSlot *slot = egui__get_input_slot(ctx, idx);
    if (!slot) return;
    slot->on_change = on_change;
    slot->on_submit = on_submit;
}

/**
 * Set the flags (EGUI_INPUT_READONLY, EGUI_INPUT_PASSWORD, etc.)
 * on an input slot.  Invalidates the node when flags change.
 *
 * @param ctx    Context.
 * @param idx    INPUT node.
 * @param flags  New flag value.
 */
void egui_input_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiInputSlot *slot = egui__get_input_slot(ctx, idx);
    if (!slot) return;
    if (slot->flags != flags) {
        slot->flags = flags;
        egui__input_sync_scroll(ctx, &ctx->nodes[idx], slot);
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current flags of an input slot, or 0 if not found.
 */
uint8_t egui_input_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiInputSlot *slot = get_input_slot_c(ctx, idx);
    return slot ? slot->flags : 0u;
}

/**
 * Set a per-code-point filter on an input slot.  When set, only
 * code points for which the filter returns true are inserted.
 *
 * @param ctx     Context.
 * @param idx     INPUT node.
 * @param filter  Filter function, or NULL to clear.
 */
void egui_input_set_filter(GuiCtx *ctx, GuiIdx idx, GuiInputFilterFn filter)
{
    GuiInputSlot *slot = egui__get_input_slot(ctx, idx);
    if (slot) slot->filter = filter;
}

/**
 * Insert a UTF-8 string into the focused input field at the
 * caret position.  Replaces any active selection.  Respects the
 * filter (if set) and the buffer capacity.  Fires on_change.
 *
 * @param ctx   Context.
 * @param utf8  UTF-8 string to insert (must be NUL-terminated).
 * Side effects: modifies the focused slot's buffer; fires on_change.
 */
void egui_input_text(GuiCtx *ctx, const char *utf8)
{
    if (!ctx || !utf8 || !utf8[0]) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_text(ctx, utf8)) return;
#endif
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !egui__is_focusable(ctx, f)) return;
#if EGUI_USE_TEXTAREA
    if (ctx->nodes[f].tag == TAG_TEXTAREA) {
        egui__textarea_text(ctx, f, utf8);
        return;
    }
#endif
    if (ctx->nodes[f].tag == TAG_COMBOBOX) {
        egui__combobox_text(ctx, f, utf8);
        return;
    }
    if (ctx->nodes[f].tag != TAG_INPUT) return;
    GuiInputSlot *slot = egui__get_input_slot(ctx, f);
    if (!slot || (slot->flags & EGUI_INPUT_READONLY) != 0u) return;

    uint16_t raw_len = egui__cstr_len_cap(utf8, 0xFFFEu);
    if (slot->filter) {
        bool any_ok = false;
        uint16_t p = 0u;
        while (p < raw_len) {
            uint32_t cp = 0u;
            uint16_t nxt = egui__utf8_decode_cp(utf8, raw_len, p, &cp);
            if (slot->filter(cp, ctx->user_data)) {
                any_ok = true;
                break;
            }
            p = nxt;
        }
        if (!any_ok) return;
    }

#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    bool sel_deleted = (slot->caret != slot->sel_anchor);
    if (sel_deleted) egui__slot_delete_range(slot, slot->caret, slot->sel_anchor);

    uint16_t avail = (uint16_t)((slot->cap - 1 > slot->len) ? (slot->cap - 1 - slot->len) : 0);
    uint16_t src_len = 0u;
    if (!slot->filter) {
        src_len = egui__cstr_len_cap(utf8, avail);
        if (utf8[src_len] != '\0') {
            while (src_len > 0 && (((uint8_t)utf8[src_len] & 0xC0u) == 0x80u)) src_len--;
        }
        if (src_len > 0u) {
            uint16_t tail = (uint16_t)(slot->len - slot->caret);
            egui__bytes_move(slot->buf + slot->caret + src_len, slot->buf + slot->caret, (uint16_t)(tail + 1));
            egui__bytes_copy(slot->buf + slot->caret, utf8, src_len);
        }
    } else {
        uint16_t p = 0u;
        while (p < raw_len) {
            uint32_t cp = 0u;
            uint16_t nxt = egui__utf8_decode_cp(utf8, raw_len, p, &cp);
            uint16_t clen = (uint16_t)(nxt - p);
            if (slot->filter(cp, ctx->user_data)) {
                if (src_len + clen > avail) break;
                src_len = (uint16_t)(src_len + clen);
            }
            p = nxt;
        }
        if (src_len > 0u) {
            uint16_t tail = (uint16_t)(slot->len - slot->caret);
            egui__bytes_move(slot->buf + slot->caret + src_len, slot->buf + slot->caret, (uint16_t)(tail + 1));
            uint16_t wp = slot->caret;
            uint16_t rem = src_len;
            p = 0u;
            while (p < raw_len && rem > 0u) {
                uint32_t cp = 0u;
                uint16_t nxt = egui__utf8_decode_cp(utf8, raw_len, p, &cp);
                uint16_t clen = (uint16_t)(nxt - p);
                if (slot->filter(cp, ctx->user_data)) {
                    if (clen > rem) break;
                    egui__bytes_copy(slot->buf + wp, utf8 + p, clen);
                    wp = (uint16_t)(wp + clen);
                    rem = (uint16_t)(rem - clen);
                }
                p = nxt;
            }
        }
    }
    if (src_len == 0u && !sel_deleted) return;
    slot->len = (uint16_t)(slot->len + src_len);
    slot->caret = (uint16_t)(slot->caret + src_len);
    slot->sel_anchor = slot->caret;

    egui__input_sync_scroll(ctx, &ctx->nodes[f], slot);
    egui_invalidate_node(ctx, f);
    if (slot->on_change) slot->on_change(f, slot->buf, ctx->user_data);
}

/**
 * Get the current text selection range in the input slot.
 *
 * @param ctx   Context.
 * @param idx   INPUT node.
 * @param start Output: start byte index (inclusive).
 * @param end   Output: end byte index (exclusive).
 * @return      true if there is a non-empty selection.
 */
bool egui_input_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end)
{
    const GuiInputSlot *slot = get_input_slot_c(ctx, idx);
    if (!slot || slot->caret == slot->sel_anchor) return false;
    uint16_t a = slot->sel_anchor < slot->caret ? slot->sel_anchor : slot->caret;
    uint16_t b = slot->sel_anchor > slot->caret ? slot->sel_anchor : slot->caret;
    if (start) *start = a;
    if (end) *end = b;
    return true;
}

#if EGUI_DESKTOP
/**
 * [Desktop] Set the IME composition string for the focused input.
 * The string is displayed above the caret while the user is
 * composing.  NULL or empty string clears the composition.
 *
 * @param ctx   Context.
 * @param utf8  Composition string, or NULL to clear.
 */
void egui_input_set_composition_ex(GuiCtx *ctx, const char *utf8,
                                   int32_t cursor_cp, int32_t sel_len_cp)
{
    uint16_t max_len = (uint16_t)(sizeof(ctx->ime_comp) - 1);
    uint16_t n = egui__cstr_len_cap(utf8, max_len);
    if (utf8 && utf8[n] != '\0') {
        while (n > 0 && (((uint8_t)utf8[n] & 0xC0u) == 0x80u)) n--;
    }
    if (n > 0) egui__bytes_copy(ctx->ime_comp, utf8, n);
    ctx->ime_comp[n] = '\0';
    if (n == 0u) {
        ctx->ime_cursor = 0u;
        ctx->ime_sel_len = 0u;
    } else if (cursor_cp < 0) {
        ctx->ime_cursor = n;
        ctx->ime_sel_len = 0u;
    } else {
        uint16_t off = 0u;
        for (int32_t i = 0; i < cursor_cp && off < n; i++) {
            off = egui__utf8_next(ctx->ime_comp, n, off);
        }
        ctx->ime_cursor = off;
        if (sel_len_cp > 0) {
            uint16_t end = off;
            for (int32_t i = 0; i < sel_len_cp && end < n; i++) {
                end = egui__utf8_next(ctx->ime_comp, n, end);
            }
            ctx->ime_sel_len = (uint16_t)(end - off);
        } else {
            ctx->ime_sel_len = 0u;
        }
    }
#if EGUI_USE_OVERLAYS
    if (egui_cmdpalette_is_open(ctx)) {
        egui__cmdpalette_invalidate(ctx);
        return;
    }
#endif
    if (ctx->focused_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->focused_node) &&
        (ctx->nodes[ctx->focused_node].tag == TAG_INPUT ||
         ctx->nodes[ctx->focused_node].tag == TAG_TEXTAREA ||
         ctx->nodes[ctx->focused_node].tag == TAG_COMBOBOX)) {
        egui_invalidate_node(ctx, ctx->focused_node);
    }
}

void egui_input_set_composition(GuiCtx *ctx, const char *utf8)
{
    egui_input_set_composition_ex(ctx, utf8, -1, 0);
}

/**
 * [Desktop] Get the screen rect for the IME composition window
 * (positioned just above the caret in the focused input).
 *
 * @param ctx  Context.
 * @param out  Output: IME window rect.
 * @return     true if a valid rect was computed.
 */
bool egui_input_get_ime_rect(const GuiCtx *ctx, GuiRect *out)
{
    if (!out) return false;
#if EGUI_USE_OVERLAYS
    if (egui_cmdpalette_is_open(ctx)) return egui__cmdpalette_ime_rect(ctx, out);
#endif
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !egui__node_alive(ctx, f)) return false;
#if EGUI_USE_TEXTAREA
    if (ctx->nodes[f].tag == TAG_TEXTAREA) return egui__textarea_ime_rect(ctx, f, out);
#endif
    if (ctx->nodes[f].tag == TAG_COMBOBOX) return egui__combobox_ime_rect(ctx, f, out);
    if (ctx->nodes[f].tag != TAG_INPUT) return false;
    const GuiInputSlot *slot = get_input_slot_c(ctx, f);
    if (!slot) return false;

    const GuiNode *n = &ctx->nodes[f];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    int16_t cx = input_caret_x_slot(ctx, slot, slot->caret, st.font_size);
    int16_t x1 = (int16_t)(n->x + inset + cx - slot->scroll_x);
    int16_t y1 = (int16_t)(n->y + (n->h - lh) / 2);
    int16_t rect_w = 2;
    if (ctx->ime_comp[0] != '\0') {
        int16_t iw = 0, ih = 0;
        egui_measure_text(ctx, ctx->ime_comp, st.font_size, &iw, &ih);
        if (iw > rect_w) rect_w = iw;
    }
    out->x1 = x1;
    out->y1 = y1;
    out->x2 = (int16_t)(x1 + rect_w);
    out->y2 = (int16_t)(y1 + lh);
    return true;
}
#endif


