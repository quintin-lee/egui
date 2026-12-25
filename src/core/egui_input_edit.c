/*
 * egui_input_edit.c - text input editing, caret/selection, and IME API.
 */
#include "core/egui_internal.h"

/**
 * Look up the mutable `GuiInputSlot` bound to node `idx`.
 * Uses `O(1)` `n->input_slot` indexing on Desktop and scans `ctx->inputs[]` on MCU.
 * @param ctx  Context.
 * @param idx  Target node index.
 * @return     Bound slot pointer with valid backing buffer, or NULL.
 */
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

/**
 * Const variant of `egui__get_input_slot` for read-only rendering and layout queries.
 */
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
    return egui__caret_x(ctx, utf8, byte_pos, font_size);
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
#endif
    uint16_t len = egui__cstr_len_cap(utf8, 0xFFFEu);
    return egui__hit_byte(ctx, utf8, len, target_x, font_size);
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
uint16_t egui__input_hit_byte_slot(const GuiCtx *ctx, const GuiInputSlot *slot, int16_t target_x,
                                   uint8_t font_size)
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
    int16_t inset = (int16_t)(st.pad_x + st.border_w);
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
void egui__input_undo_clear(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    if (idx == EGUI_NULL_IDX || ctx->input_undo.node == idx) {
        ctx->input_undo.node = EGUI_NULL_IDX;
        ctx->input_undo.count = 0u;
        ctx->input_undo.cursor = 0u;
        ctx->input_undo.bytes_used = 0u;
    }
}

/**
 * Evict the oldest undo record from ring-style contiguous byte buffer `u` to make room for new
 * edits without dynamic allocation.
 */
static void input_history_drop_oldest(GuiInputUndoState *u)
{
    if (!u || u->count == 0u) return;
    uint16_t drop = (uint16_t)(u->ops[0].old_len + u->ops[0].new_len);
    if (drop > u->bytes_used) drop = u->bytes_used;
    uint16_t rem = (uint16_t)(u->bytes_used - drop);
    egui__bytes_move(u->buf, u->buf + drop, rem);
    u->bytes_used = rem;
    for (uint16_t i = 1u; i < u->count; i++) {
        GuiTextAreaUndoOp op = u->ops[i];
        if (op.data_off >= drop)
            op.data_off = (uint16_t)(op.data_off - drop);
        else
            op.data_off = 0u;
        u->ops[i - 1u] = op;
    }
    u->count = (uint16_t)(u->count - 1u);
    if (u->cursor > 0u) u->cursor = (uint16_t)(u->cursor - 1u);
}

/**
 * Begin recording an undoable text edit on `idx` before mutating `slot->buf`.
 * Truncates any forward redo branch if the user edited after an undo, drops oldest history
 * entries until `old_len + new_len` bytes fit inside `EGUI_INPUT_UNDO_BYTES`, copies the
 * replaced `old_len` slice, and returns the slot for post-edit storage of `new_len`.
 */
GuiTextAreaUndoOp *egui__input_history_begin(GuiCtx *ctx, GuiIdx idx, GuiInputSlot *slot,
                                             uint16_t pos, uint16_t old_len, uint16_t new_len,
                                             uint16_t caret_before, uint16_t anchor_before,
                                             uint16_t caret_after)
{
    if (!ctx || !slot || !slot->buf) return (GuiTextAreaUndoOp *)0;
    GuiInputUndoState *u = &ctx->input_undo;
    if (u->node != idx) {
        egui__input_undo_clear(ctx, EGUI_NULL_IDX);
        u->node = idx;
    }
    uint32_t need = (uint32_t)old_len + (uint32_t)new_len;
    if (need > (uint32_t)EGUI_INPUT_UNDO_BYTES || EGUI_INPUT_UNDO_MAX == 0u) {
        egui__input_undo_clear(ctx, EGUI_NULL_IDX);
        return (GuiTextAreaUndoOp *)0;
    }
    if (u->cursor < u->count) {
        if (u->cursor == 0u) {
            u->bytes_used = 0u;
        } else {
            const GuiTextAreaUndoOp *last = &u->ops[u->cursor - 1u];
            u->bytes_used = (uint16_t)(last->data_off + last->old_len + last->new_len);
        }
        u->count = u->cursor;
    }
    while (u->count >= (uint16_t)EGUI_INPUT_UNDO_MAX ||
           (uint32_t)u->bytes_used + need > (uint32_t)EGUI_INPUT_UNDO_BYTES) {
        if (u->count == 0u) break;
        input_history_drop_oldest(u);
    }
    if (u->count >= (uint16_t)EGUI_INPUT_UNDO_MAX ||
        (uint32_t)u->bytes_used + need > (uint32_t)EGUI_INPUT_UNDO_BYTES) {
        return (GuiTextAreaUndoOp *)0;
    }
    GuiTextAreaUndoOp *op = &u->ops[u->count];
    op->pos = pos;
    op->old_len = old_len;
    op->new_len = new_len;
    op->data_off = u->bytes_used;
    op->caret_before = caret_before;
    op->anchor_before = anchor_before;
    op->caret_after = caret_after;
    if (old_len > 0u) egui__bytes_copy(u->buf + op->data_off, slot->buf + pos, old_len);
    u->bytes_used = (uint16_t)(u->bytes_used + (uint16_t)need);
    u->count = (uint16_t)(u->count + 1u);
    u->cursor = u->count;
    return op;
}

