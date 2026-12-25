/*
 * egui_combobox.c - editable & filterable combobox dropdown widget
 * (TAG_COMBOBOX).
 *
 * A combobox is an editable text field with a dropdown list of
 * filterable options. Typing in the field filters the option list
 * (case-insensitive substring match, done in egui_combobox_filtered_
 * count/item); the matching options are shown in a popup anchored
 * below (or above, when the screen is too short) the field. The
 * popup shows at most EGUI_COMBO_MAX_VISIBLE rows at a time and
 * scrolls by row when the filtered list is longer.
 *
 * Creation / configuration:
 *   - Node: egui_add_node(ctx, parent, TAG_COMBOBOX, mask).
 *   - egui_combobox_bind(ctx, idx, buf, cap, placeholder) attaches the
 *     host-owned edit buffer (must outlive the widget) and optional
 *     placeholder text.
 *   - egui_combobox_set_items(ctx, idx, items, count) installs the
 *     option list (item_count = 0 disables the popup).
 *   - egui_combobox_set_selected() / set_text() / set_flags() /
 *     set_callbacks() configure state, EGUI_COMBO_* flags
 *     (READONLY, STRICT, OPEN_ON_TYPE) and the on_select/on_change
 *     callbacks.
 *
 * Render / interaction model:
 *   - egui__combobox_paint() draws the field box (CSS background/
 *     border, white/slate when unstyled, blue border when focused)
 *     with the edit text (scrolled by s->scroll_x), a placeholder
 *     when empty, a blinking caret, a vertical divider and a
 *     chevron (down when closed, up when open) in the right arrow
 *     zone.
 *   - egui__combobox_paint_popup() (a top-level overlay, drawn after
 *     all nodes) renders the option list: rows are highlighted when
 *     hovered or selected (a 25% / 25% blue fill in 32-bit mode; in
 *     16-bit mode the color is pre-blended toward white), the
 *     selected item in the list shows a darker fill, and a
 *     proportional scrollbar thumb is drawn on the right when the
 *     filtered list exceeds the visible row count.
 *   - Input routing: egui__combobox_touch_down() handles button /
 *     caret placement on press; egui__combobox_key() handles
 *     keyboard editing and list navigation; egui__combobox_popup_
 *     touch/move/wheel drive the open popup; typing calls
 *     egui__combobox_text() (IME path) or the keyboard handlers.
 *   - Global state lives in ctx->open_combo (the open node, or
 *     EGUI_NULL_IDX); ctx->touch_active/touch_node track an active
 *     touch session for the popup.
 */
#include "core/egui_internal.h"

#if EGUI_USE_COMBOBOX

/* combo_len_cap - length of `s`, capped at max_len bytes; 0 for a
 * NULL pointer. */
static uint16_t combo_len_cap(const char *s, uint16_t max_len)
{
    if (!s) return 0u;
    uint16_t n = 0u;
    while (n < max_len && s[n]) n++;
    return n;
}

/* combo_copy - copy n bytes from src to dst (no overlap support; use
 * combo_move for overlapping regions). No terminator handling. */
static void combo_copy(char *dst, const char *src, uint16_t n)
{
    if (n == 0u) return;
#if defined(__GNUC__) || defined(__clang__)
    __builtin_memcpy(dst, src, n);
#else
    for (uint16_t i = 0u; i < n; i++) dst[i] = src[i];
#endif
}

/* combo_move - memmove() for char buffers: move n bytes from src to
 * dst, copying forwards when dst is before src and backwards when
 * after; same-address is a no-op. */
static void combo_move(char *dst, const char *src, uint16_t n)
{
    if (dst == src || n == 0u) return;
#if defined(__GNUC__) || defined(__clang__)
    __builtin_memmove(dst, src, n);
#else
    if (dst < src) {
        for (uint16_t i = 0u; i < n; i++) dst[i] = src[i];
    } else {
        for (uint16_t i = n; i > 0u; i--) dst[i - 1u] = src[i - 1u];
    }
#endif
}

/* combo_tolower - ASCII lowercasing of a byte (used by the filter
 * match); non-ASCII bytes pass through unchanged. */
static char combo_tolower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

/* combo_contains_ci - case-insensitive "does hay contain needle"
 * substring test over byte strings. An empty needle matches
 * everything; a NULL hay (but non-empty needle) matches nothing.
 * The match is anchored at every start offset in hay. */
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

/* combo_str_eq - byte-string equality test treating NULL as "". */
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

/* combo_reset_slot - reset a GuiComboboxSlot to its empty default:
 * no buffer, no items, nothing selected, popup closed,
 * OPEN_ON_TYPE on, no callbacks. */
static void combo_reset_slot(GuiComboboxSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->buf = (char *)0;
    s->cap = 0u;
    s->len = 0u;
    s->caret = 0u;
    s->sel_anchor = 0u;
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

EGUI_DECLARE_SLOT_FIND(combo_slot, GuiComboboxSlot, comboboxes, TAG_COMBOBOX, EGUI_MAX_COMBOBOXES)

/* combo_arrow_x1 - left edge of the right-side chevron zone: 24px
 * wide on desktop, 20px embedded, measured from the right content
 * edge; clamped to the left content edge when the node is narrower
 * than the zone would allow. */

static int16_t combo_arrow_x1(const GuiNode *n, const CssComputed *st)
{
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t aw = EGUI_DESKTOP ? 24 : 20;
    int16_t ax1 = (int16_t)(n->x + n->w - 1 - inset - aw);
    if (ax1 < (int16_t)(n->x + inset)) ax1 = (int16_t)(n->x + inset);
    return ax1;
}

/* combo_sync_scroll - keep the edit text horizontally scrolled so
 * the caret is visible: when the caret is left of the window's left
 * edge, snap scroll_x to it; when it is right of the right edge,
 * shift the window so the caret sits 4px from the right edge; never
 * below 0. */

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

/* combo_write_buf - replace the edit buffer's content with `text`
 * (NULL treated as empty). The text is truncated to fit (cap - 1)
 * bytes. Returns true when the content actually changed (so the
 * caller knows to fire on_change / re-sync the filter); on a no-op
 * change the caret is still repositioned to the end. */

static bool combo_write_buf(GuiComboboxSlot *s, const char *text)
{
    if (!s || !s->buf || s->cap == 0u) return false;
    if (!text) text = "";
    if (combo_str_eq(s->buf, text)) {
        s->len = combo_len_cap(s->buf, (uint16_t)(s->cap - 1u));
        s->caret = s->len;
        s->sel_anchor = s->caret;
        return false;
    }
    uint16_t n = combo_len_cap(text, (uint16_t)(s->cap - 1u));
    if (text[n] != '\0') {
        while (n > 0u && (((uint8_t)text[n] & 0xC0u) == 0x80u)) n--;
    }
    if (n > 0u) combo_copy(s->buf, text, n);
    s->buf[n] = '\0';
    s->len = n;
    s->caret = n;
    s->sel_anchor = n;
    return true;
}

static void combo_delete_range(GuiComboboxSlot *s, uint16_t a, uint16_t b)
{
    if (!s || !s->buf) return;
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    if (b > s->len) b = s->len;
    if (a >= b) return;
    uint16_t tail = (uint16_t)(s->len - b);
    combo_move(s->buf + a, s->buf + b, (uint16_t)(tail + 1u));
    s->len = (uint16_t)(s->len - (b - a));
    s->caret = a;
    s->sel_anchor = a;
}

/* combo_commit_orig_item - the shared "commit this original
 * option" path used by click-release, keyboard ENTER and STRICT
 * enforcement: writes the option's label into the buffer, marks it
 * selected, resets the popup scroll to the top, closes the popup,
 * invalidates the field and fires on_change (when the text changed)
 * and on_select. Out-of-range indices just close the popup. */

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
    if (text_changed && s->on_change) {
        s->on_change(idx, s->buf ? s->buf : "", ctx->user_data);
        s = find_combo_slot(ctx, idx);
        if (!s || !s->items || orig_idx >= s->item_count) return;
        label = s->items[orig_idx] ? s->items[orig_idx] : "";
    }
    if (s->on_select) s->on_select(idx, orig_idx, label, ctx->user_data);
}

/* combo_ensure_vis_in_view - clamp hover_vis into [0, fcnt)
 * (reset to 0 when negative) and scroll the popup window
 * (scroll_item .. scroll_item + max_vis - 1) so the hovered row is
 * visible: when the hover is above the window top, the window slides
 * up to it; when it is at or past the window bottom, the window
 * slides down so the hover is its last visible row. */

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