/**
 * Copy the newly inserted text bytes into the second half of undo record `op` after splicing
 * `slot->buf`.
 */
void egui__input_history_store_new(GuiCtx *ctx, const GuiInputSlot *slot,
                                   const GuiTextAreaUndoOp *op)
{
    if (!ctx || !slot || !slot->buf || !op || op->new_len == 0u) return;
    egui__bytes_copy(ctx->input_undo.buf + op->data_off + op->old_len, slot->buf + op->pos,
                     op->new_len);
}

/**
 * Apply one undo (`is_redo == false`) or redo (`is_redo == true`) step to input node `idx`.
 * Clears corrupt/out-of-bounds history defensively, restores caret/selection, and fires
 * `on_change`.
 */
static bool input_apply_history(GuiCtx *ctx, GuiIdx idx, bool is_redo)
{
    GuiInputSlot *slot = egui__get_input_slot(ctx, idx);
    if (!slot || !slot->buf || slot->cap == 0u || (slot->flags & EGUI_INPUT_READONLY) != 0u) {
        return false;
    }
    GuiInputUndoState *u = &ctx->input_undo;
    if (u->node != idx) return false;
    const GuiTextAreaUndoOp *op;
    uint16_t from_len, to_len, src_off, next_caret, next_anchor, next_cursor;
    if (is_redo) {
        if (u->cursor >= u->count) return false;
        op = &u->ops[u->cursor];
        from_len = op->old_len;
        to_len = op->new_len;
        src_off = (uint16_t)(op->data_off + op->old_len);
        next_caret = op->caret_after;
        next_anchor = op->caret_after;
        next_cursor = (uint16_t)(u->cursor + 1u);
    } else {
        if (u->cursor == 0u) return false;
        op = &u->ops[u->cursor - 1u];
        from_len = op->new_len;
        to_len = op->old_len;
        src_off = op->data_off;
        next_caret = op->caret_before;
        next_anchor = op->anchor_before;
        next_cursor = (uint16_t)(u->cursor - 1u);
    }
    if (op->pos > slot->len || (uint32_t)op->pos + from_len > slot->len ||
        (uint32_t)op->data_off + op->old_len + op->new_len > u->bytes_used) {
        egui__input_undo_clear(ctx, idx);
        return false;
    }
    uint32_t result_len = (uint32_t)slot->len - from_len + to_len;
    if (result_len >= slot->cap) {
        egui__input_undo_clear(ctx, idx);
        return false;
    }
    uint16_t tail = (uint16_t)(slot->len - (op->pos + from_len));
    egui__bytes_move(slot->buf + op->pos + to_len, slot->buf + op->pos + from_len,
                     (uint16_t)(tail + 1u));
    if (to_len > 0u) egui__bytes_copy(slot->buf + op->pos, u->buf + src_off, to_len);
    slot->len = (uint16_t)result_len;
    slot->buf[slot->len] = '\0';
    if (next_caret <= slot->len)
        slot->caret = next_caret;
    else
        slot->caret = (uint16_t)(op->pos + to_len);
    if (next_anchor <= slot->len)
        slot->sel_anchor = next_anchor;
    else
        slot->sel_anchor = slot->caret;
    u->cursor = next_cursor;
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    egui__input_sync_scroll(ctx, &ctx->nodes[idx], slot);
    egui_invalidate_node(ctx, idx);
    if (slot->on_change) slot->on_change(idx, slot->buf, ctx->user_data);
    return true;
}