/* combo_enforce_strict - EGUI_COMBO_STRICT behavior: when the
 * buffer does not exactly match a known item, snap it to one -
 * first to the first item matching the current filter text
 * (committed as a selection); failing that, to the last valid
 * selection (or the current selection when that was already valid);
 * failing even that, to the empty string. Fires on_change when the
 * buffer was rewritten. */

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

/* egui__combobox_init - initialize every combo box slot and the
 * global open_combo to EGUI_NULL_IDX. Called once at context
 * creation. */

void egui__combobox_init(GuiCtx *ctx)
{
    ctx->open_combo = EGUI_NULL_IDX;
    for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) combo_reset_slot(&ctx->comboboxes[i]);
}

/* egui__combobox_free - release the combo box slot bound to node
 * `idx` when that node is destroyed; clears open_combo when this
 * combo's popup was open. */

void egui__combobox_free(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->open_combo == idx) ctx->open_combo = EGUI_NULL_IDX;
    for (uint16_t i = 0u; i < EGUI_MAX_COMBOBOXES; i++) {
        if (ctx->comboboxes[i].node == idx) combo_reset_slot(&ctx->comboboxes[i]);
    }
}

/* egui__combobox_has_popup - true when some combo box's popup is
 * currently open (open_combo is a live TAG_COMBOBOX node). */

bool egui__combobox_has_popup(const GuiCtx *ctx)
{
    return ctx && ctx->open_combo != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->open_combo) &&
           ctx->nodes[ctx->open_combo].tag == TAG_COMBOBOX;
}

/* combo_popup_row_at - map a Y pixel to a visible row index within
 * the popup rect. The popup has a 4px top margin; rows are ih px
 * tall and there are vis_cnt of them. Pixels outside that band map
 * to -1. */

static int16_t combo_popup_row_at(GuiRect pr, int16_t ih, uint16_t vis_cnt, int16_t y)
{
    if (ih <= 0 || vis_cnt == 0u) return -1;
    int32_t rel = (int32_t)y - (pr.y1 + 4);
    if (rel < 0) return -1;
    int32_t row = rel / ih;
    if (row < 0 || row >= (int32_t)vis_cnt) return -1;
    return (int16_t)row;
}

/* egui__combobox_popup_touch - drive the open combo box popup with
 * touch events.
 *
 * Press: if the press lands inside the popup, start a touch session
 * on that node and set the hover to the hit row. If the press lands
 * on the field's arrow zone (or the field is read-only), close the
 * popup. Otherwise, enforce strict mode and close.
 *
 * Move (touch still down): if the pointer stays inside the popup,
 * update the hover row.
 *
 * Release: if the release lands inside the popup on a valid row,
 * commit that item (combo_commit_orig_item). Always ends the
 * session.
 *
 * Returns true when a popup was open and the event was consumed; the
 * caller (the global input loop) knows not to route it to a node.
 */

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
            if (ctx->open_combo == open) egui_combobox_close(ctx);
            ctx->touch_active = true;
            ctx->touch_node = EGUI_NULL_IDX;
            return true;
        }
        if (ctx->touch_node == open) {
            if (in_popup) {
                int16_t row = combo_popup_row_at(pr, ih, vis, y);
                int16_t nv = (row >= 0) ? (int16_t)(s->scroll_item + (uint16_t)row) : -1;
                if (nv != s->hover_vis) {
                    s->hover_vis = nv;
                    egui_invalidate(ctx, pr);
                }
            } else {
                const GuiNode *n = &ctx->nodes[open];
                GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
                if (y >= nb.y1 && y <= nb.y2 && (s->flags & EGUI_COMBO_READONLY) == 0u) {
                    egui__combobox_touch_drag(ctx, open, x);
                }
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

/* egui__combobox_popup_move - mouse-move hover update for the open
 * popup: set hover_vis to the hit row (or -1 when the pointer
 * leaves the popup), invalidating the popup rect on change.
 * Returns true when the event was consumed. */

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

/* egui__combobox_popup_wheel - scroll the open popup with the
 * wheel: when the filtered list is longer than the visible row
 * count, dy > 0 (scroll down) advances scroll_item by one row,
 * dy < 0 retreats by one row, clamped to [0, fcnt - vis]. No-op
 * when the pointer is not inside the popup. */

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

/* egui__combobox_touch_down - button-press handling: a press on the
 * arrow zone (or a read-only field) toggles the popup open/closed.
 * A press on the text zone places the caret at the hit byte (via
 * egui__hit_byte) and re-syncs the horizontal scroll. */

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
        uint16_t pos = egui__hit_byte(ctx, s->buf, s->len, rel_x, st.font_size);
        if (ctx->click_count == 2u) {
            uint16_t wa = pos, wb = pos;
            egui__utf8_word_bounds(s->buf, s->len, pos, &wa, &wb);
            s->sel_anchor = wa;
            s->caret = wb;
        } else if (ctx->click_count == 3u) {
            s->sel_anchor = 0u;
            s->caret = s->len;
        } else {
            s->caret = pos;
            s->sel_anchor = pos;
        }
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        combo_sync_scroll(ctx, n, s);
        egui_invalidate_node(ctx, idx);
    }
}

void egui__combobox_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x)
{
    if (ctx->click_count >= 2u) return;
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || !s->buf || (s->flags & EGUI_COMBO_READONLY) != 0u) return;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t rel_x = (int16_t)(x - (n->x + inset) + s->scroll_x);
    uint16_t pos = egui__hit_byte(ctx, s->buf, s->len, rel_x, st.font_size);
    if (s->caret != pos) {
        s->caret = pos;
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        combo_sync_scroll(ctx, n, s);
        egui_invalidate_node(ctx, idx);
    }
}

/* egui__combobox_key - keyboard handling for the focused combo box.
 *
 *   DOWN/UP    : open the popup (when closed) and move the hover to
 *                the next/previous filtered row.
 *   ENTER      : commit the hovered (or first) item when the popup
 *                is open; otherwise enforce strict mode.
 *   BACKSPACE  : delete the previous UTF-8 character at the caret
 *                (no-op when read-only or at position 0).
 *   DELETE     : delete the next UTF-8 character at the caret
 *                (no-op when read-only or at the end).
 *   LEFT/RIGHT : move the caret one UTF-8 character.
 *   HOME/END   : jump the caret to start / end of the buffer.
 *
 * After a content change the selection is cleared, the popup
 * re-opens/closes to follow the filter (EGUI_COMBO_OPEN_ON_TYPE),
 * and on_change fires.
 */

void egui__combobox_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    if (idx >= EGUI_MAX_NODES) return;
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
    bool shift = (ctx->key_mods & EGUI_MOD_SHIFT) != 0u;
    bool ctrl = (ctx->key_mods & EGUI_MOD_CTRL) != 0u;
    bool changed = false;
    if (key == EGUI_KEY_BACKSPACE) {
        if (ro) return;
        if (s->caret != s->sel_anchor) {
            combo_delete_range(s, s->caret, s->sel_anchor);
            changed = true;
        } else if (s->caret > 0u) {
            uint16_t prev = ctrl ? egui__utf8_word_prev(s->buf, s->len, s->caret)
                                 : egui__utf8_prev(s->buf, s->caret);
            combo_delete_range(s, prev, s->caret);
            changed = true;
        } else {
            return;
        }
    } else if (key == EGUI_KEY_DELETE) {
        if (ro) return;
        if (s->caret != s->sel_anchor) {
            combo_delete_range(s, s->caret, s->sel_anchor);
            changed = true;
        } else if (s->caret < s->len) {
            uint16_t nxt = ctrl ? egui__utf8_word_next(s->buf, s->len, s->caret)
                                : egui__utf8_next(s->buf, s->len, s->caret);
            combo_delete_range(s, s->caret, nxt);
            changed = true;
        } else {
            return;
        }
    } else if (key == EGUI_KEY_LEFT) {
        if (ctrl) {
            s->caret = egui__utf8_word_prev(s->buf, s->len, s->caret);
            if (!shift) s->sel_anchor = s->caret;
        } else if (shift) {
            if (s->caret > 0u) s->caret = egui__utf8_prev(s->buf, s->caret);
        } else {
            if (s->caret != s->sel_anchor) {
                s->caret = (s->caret < s->sel_anchor) ? s->caret : s->sel_anchor;
            } else if (s->caret > 0u) {
                s->caret = egui__utf8_prev(s->buf, s->caret);
            }
            s->sel_anchor = s->caret;
        }
    } else if (key == EGUI_KEY_RIGHT) {
        if (ctrl) {
            s->caret = egui__utf8_word_next(s->buf, s->len, s->caret);
            if (!shift) s->sel_anchor = s->caret;
        } else if (shift) {
            if (s->caret < s->len) s->caret = egui__utf8_next(s->buf, s->len, s->caret);
        } else {
            if (s->caret != s->sel_anchor) {
                s->caret = (s->caret > s->sel_anchor) ? s->caret : s->sel_anchor;
            } else if (s->caret < s->len) {
                s->caret = egui__utf8_next(s->buf, s->len, s->caret);
            }
            s->sel_anchor = s->caret;
        }
    } else if (key == EGUI_KEY_HOME) {
        s->caret = 0u;
        if (!shift) s->sel_anchor = 0u;
    } else if (key == EGUI_KEY_END) {
        s->caret = s->len;
        if (!shift) s->sel_anchor = s->len;
    } else if (key == EGUI_KEY_SELECT_ALL) {
        s->sel_anchor = 0u;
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
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    egui_invalidate_node(ctx, idx);
    if (changed && s->on_change) s->on_change(idx, s->buf, ctx->user_data);
}