/** Revert the most recent text edit on input node `idx`; returns true if state changed. */
bool egui_input_undo(GuiCtx *ctx, GuiIdx idx)
{
    return input_apply_history(ctx, idx, false);
}

/** Re-apply the next undone text edit on input node `idx`; returns true if state changed. */
bool egui_input_redo(GuiCtx *ctx, GuiIdx idx)
{
    return input_apply_history(ctx, idx, true);
}

/** Return true if writable input `idx` currently has an undoable edit in history. */
bool egui_input_can_undo(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiInputSlot *slot = get_input_slot_c(ctx, idx);
    return slot && (slot->flags & EGUI_INPUT_READONLY) == 0u && ctx->input_undo.node == idx &&
           ctx->input_undo.cursor > 0u;
}

/** Return true if writable input `idx` currently has a redoable edit in history. */
bool egui_input_can_redo(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiInputSlot *slot = get_input_slot_c(ctx, idx);
    return slot && (slot->flags & EGUI_INPUT_READONLY) == 0u && ctx->input_undo.node == idx &&
           ctx->input_undo.cursor < ctx->input_undo.count;
}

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
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_INPUT || !buf ||
        cap == 0) {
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
    egui__input_undo_clear(ctx, idx);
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
    if (egui_msgbox_is_open(ctx)) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_text(ctx, utf8)) return;
#endif
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) return;
#endif
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !egui__is_focusable(ctx, f)) return;
#if EGUI_USE_TEXTAREA
    if (ctx->nodes[f].tag == TAG_TEXTAREA) {
        egui__textarea_text(ctx, f, utf8);
        return;
    }
#endif
#if EGUI_USE_COMBOBOX
    if (ctx->nodes[f].tag == TAG_COMBOBOX) {
        egui__combobox_text(ctx, f, utf8);
        return;
    }