/* egui__combobox_text - IME / text-insertion path: insert the UTF-8
 * string at the caret position, truncated to the available buffer
 * space and split on a UTF-8 boundary (no partial multi-byte
 * sequences are inserted). After the insert, the filter is
 * re-evaluated and the popup follows the OPEN_ON_TYPE flag.
 * No-op when read-only, no buffer, or empty input. */

void egui__combobox_text(GuiCtx *ctx, GuiIdx idx, const char *utf8)
{
    if (idx >= EGUI_MAX_NODES) return;
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || !s->buf || !utf8 || !utf8[0] || (s->flags & EGUI_COMBO_READONLY) != 0u) return;

    bool sel_deleted = (s->caret != s->sel_anchor);
    if (sel_deleted) combo_delete_range(s, s->caret, s->sel_anchor);

    uint16_t avail = 0u;
    if (s->cap > 1u && s->cap - 1u > s->len) avail = (uint16_t)(s->cap - 1u - s->len);
    uint16_t src_len = combo_len_cap(utf8, avail);
    if (utf8[src_len] != '\0') {
        while (src_len > 0u && (((uint8_t)utf8[src_len] & 0xC0u) == 0x80u)) src_len--;
    }
    if (src_len == 0u && !sel_deleted) return;
#if EGUI_DESKTOP
    if (ctx->focused_node == idx) egui__ime_clear(ctx);
#endif

    if (src_len > 0u) {
        uint16_t tail = (uint16_t)(s->len - s->caret);
        combo_move(s->buf + s->caret + src_len, s->buf + s->caret, (uint16_t)(tail + 1u));
        combo_copy(s->buf + s->caret, utf8, src_len);
        s->len = (uint16_t)(s->len + src_len);
        s->caret = (uint16_t)(s->caret + src_len);
        s->sel_anchor = s->caret;
    }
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

/* egui__combobox_cursor - the cursor to show when the pointer is
 * over this combo box: the pointer cursor over the arrow zone, the
 * I-beam over the text zone; read-only fields always show the
 * pointer cursor. */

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
/* egui__combobox_ime_rect - the screen rectangle for an IME input
 * window, centered on the caret. Desktop-only (EGUI_DESKTOP). The
 * rect is 2px wide and spans the font line height, offset by the
 * current horizontal scroll. */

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

/* egui__combobox_paint - render the combo box field.
 *
 * 1. Background: CSS background (white when unset) + border (slate
 *    grey, blue when focused).
 * 2. Text: the edit buffer (scrolled left by scroll_x) in the
 *    content box; when the buffer is empty, the placeholder in grey.
 * 3. Caret: a 1px vertical bar at the caret position when the field
 *    is focused and editable.
 * 4. Divider: a vertical line between the text and the chevron zone
 *    when the node is tall enough (h > 8px).
 * 5. Chevron: a 2px V-shape pointing down (closed) or up (open),
 *    centered in the arrow zone.
 */

void egui__combobox_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = st->border_w ? st->border_color : EGUI_COL(0x94, 0xA3, 0xB8);
    if (n->state & ST_FOCUSED) bd = EGUI_COL(0x25, 0x63, 0xEB);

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
                          : EGUI_COL(0x0F, 0x17, 0x2A);
        GuiColor ph_c = EGUI_COL(0x94, 0xA3, 0xB8);
        int16_t lh = egui_font_line_height(ctx, st->font_size);
        int16_t pen_y = (int16_t)(n->y + (n->h - lh) / 2);
        int16_t sx = s ? s->scroll_x : 0;
        bool focused = ((n->state & ST_FOCUSED) != 0u) && (ctx->focused_node == idx);
        bool editable = s && (s->flags & EGUI_COMBO_READONLY) == 0u;
#if EGUI_DESKTOP
        bool has_ime = focused && editable && (ctx->ime_comp[0] != '\0');
#else
        bool has_ime = false;
#endif
        int16_t cx_rel = (s && s->buf && s->caret > 0u)
                             ? egui__caret_x(ctx, s->buf, s->caret, st->font_size)
                             : 0;
        int16_t cx = (int16_t)(text_box.x1 + cx_rel - sx);

        if (has_ime) {
#if EGUI_DESKTOP
            if (s->buf && s->caret > 0u) {
                char prefix[256];
                uint16_t plen = (s->caret < (uint16_t)(sizeof(prefix) - 1u))
                                    ? s->caret
                                    : (uint16_t)(sizeof(prefix) - 1u);
                if (plen < s->caret) {
                    while (plen > 0u && (((uint8_t)s->buf[plen] & 0xC0u) == 0x80u)) plen--;
                }
                combo_copy(prefix, s->buf, plen);
                prefix[plen] = '\0';
                egui__paint_str_at(ctx, buf, stride, tile, &tclip,
                                   (int16_t)(text_box.x1 - sx), pen_y,
                                   prefix, st->font_size, fg);
            }
            int16_t ime_w = 0, ime_caret_x = cx;
            egui__paint_ime_comp(ctx, buf, stride, tile, &tclip, cx, pen_y, lh, st->font_size,
                                 fg, EGUI_COL(0x25u, 0x63u, 0xEBu), &ime_w, &ime_caret_x);
            int16_t tail_x = (int16_t)(cx + ime_w);
            if (s->buf && s->caret < s->len) {
                egui__paint_str_at(ctx, buf, stride, tile, &tclip, tail_x, pen_y,
                                   s->buf + s->caret, st->font_size, fg);
            }
            GuiRect caret_r = { ime_caret_x, pen_y, (int16_t)(ime_caret_x + 1),
                                (int16_t)(pen_y + lh - 1) };
            egui_draw_rect(buf, stride, tile, &tclip, caret_r, fg);
#endif
        } else {
            if (s && s->buf && s->len > 0u) {
                if (focused && s->caret != s->sel_anchor) {
                    uint16_t sa = (s->sel_anchor < s->caret) ? s->sel_anchor : s->caret;
                    uint16_t sb = (s->sel_anchor > s->caret) ? s->sel_anchor : s->caret;
                    int16_t x_a = (int16_t)(text_box.x1 + egui__caret_x(ctx, s->buf, sa, st->font_size) - sx);
                    int16_t x_b = (int16_t)(text_box.x1 + egui__caret_x(ctx, s->buf, sb, st->font_size) - sx - 1);
                    if (x_a <= x_b) {
                        GuiColor sel_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x452563EBu : 0xBDFEu);
                        GuiRect sr = { x_a, pen_y, x_b, (int16_t)(pen_y + lh - 1) };
                        egui_draw_rect(buf, stride, tile, &tclip, sr, sel_c);
                    }
                }
                egui__paint_str_at(ctx, buf, stride, tile, &tclip,
                                   (int16_t)(text_box.x1 - sx), pen_y,
                                   s->buf, st->font_size, fg);
            } else if (s && s->placeholder && s->placeholder[0]) {
                egui__paint_str_at(ctx, buf, stride, tile, &tclip,
                                   text_box.x1, pen_y,
                                   s->placeholder, st->font_size, ph_c);
            }
            if (focused && editable) {
                GuiRect caret_r = { cx, pen_y, (int16_t)(cx + 1), (int16_t)(pen_y + lh - 1) };
                egui_draw_rect(buf, stride, tile, &tclip, caret_r, fg);
            }
        }
    }

    int16_t div_x = (int16_t)(ax1 - 1);
    if (div_x > n->x + inset && n->h > 8) {
        egui_draw_line(buf, stride, tile, clip, div_x, (int16_t)(n->y + 4),
                       div_x, (int16_t)(n->y + n->h - 5), 1u,
                       EGUI_COL(0xE2, 0xE8, 0xF0));
    }

    int16_t acx = (int16_t)((ax1 + n->x + n->w - 1 - inset) / 2);
    int16_t acy = (int16_t)(n->y + n->h / 2);
    GuiColor chev_c = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : EGUI_COL(0x47, 0x55, 0x69);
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