#endif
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
    uint16_t orig_caret = slot->caret;
    uint16_t orig_anchor = slot->sel_anchor;
    uint16_t del_a = (orig_caret < orig_anchor) ? orig_caret : orig_anchor;
    uint16_t del_b = (orig_caret > orig_anchor) ? orig_caret : orig_anchor;
    uint16_t old_len = (uint16_t)(del_b - del_a);
    uint16_t post_del_len = (uint16_t)(slot->len - old_len);
    uint16_t avail = 0u;
    if (slot->cap > 1u && post_del_len < (uint16_t)(slot->cap - 1u)) {
        avail = (uint16_t)(slot->cap - 1u - post_del_len);
    }
    uint16_t src_len = 0u;
    if (!slot->filter) {
        src_len = egui__cstr_len_cap(utf8, avail);
        if (utf8[src_len] != '\0') {
            while (src_len > 0 && (((uint8_t)utf8[src_len] & 0xC0u) == 0x80u))
                src_len--;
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
    }
    if (src_len == 0u && old_len == 0u) {
#if EGUI_DESKTOP
        egui_invalidate_node(ctx, f);
#endif
        return;
    }

    GuiTextAreaUndoOp *op =
        egui__input_history_begin(ctx, f, slot, del_a, old_len, src_len, orig_caret, orig_anchor,
                                  (uint16_t)(del_a + src_len));
    if (old_len > 0u) egui__slot_delete_range(slot, del_a, del_b);

    if (src_len > 0u) {
        uint16_t tail = (uint16_t)(slot->len - slot->caret);
        egui__bytes_move(slot->buf + slot->caret + src_len, slot->buf + slot->caret,
                         (uint16_t)(tail + 1u));
        if (!slot->filter) {
            egui__bytes_copy(slot->buf + slot->caret, utf8, src_len);
        } else {
            uint16_t wp = slot->caret;
            uint16_t rem = src_len;
            uint16_t p = 0u;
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
        slot->len = (uint16_t)(slot->len + src_len);
        slot->caret = (uint16_t)(slot->caret + src_len);
        slot->sel_anchor = slot->caret;
    }
    egui__input_history_store_new(ctx, slot, op);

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
void egui_input_set_composition_ex(GuiCtx *ctx, const char *utf8, int32_t cursor_cp,
                                   int32_t sel_len_cp)
{
    if (!ctx) return;
    if (egui_msgbox_is_open(ctx)) {
        egui__ime_clear(ctx);
        return;
    }
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) {
        egui__ime_clear(ctx);
        return;
    }
#endif
#if EGUI_USE_OVERLAYS
    bool cp_open = egui_cmdpalette_is_open(ctx);
#else
    bool cp_open = false;
#endif
    if (!cp_open && ctx->focused_node != EGUI_NULL_IDX &&
        egui__node_alive(ctx, ctx->focused_node)) {
        uint8_t ftag = ctx->nodes[ctx->focused_node].tag;
        bool is_ro = false;
        if (ftag == TAG_INPUT) {
            const GuiInputSlot *ro_slot = get_input_slot_c(ctx, ctx->focused_node);
            is_ro = (!ro_slot || (ro_slot->flags & EGUI_INPUT_READONLY) != 0u);
        }
#if EGUI_USE_TEXTAREA
        else if (ftag == TAG_TEXTAREA) {
            const GuiTextAreaSlot *ta_slot = (const GuiTextAreaSlot *)0;
            for (uint16_t i = 0u; i < EGUI_MAX_TEXTAREAS; i++) {
                if (ctx->textareas[i].node == ctx->focused_node) {
                    ta_slot = &ctx->textareas[i];
                    break;
                }
            }
            is_ro = (!ta_slot || (ta_slot->flags & EGUI_TEXTAREA_READONLY) != 0u);
        }
#endif
#if EGUI_USE_COMBOBOX
        else if (ftag == TAG_COMBOBOX) {
            const GuiComboboxSlot *cb_slot = (const GuiComboboxSlot *)0;
            for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
                if (ctx->comboboxes[i].node == ctx->focused_node) {
                    cb_slot = &ctx->comboboxes[i];
                    break;
                }
            }
            is_ro = (!cb_slot || (cb_slot->flags & EGUI_COMBO_READONLY) != 0u);
        }
#endif
        if (is_ro) {
            if (ctx->ime_comp[0] != '\0') {
                egui__ime_clear(ctx);
                egui_invalidate_node(ctx, ctx->focused_node);
            }
            return;
        }
    }
    uint16_t max_len = (uint16_t)(sizeof(ctx->ime_comp) - 1);
    uint16_t n = egui__cstr_len_cap(utf8, max_len);
    if (utf8 && utf8[n] != '\0') {
        while (n > 0 && (((uint8_t)utf8[n] & 0xC0u) == 0x80u))
            n--;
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
         ctx->nodes[ctx->focused_node].tag == TAG_TEXTAREA
#if EGUI_USE_COMBOBOX
         || ctx->nodes[ctx->focused_node].tag == TAG_COMBOBOX
#endif
         )) {
        egui_invalidate_node(ctx, ctx->focused_node);
    }
}

/**
 * [Desktop only] Update active IME preedit composition text without an explicit selection span.
 * @param ctx   Context.
 * @param utf8  UTF-8 preedit string, or NULL/"" to clear composition.
 */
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
    if (!ctx || !out) return false;
#if EGUI_USE_OVERLAYS
    if (egui_cmdpalette_is_open(ctx)) return egui__cmdpalette_ime_rect(ctx, out);
#endif
    GuiIdx f = ctx->focused_node;
    if (f == EGUI_NULL_IDX || !egui__node_alive(ctx, f)) return false;
#if EGUI_USE_TEXTAREA
    if (ctx->nodes[f].tag == TAG_TEXTAREA) return egui__textarea_ime_rect(ctx, f, out);
#endif
#if EGUI_USE_COMBOBOX
    if (ctx->nodes[f].tag == TAG_COMBOBOX) return egui__combobox_ime_rect(ctx, f, out);
#endif
    if (ctx->nodes[f].tag != TAG_INPUT) return false;
    const GuiInputSlot *slot = get_input_slot_c(ctx, f);
    if (!slot) return false;

    const GuiNode *n = &ctx->nodes[f];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad_x + st.border_w);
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