/* egui__combobox_paint_popup - render the open popup as a top-level
 * overlay (called after all nodes have been painted).
 *
 * 1. White (or CSS background, darkened in 32-bit mode when alpha
 *    < 240) rounded rect + 1px border.
 * 2. One row per visible item: the hovered or selected row gets a
 *    translucent blue rounded highlight; all rows show the item's
 *    label left-padded by the node's padding (6px default).
 * 3. A proportional scrollbar thumb on the right when the filtered
 *    list exceeds the visible row count; the thumb position tracks
 *    scroll_item.
 */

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
    GuiColor bg = st.has_bg ? st.bg_color : EGUI_COL(0xFF, 0xFF, 0xFF);
#if EGUI_COLOR_DEPTH == 32
    if (((bg >> 24) & 0xFFu) < 240u) bg |= 0xFF000000u;
#endif
    GuiColor edge = st.border_w ? st.border_color : EGUI_COL(0x94, 0xA3, 0xB8);
    uint8_t rad = st.radius ? st.radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, &tile, &pclip, pr, rad, bg);
    egui_draw_rrect_border(buf, stride, &tile, &pclip, pr, rad, 1u, edge);

    uint16_t fcnt = egui_combobox_filtered_count(ctx, idx);
    bool has_sb = (fcnt > vis);
    int16_t right_pad = has_sb ? 8 : 4;
    int16_t text_pad = (st.pad > 0) ? (int16_t)st.pad : 6;
    GuiColor fg = (st.text_color != EGUI_COLOR_WHITE)
                      ? st.text_color
                      : EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor hi_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor sel_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x402563EBu : 0xAD5Fu);

    uint16_t eff_scroll = s->scroll_item;
    if (fcnt <= vis) eff_scroll = 0u;
    else if (eff_scroll > (uint16_t)(fcnt - vis)) eff_scroll = (uint16_t)(fcnt - vis);

    for (uint16_t r = 0u; r < vis; r++) {
        uint16_t vis_i = (uint16_t)(eff_scroll + r);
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
            int32_t th_y1 = tr_y1 + ((tr_h - th_h) * (int32_t)eff_scroll) / max_s;
            GuiRect thumb = { tr_x1, (int16_t)th_y1, (int16_t)(tr_x1 + 2),
                              (int16_t)(th_y1 + th_h - 1) };
            egui_draw_rect(buf, stride, &tile, &pclip, thumb, EGUI_COL(0x94, 0xA3, 0xB8));
        }
    }
}

/* egui_combobox_bind - attach the host-owned edit buffer to the
 * combo box. `buf` must outlive the widget; its current content
 * (up to cap-1 bytes) is adopted and the caret is placed at the
 * end. A new slot is claimed when none is bound yet. Returns false
 * when the node is not a live TAG_COMBOBOX or the buffer is
 * invalid. */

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
    s->sel_anchor = len;
    s->scroll_x = 0;
    s->placeholder = placeholder;
    combo_sync_scroll(ctx, &ctx->nodes[idx], s);
    egui_invalidate_node(ctx, idx);
    return true;
}

/* egui_combobox_set_items - replace the option list. `items` must
 * outlive the widget; a NULL list disables the popup (item_count
 * = 0). The selection and hover are reset when the list shrinks.
 * A new slot is claimed when none is bound yet. */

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
    if (ctx->open_combo == idx && egui_combobox_filtered_count(ctx, idx) == 0u) {
        egui_combobox_close(ctx);
    }
    egui_invalidate_node(ctx, idx);
    return true;
}

/* egui_combobox_set_text - programmatic text write: replaces the
 * buffer content (truncated to cap-1). The selection is cleared and
 * the filter re-synced. No-op when no buffer is attached. */

void egui_combobox_set_text(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    GuiComboboxSlot *s = find_combo_slot(ctx, idx);
    if (!s || !s->buf) return;
    if (combo_write_buf(s, text)) {
        s->selected = -1;
        s->scroll_item = 0u;
        combo_sync_scroll(ctx, &ctx->nodes[idx], s);
        if (ctx->open_combo == idx && egui_combobox_filtered_count(ctx, idx) == 0u) {
            egui_combobox_close(ctx);
        }
        egui_invalidate_node(ctx, idx);
    }
}

/* egui_combobox_get_text - read the current buffer content; empty
 * string when no buffer is attached. */

const char *egui_combobox_get_text(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    return (s && s->buf) ? s->buf : "";
}

bool egui_combobox_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    if (!s || !s->buf || s->caret == s->sel_anchor) return false;
    uint16_t a = (s->sel_anchor < s->caret) ? s->sel_anchor : s->caret;
    uint16_t b = (s->sel_anchor > s->caret) ? s->sel_anchor : s->caret;
    if (start) *start = a;
    if (end) *end = b;
    return true;
}

/* egui_combobox_set_selected - set the selected item index.
 * Negative or out-of-range indices clear the selection. When a
 * buffer is attached, the selected item's label is written into it
 * (truncated) and the filter re-synced. */

void egui_combobox_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) return;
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

/* egui_combobox_get_selected - read the selected item index (-1
 * when none selected or the slot is unbound). */

int32_t egui_combobox_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    return s ? s->selected : -1;
}

/* egui_combobox_set_flags - replace the flag byte
 * (EGUI_COMBO_READONLY | EGUI_COMBO_STRICT | EGUI_COMBO_OPEN_ON_
 * TYPE). No-op when already that value. */

void egui_combobox_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COMBOBOX) return;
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
    if (!s || s->flags == flags) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

/* egui_combobox_get_flags - read the flag byte (0 when the slot is
 * unbound). */

uint8_t egui_combobox_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiComboboxSlot *s = find_combo_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

/* egui_combobox_open - open this combo box's popup. Closes any
 * other open popup (including select popups) first. No-op when the
 * item list is empty or the filter yields zero matches. Invalidates
 * the popup rect and the field. */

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

/* egui_combobox_close - close the currently-open combo box popup
 * (ctx->open_combo). No-op when none is open. Invalidates the
 * popup rect and the field node; resets the hover. */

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

/* egui_combobox_is_open - whether this node's popup is currently
 * open. */

bool egui_combobox_is_open(const GuiCtx *ctx, GuiIdx idx)
{
    return egui__combobox_has_popup(ctx) && ctx->open_combo == idx;
}

/* egui_combobox_filtered_count - the number of items that match the
 * current buffer content (case-insensitive substring; an empty
 * buffer matches all items). 0 when no items are bound. */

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

/* egui_combobox_filtered_item - the original item index of the
 * visible_idx-th item in the filtered list; -1 when out of range
 * or no items are bound. */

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

/* egui_combobox_popup_rect - the popup's screen rectangle and
 * geometry, resolved from the current filter state.
 *
 * The popup is anchored 3px below the field (or 3px above when it
 * would overflow the screen bottom and the field is high enough).
 * Each visible row is the font line height + 10px, clamped to a
 * minimum of 24px (desktop) / 20px (embedded); the popup shows at
 * most EGUI_COMBO_MAX_VISIBLE rows plus an 8px top/bottom margin.
 * The rect is clamped to the screen. Returns false when the node
 * is dead/unlaid-out or the filter yields zero matches.
 *
 * Out-params may be NULL.
 */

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
    int32_t avail_h = (int32_t)y2 - y1 + 1 - 8;
    int32_t fit_i = (avail_h >= ih) ? (avail_h / ih) : 1;
    if (fit_i < (int32_t)vis) vis = (uint16_t)fit_i;

    if (out_rect) *out_rect = (GuiRect) { x1, y1, x2, y2 };
    if (out_item_h) *out_item_h = ih;
    if (out_visible_count) *out_visible_count = vis;
    return true;
}

/* egui_combobox_set_callbacks - install the on_select and on_change
 * callbacks (NULL clears them). A new slot is claimed when none is
 * bound yet. */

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

#else
typedef int egui_disabled_tu_combobox_t;
#endif /* EGUI_USE_COMBOBOX */
