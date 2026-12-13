/*
 * egui_nav_widgets.c - Segmented, Chip, Breadcrumb and Pagination widgets.
 *
 * Four small navigation controls sharing one set of per-node slots stored on
 * the GuiCtx (fixed pools, no allocation):
 *
 *   - Segmented (TAG_SEGMENTED):  a horizontal group of buttons where
 *     exactly one option is selected; items are laid out as equal-width
 *     cells and switching is animated by a blue "pill" on the active item.
 *
 *   - Chip (TAG_CHIP):            a small rounded label that can be checked
 *     (toggle ST_CHECKED on click) and/or closable (a trailing "x" hit
 *     area fires the on_close callback).
 *
 *   - Breadcrumb (TAG_BREADCRUMB): a path of labels separated by a
 *     configurable separator string; every item except the last is a
 *     clickable link that fires on_select.
 *
 *   - Pagination (TAG_PAGINATION): a 1-based page control with prev/next
 *     buttons, a windowed set of numeric buttons and "..." ellipsis slots.
 *
 * Each widget exposes an egui__*_<widget>_<verb> set (measure / hover /
 * click / key / paint) called by the generic event dispatch, plus a small
 * public egui_<widget>_* API for external configuration and state.
 */
#include "core/egui_internal.h"

#include <stddef.h>

/* ----- Shared helpers ----- */

/*
 * Pick a compile-time default color matching the active pixel format.
 * 32-bit mode: the 0xAARRGGBB `argb` value; 16-bit mode: the RGB565
 * `rgb565` value.
 */
static GuiColor nav_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

/*
 * Format an unsigned value into `buf` in decimal, without stdio.
 * Digits are produced in reverse into a scratch buffer and copied back,
 * truncating silently when `cap` is too small (the NUL is always written
 * when cap >= 2).  `cap` == 0 or a NULL buffer is a safe no-op.
 */
static void nav_fmt_uint(uint16_t v, char *buf, uint16_t cap)
{
    if (!buf || cap == 0u) return;
    char rev[8];
    uint16_t rn = 0u;
    if (v == 0u) {
        rev[rn++] = '0';
    } else {
        while (v > 0u && rn < (uint16_t)sizeof(rev)) {
            rev[rn++] = (char)('0' + (v % 10u));
            v = (uint16_t)(v / 10u);
        }
    }
    uint16_t p = 0u;
    while (rn > 0u && p + 1u < cap) buf[p++] = rev[--rn];
    buf[p] = '\0';
}

/*
 * Pixel width of a UTF-8 string at `font_size` (0 = default size).
 * Returns 0 for NULL/empty strings; height is measured too but dropped,
 * callers only care about width for layout.
 */
static int16_t nav_str_w(const GuiCtx *ctx, const char *s, uint8_t font_size)
{
    int16_t w = 0, h = 0;
    if (!s || !s[0]) return 0;
    egui_measure_text(ctx, s, font_size, &w, &h);
    return w;
}

/* ============================================================ Segmented */

/*
 * Reset a segmented-control slot to its pristine state: no node link, no
 * options, zero count/selection, no hover, no callback.
 */
static void seg_reset(GuiSegmentedSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->options = (const char *const *)0;
    s->count = 0u;
    s->selected = 0u;
    s->hover_idx = -1;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

/*
 * Look up the segmented slot claiming node `idx`.
 * Returns: the GuiSegmentedSlot*, or NULL when `idx` is dead, is not a
 *          TAG_SEGMENTED node, or no slot in the pool claims it.
 */
static GuiSegmentedSlot *find_seg(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SEGMENTED) {
        return (GuiSegmentedSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SEGMENTEDS; i++) {
        if (ctx->segmenteds[i].node == idx) return &ctx->segmenteds[i];
    }
    return (GuiSegmentedSlot *)0;
}

/*
 * const-variant of find_seg for read-only (measure/paint) paths.
 * Returns: const GuiSegmentedSlot* or NULL as find_seg.
 */
static const GuiSegmentedSlot *find_seg_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SEGMENTED) {
        return (const GuiSegmentedSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SEGMENTEDS; i++) {
        if (ctx->segmenteds[i].node == idx) return &ctx->segmenteds[i];
    }
    return (const GuiSegmentedSlot *)0;
}

/*
 * Find-or-create the segmented slot for node `idx`.
 * Returns: the claimed GuiSegmentedSlot*, freshly seg_reset() if a free
 *          pool entry had to be claimed; NULL when `idx` is not a live
 *          TAG_SEGMENTED node or the pool (EGUI_MAX_SEGMENTEDS) is full.
 * Side effects: may reset one free pool entry and link its node field.
 */
static GuiSegmentedSlot *ensure_seg(GuiCtx *ctx, GuiIdx idx)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SEGMENTED) {
        return (GuiSegmentedSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_SEGMENTEDS; i++) {
        if (ctx->segmenteds[i].node == EGUI_NULL_IDX) {
            seg_reset(&ctx->segmenteds[i]);
            ctx->segmenteds[i].node = idx;
            return &ctx->segmenteds[i];
        }
    }
    return (GuiSegmentedSlot *)0;
}

/*
 * Set the option list of a segmented control.
 * Params: options - array of count NUL-terminated labels; the array must
 *         outlive the node (stored by pointer, not copied);
 *         count   - number of options;
 *         selected- initial selection, clamped to [0, count-1] (0 when
 *                   count is 0).
 * Returns: true on success, false when the node is not a usable
 *          segmented slot.
 * Side effects: requests a relayout (option labels change the preferred
 *          width) and invalidates the node.
 */
bool egui_segmented_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                                uint16_t count, uint16_t selected)
{
    GuiSegmentedSlot *s = ensure_seg(ctx, idx);
    if (!s) return false;
    s->options = options;
    s->count = count;
    if (count == 0u) {
        s->selected = 0u;
    } else {
        s->selected = (selected < count) ? selected : (uint16_t)(count - 1u);
    }
    s->hover_idx = -1;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Internal selection commit used by clicks and key navigation.
 * `sel` is clamped to [0, count-1]; when it differs from s->selected the
 * selection is updated, the node is invalidated and s->on_change is fired
 * (when registered) with the new index.
 */
static void seg_commit(GuiCtx *ctx, GuiIdx idx, GuiSegmentedSlot *s, uint16_t sel)
{
    if (!s || s->count == 0u) return;
    if (sel >= s->count) sel = (uint16_t)(s->count - 1u);
    if (s->selected != sel) {
        s->selected = sel;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, sel, ctx->user_data);
    }
}

/*
 * Select an option from the outside.  `index` is clamped to the option
 * count; only repainted when the selection actually changes.  No
 * on_change callback is fired (programmatic set, not a user action).
 */
void egui_segmented_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (!s || s->count == 0u) return;
    if (index >= s->count) index = (uint16_t)(s->count - 1u);
    if (s->selected != index) {
        s->selected = index;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Get the currently selected option index (0 when no slot/empty).
 */
uint16_t egui_segmented_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiSegmentedSlot *s = find_seg_c(ctx, idx);
    return s ? s->selected : 0u;
}

/*
 * Register the on_change callback fired on user-initiated selection
 * changes (click / arrow keys).  May be NULL to clear it.
 */
void egui_segmented_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                  void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    GuiSegmentedSlot *s = ensure_seg(ctx, idx);
    if (s) s->on_change = on_change;
}

/*
 * Compute the on-screen rect of one segmented cell.
 * Params: item_idx - 0-based option index; out_rect - receives {x1,y1,x2,y2}.
 * Returns: false when the node is not a live segmented node, the option
 *          does not exist, or the node's inner box is empty.
 * Layout math: the usable box is the node rect inset by
 * (st.border_w + 3) pixels on every side; it is split into s->count
 * equal-width columns, the last one absorbing the division remainder.
 */
bool egui_segmented_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_idx, GuiRect *out_rect)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_SEGMENTED) return false;
    const GuiSegmentedSlot *s = find_seg_c(ctx, idx);
    if (!s || item_idx >= s->count) return false;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t pad = (int16_t)(st.border_w + 3);
    int16_t ix1 = (int16_t)(n->x + pad);
    int16_t iy1 = (int16_t)(n->y + pad);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - pad);
    int16_t iy2 = (int16_t)(n->y + n->h - 1 - pad);
    if (ix2 < ix1 || iy2 < iy1) return false;
    int32_t iw = (int32_t)ix2 - ix1 + 1;
    // Equal cell widths: integer division; the last cell is widened so the
    // track is fully covered by the cells.
    int16_t sx1 = (int16_t)(ix1 + ((int32_t)item_idx * iw) / s->count);
    int16_t sx2 = (int16_t)(ix1 + (((int32_t)item_idx + 1) * iw) / s->count - 1);
    if (sx2 < sx1) sx2 = sx1;
    if (out_rect) *out_rect = (GuiRect) { sx1, iy1, sx2, iy2 };
    return true;
}

/*
 * Auto-size the widget for layout.
 * Writes *out_w / *out_h: height is the font line height + 14 px, clamped
 * to a minimum of 32 px (desktop) / 24 px (embedded); width is the widest
 * option label (+ 20 px padding, minimum 64 / 44 px per cell) times the
 * option count (+ 8 px total).  With no options a 2-cell default is used.
 */
void egui__segmented_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                             int32_t *out_w, int32_t *out_h)
{
    const GuiSegmentedSlot *s = find_seg_c(ctx, idx);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int32_t h = (int32_t)lh + 14;
    if (h < (EGUI_DESKTOP ? 32 : 24)) h = EGUI_DESKTOP ? 32 : 24;
    int32_t max_iw = EGUI_DESKTOP ? 64 : 44;
    uint16_t cnt = (s && s->count > 0u) ? s->count : 2u;
    if (s && s->options) {
        for (uint16_t i = 0u; i < s->count; i++) {
            int32_t w = (int32_t)nav_str_w(ctx, s->options[i], st->font_size) + 20;
            if (w > max_iw) max_iw = w;
        }
    }
    *out_w = max_iw * (int32_t)cnt + 8;
    *out_h = h;
}

/*
 * Move the pointer hover state over the cells.  Hit-tests every cell in
 * order; only rewrites hover_idx (and repaints) when the hovered cell
 * changed.  (x, y) are screen-pixel coordinates.
 */
void egui__segmented_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (!s) return;
    int16_t nh = -1;
    for (uint16_t i = 0u; i < s->count; i++) {
        GuiRect r;
        if (egui_segmented_item_rect(ctx, idx, i, &r) && egui__pt_in_rect(r, x, y)) {
            nh = (int16_t)i;
            break;
        }
    }
    if (s->hover_idx != nh) {
        s->hover_idx = nh;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Clear the hover state (pointer left the node); repaints only when a
 * hover was actually tracked.
 */
void egui__segmented_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (s && s->hover_idx != -1) {
        s->hover_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Pointer click: select the cell under (x, y) via seg_commit(), which
 * fires on_change when the selection changes.  Clicks in the inter-cell
 * gaps do nothing.
 */
void egui__segmented_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (!s || s->count == 0u) return;
    for (uint16_t i = 0u; i < s->count; i++) {
        GuiRect r;
        if (egui_segmented_item_rect(ctx, idx, i, &r) && egui__pt_in_rect(r, x, y)) {
            seg_commit(ctx, idx, s, i);
            return;
        }
    }
}

/*
 * Keyboard navigation: LEFT/UP -> previous option (clamped at 0),
 * RIGHT/DOWN -> next option (clamped at count-1), HOME -> first,
 * END -> last.  All of them go through seg_commit(), so repeated presses
 * on the same option do not re-fire on_change.
 */
void egui__segmented_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (!s || s->count == 0u) return;
    if (key == EGUI_KEY_LEFT || key == EGUI_KEY_UP) {
        uint16_t prev = (s->selected > 0u) ? (uint16_t)(s->selected - 1u) : 0u;
        seg_commit(ctx, idx, s, prev);
    } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_DOWN) {
        uint16_t nxt = (uint16_t)(s->selected + 1u);
        if (nxt >= s->count) nxt = (uint16_t)(s->count - 1u);
        seg_commit(ctx, idx, s, nxt);
    } else if (key == EGUI_KEY_HOME) {
        seg_commit(ctx, idx, s, 0u);
    } else if (key == EGUI_KEY_END) {
        seg_commit(ctx, idx, s, (uint16_t)(s->count - 1u));
    }
}

/*
 * Paint the segmented control.
 * Draws the track (rounded rect in st->bg_color or #E2E8F0, with a
 * 1px border in st->border_color or #CBD5E1), then each cell:
 *   - selected cell: blue pill (#2563EB), white label;
 *   - hovered cell: light pill (#F1F5F9), normal label;
 *   - other cells: transparent (track shows through), normal label.
 * Cell radius is the track radius - 2.  A blue 1px focus ring is drawn
 * when the node has ST_FOCUSED.
 */
void egui__segmented_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip,
                           const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 8u : 6u);
    GuiColor track_c = st->has_bg ? st->bg_color : nav_col(0xFFE2E8F0u, 0xE73Cu);
    GuiColor border_c = st->border_w ? st->border_color : nav_col(0xFFCBD5E1u, 0xCE79u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, track_c);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, border_c);

    const GuiSegmentedSlot *s = find_seg_c(ctx, idx);
    if (!s || s->count == 0u) return;

    GuiColor pill_sel = nav_col(0xFF2563EBu, 0x231Du);
    GuiColor pill_hov = nav_col(0xFFF1F5F9u, 0xF7BEu);
    GuiColor fg_norm = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : nav_col(0xFF334155u, 0x3186u);
    GuiColor fg_sel = EGUI_COLOR_WHITE;
    uint8_t irad = (rad > 2u) ? (uint8_t)(rad - 2u) : 2u;

    for (uint16_t i = 0u; i < s->count; i++) {
        GuiRect ir;
        if (!egui_segmented_item_rect(ctx, idx, i, &ir)) continue;
        bool is_sel = (i == s->selected);
        bool is_hov = (!is_sel && s->hover_idx == (int16_t)i);
        if (is_sel) {
            egui_draw_rrect(buf, stride, tile, clip, ir, irad, pill_sel);
        } else if (is_hov) {
            egui_draw_rrect(buf, stride, tile, clip, ir, irad, pill_hov);
        }
        const char *txt = (s->options && s->options[i]) ? s->options[i] : "";
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, ir, txt, st->font_size,
                               is_sel ? fg_sel : fg_norm, TEXT_ALIGN_CENTER);
    }

    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, 1u, pill_sel);
    }
}

/* ============================================================ Chip */

/*
 * Reset a chip slot to its pristine state: no node link, no flags
 * (EGUI_CHIP_CHECKABLE / EGUI_CHIP_CLOSABLE both off), no close-hover,
 * no close callback.
 */
static void chip_reset(GuiChipSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->flags = 0u;
    s->hover_close = 0u;
    s->on_close = (void (*)(GuiIdx, void *))0;
}

/*
 * Look up the chip slot claiming node `idx`.
 * Returns: the GuiChipSlot*, or NULL when `idx` is dead, is not a
 *          TAG_CHIP node, or no slot in the pool claims it.
 */
static GuiChipSlot *find_chip(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return (GuiChipSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) {
        if (ctx->chips[i].node == idx) return &ctx->chips[i];
    }
    return (GuiChipSlot *)0;
}

/*
 * const-variant of find_chip for read-only (measure/paint) paths.
 * Returns: const GuiChipSlot* or NULL as find_chip.
 */
static const GuiChipSlot *find_chip_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return (const GuiChipSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) {
        if (ctx->chips[i].node == idx) return &ctx->chips[i];
    }
    return (const GuiChipSlot *)0;
}

/*
 * Find-or-create the chip slot for node `idx`.
 * Returns: the claimed GuiChipSlot*, freshly chip_reset() when a free
 *          pool entry was claimed; NULL when `idx` is not a live TAG_CHIP
 *          node or the pool (EGUI_MAX_CHIPS) is exhausted.
 */
static GuiChipSlot *ensure_chip(GuiCtx *ctx, GuiIdx idx)
{
    GuiChipSlot *s = find_chip(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return (GuiChipSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) {
        if (ctx->chips[i].node == EGUI_NULL_IDX) {
            chip_reset(&ctx->chips[i]);
            ctx->chips[i].node = idx;
            return &ctx->chips[i];
        }
    }
    return (GuiChipSlot *)0;
}

/*
 * Set the chip behavior flags.
 * Params: flags - any combination of EGUI_CHIP_CHECKABLE (click toggles
 *         ST_CHECKED) and EGUI_CHIP_CLOSABLE (a trailing "x" hit area
 *         fires on_close).
 * Side effects: on change, requests a relayout (the closable variant needs
 *          extra width) and invalidates the node.
 */
void egui_chip_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiChipSlot *s = ensure_chip(ctx, idx);
    if (!s) return;
    if (s->flags != flags) {
        s->flags = flags;
        egui_request_relayout(ctx);
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Set the checked state from the outside (programmatic, no callback).
 * No-op unless `idx` is a live TAG_CHIP node.
 */
void egui_chip_set_checked(GuiCtx *ctx, GuiIdx idx, bool checked)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return;
    egui_set_state(ctx, idx, ST_CHECKED, checked);
}

/*
 * Get the checked state.  Returns false for dead/non-chip nodes.
 */
bool egui_chip_is_checked(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return false;
    return (ctx->nodes[idx].state & ST_CHECKED) != 0u;
}

/*
 * Register the on_close callback fired when the close button is clicked
 * (or BACKSPACE/DELETE is pressed on a closable chip).  NULL clears it.
 * The chip itself is not destroyed; the application owns the removal.
 */
void egui_chip_set_on_close(GuiCtx *ctx, GuiIdx idx, void (*on_close)(GuiIdx node, void *user))
{
    GuiChipSlot *s = ensure_chip(ctx, idx);
    if (s) s->on_close = on_close;
}

/*
 * Compute the on-screen rect of the chip's trailing close button.
 * Returns: false when the chip is not closable (EGUI_CHIP_CLOSABLE not in
 *          the slot flags) or the node is too small to fit it
 *          (needs w >= 24 and h >= 16).
 * The button is a square (16 px desktop / 12 px embedded, shrunk to fit
 * the chip height, minimum 10 px) flush to the right edge (6 px inset)
 * and vertically centered.
 */
bool egui_chip_close_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return false;
    const GuiChipSlot *s = find_chip_c(ctx, idx);
    if (!s || (s->flags & EGUI_CHIP_CLOSABLE) == 0u) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w < 24 || n->h < 16) return false;
    int16_t sz = EGUI_DESKTOP ? 16 : 12;
    if (sz > n->h - 6) sz = (int16_t)(n->h - 6);
    if (sz < 10) sz = 10;
    int16_t rx2 = (int16_t)(n->x + n->w - 1 - 6);
    int16_t rx1 = (int16_t)(rx2 - sz + 1);
    int16_t ry1 = (int16_t)(n->y + (n->h - sz) / 2);
    int16_t ry2 = (int16_t)(ry1 + sz - 1);
    if (out_rect) *out_rect = (GuiRect) { rx1, ry1, rx2, ry2 };
    return true;
}

/*
 * Auto-size the chip for layout.
 * Writes *out_w / *out_h: height is the font line height + 10 px, clamped
 * to 28 px (desktop) / 22 px (embedded); width is the label width + 20 px
 * padding, + 20/16 px more for the close button when the chip is
 * closable, with an absolute minimum width of 36 px.
 */
void egui__chip_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                        int32_t *out_w, int32_t *out_h)
{
    const GuiNode *n = &ctx->nodes[idx];
    const GuiChipSlot *s = find_chip_c(ctx, idx);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t tw = nav_str_w(ctx, n->text, st->font_size);
    int32_t h = (int32_t)lh + 10;
    if (h < (EGUI_DESKTOP ? 28 : 22)) h = EGUI_DESKTOP ? 28 : 22;
    int32_t w = (int32_t)tw + 20;
    if (s && (s->flags & EGUI_CHIP_CLOSABLE)) w += EGUI_DESKTOP ? 20 : 16;
    if (w < 36) w = 36;
    *out_w = w;
    *out_h = h;
}

/*
 * Pointer hover: track whether the close button is under the pointer so
 * paint can highlight it.  Only rewrites hover_close (and repaints) when
 * the hover state actually changed.  (x, y) are screen pixels.
 */
void egui__chip_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiChipSlot *s = find_chip(ctx, idx);
    if (!s) return;
    GuiRect cr;
    uint8_t hc = (egui_chip_close_rect(ctx, idx, &cr) && egui__pt_in_rect(cr, x, y)) ? 1u : 0u;
    if (s->hover_close != hc) {
        s->hover_close = hc;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Clear the close-button hover state; repaints only when it was set.
 */
void egui__chip_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiChipSlot *s = find_chip(ctx, idx);
    if (s && s->hover_close != 0u) {
        s->hover_close = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Pointer click inside the chip.
 * Returns: true when the click hit the chip body (it may have toggled
 *          ST_CHECKED on checkable chips), false when it hit the close
 *          button (on_close was fired and the click was consumed).
 */
bool egui__chip_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiChipSlot *s = find_chip(ctx, idx);
    GuiRect cr;
    if (s && (s->flags & EGUI_CHIP_CLOSABLE) && egui_chip_close_rect(ctx, idx, &cr) &&
        egui__pt_in_rect(cr, x, y)) {
        if (s->on_close) s->on_close(idx, ctx->user_data);
        return false;
    }
    if (s && (s->flags & EGUI_CHIP_CHECKABLE)) {
        egui_toggle_state(ctx, idx, ST_CHECKED);
    }
    return true;
}

/*
 * Keyboard handling.
 *   ENTER / SPACE: toggle ST_CHECKED on checkable chips, then always
 *                  forward the press to the node's on_click callback so
 *                  apps can treat a keyboard activation like a click.
 *   BACKSPACE / DELETE: on closable chips fire on_close (the application
 *                  is responsible for removing the node afterwards).
 */
void egui__chip_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiChipSlot *s = find_chip(ctx, idx);
    if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        if (s && (s->flags & EGUI_CHIP_CHECKABLE)) egui_toggle_state(ctx, idx, ST_CHECKED);
        if (ctx->nodes[idx].on_click) ctx->nodes[idx].on_click(idx, ctx->user_data);
    } else if ((key == EGUI_KEY_BACKSPACE || key == EGUI_KEY_DELETE) &&
               s && (s->flags & EGUI_CHIP_CLOSABLE) && s->on_close) {
        s->on_close(idx, ctx->user_data);
    }
}

/*
 * Paint the chip.
 * Corner radius is st->radius or half the chip height (pill shape).
 * Fill priority: checked -> light blue (#DBEAFE); hovered -> gray
 * (#E2E8F0); otherwise st->bg_color or #F1F5F9.  Border: blue
 * (#2563EB) when checked, else st->border_color or #CBD5E1.
 * The label is centered, or left-aligned with 4 px clearance when a
 * close button follows it.  The close button (when closable) is an "x"
 * drawn with two crossing 1px lines, highlighted with a filled gray
 * circle (#94A3B8) on hover.  A blue focus ring is drawn on ST_FOCUSED.
 */
void egui__chip_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip,
                      const GuiNode *n, const CssComputed *st)
{
    const GuiChipSlot *s = find_chip_c(ctx, idx);
    bool checked = (n->state & ST_CHECKED) != 0u;
    bool hovered = (n->state & ST_HOVERED) != 0u;
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    int16_t half_h = (int16_t)(n->h / 2);
    uint8_t rad = st->radius ? st->radius : (uint8_t)(half_h > 255 ? 255 : half_h);

    GuiColor bg = checked ? nav_col(0xFFDBEAFEu, 0xD6FFu)
                          : (hovered ? nav_col(0xFFE2E8F0u, 0xE73Cu)
                                     : (st->has_bg ? st->bg_color : nav_col(0xFFF1F5F9u, 0xF7BEu)));
    GuiColor bd = checked ? nav_col(0xFF2563EBu, 0x231Du)
                          : (st->border_w ? st->border_color : nav_col(0xFFCBD5E1u, 0xCE79u));
    GuiColor fg = checked ? nav_col(0xFF1D4ED8u, 0x1A7Bu)
                          : ((st->text_color != EGUI_COLOR_WHITE)
                                 ? st->text_color
                                 : nav_col(0xFF0F172Au, 0x0841u));

    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, bd);

    GuiRect cr;
    bool has_close = (s && (s->flags & EGUI_CHIP_CLOSABLE) && egui_chip_close_rect(ctx, idx, &cr));
    int16_t text_x1 = (int16_t)(n->x + 10);
    int16_t text_x2 = has_close ? (int16_t)(cr.x1 - 4) : (int16_t)(n->x + n->w - 1 - 10);
    if (text_x2 >= text_x1 && n->text) {
        GuiRect tb = { text_x1, n->y, text_x2, (int16_t)(n->y + n->h - 1) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tb, n->text, st->font_size, fg,
                               has_close ? TEXT_ALIGN_LEFT : TEXT_ALIGN_CENTER);
    }

    if (has_close) {
        if (s->hover_close) {
            int16_t cr_r = (int16_t)((cr.x2 - cr.x1 + 1) / 2);
            egui_draw_circle(buf, stride, tile, clip, (int16_t)((cr.x1 + cr.x2) / 2),
                             (int16_t)((cr.y1 + cr.y2) / 2), cr_r,
                             nav_col(0xFF94A3B8u, 0x94B2u), true);
        }
        int16_t pad = 3;
        int16_t x1 = (int16_t)(cr.x1 + pad), y1 = (int16_t)(cr.y1 + pad);
        int16_t x2 = (int16_t)(cr.x2 - pad), y2 = (int16_t)(cr.y2 - pad);
        if (x2 >= x1 && y2 >= y1) {
            egui_draw_line(buf, stride, tile, clip, x1, y1, x2, y2, 1u, fg);
            egui_draw_line(buf, stride, tile, clip, x1, y2, x2, y1, 1u, fg);
        }
    }

    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, 1u, nav_col(0xFF2563EBu, 0x231Du));
    }
}

/* ============================================================ Breadcrumb */

/*
 * Reset a breadcrumb slot: no node link, no items, default "/" separator,
 * no hover, no callback.
 */
static void bc_reset(GuiBreadcrumbSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->items = (const char *const *)0;
    s->count = 0u;
    s->hover_idx = -1;
    s->separator = "/";
    s->on_select = (void (*)(GuiIdx, uint16_t, void *))0;
}

/*
 * Look up the breadcrumb slot claiming node `idx`.
 * Returns: the GuiBreadcrumbSlot*, or NULL when `idx` is dead, is not a
 *          TAG_BREADCRUMB node, or no slot in the pool claims it.
 */
static GuiBreadcrumbSlot *find_bc(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_BREADCRUMB) {
        return (GuiBreadcrumbSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_BREADCRUMBS; i++) {
        if (ctx->breadcrumbs[i].node == idx) return &ctx->breadcrumbs[i];
    }
    return (GuiBreadcrumbSlot *)0;
}

/*
 * const-variant of find_bc for read-only (measure/paint) paths.
 * Returns: const GuiBreadcrumbSlot* or NULL as find_bc.
 */
static const GuiBreadcrumbSlot *find_bc_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_BREADCRUMB) {
        return (const GuiBreadcrumbSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_BREADCRUMBS; i++) {
        if (ctx->breadcrumbs[i].node == idx) return &ctx->breadcrumbs[i];
    }
    return (const GuiBreadcrumbSlot *)0;
}

/*
 * Find-or-create the breadcrumb slot for node `idx`.
 * Returns: the claimed GuiBreadcrumbSlot*, freshly bc_reset() when a free
 *          pool entry was claimed; NULL when `idx` is not a live
 *          TAG_BREADCRUMB node or the pool (EGUI_MAX_BREADCRUMBS) is full.
 */
static GuiBreadcrumbSlot *ensure_bc(GuiCtx *ctx, GuiIdx idx)
{
    GuiBreadcrumbSlot *s = find_bc(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_BREADCRUMB) {
        return (GuiBreadcrumbSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_BREADCRUMBS; i++) {
        if (ctx->breadcrumbs[i].node == EGUI_NULL_IDX) {
            bc_reset(&ctx->breadcrumbs[i]);
            ctx->breadcrumbs[i].node = idx;
            return &ctx->breadcrumbs[i];
        }
    }
    return (GuiBreadcrumbSlot *)0;
}

/*
 * Set the breadcrumb path items.
 * Params: items - array of count NUL-terminated labels; the array must
 *         outlive the node (stored by pointer, not copied).  The last item
 *         is rendered as the "leaf" (plain text, not a link).
 * Returns: true on success, false when the node is not a usable slot.
 * Side effects: resets the hover index, requests a relayout (the path
 *          width depends on the labels) and invalidates the node.
 */
bool egui_breadcrumb_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *items, uint16_t count)
{
    GuiBreadcrumbSlot *s = ensure_bc(ctx, idx);
    if (!s) return false;
    s->items = items;
    s->count = count;
    s->hover_idx = -1;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Set the separator string painted between items.  An empty or NULL
 * separator falls back to the default "/".  Requests a relayout because
 * the separator width affects the total path width.
 */
void egui_breadcrumb_set_separator(GuiCtx *ctx, GuiIdx idx, const char *separator)
{
    GuiBreadcrumbSlot *s = ensure_bc(ctx, idx);
    if (!s) return;
    s->separator = (separator && separator[0]) ? separator : "/";
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

/*
 * Register the on_select callback fired when a non-leaf item is clicked or
 * activated with ENTER/SPACE.  NULL clears it.
 */
void egui_breadcrumb_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_select)(GuiIdx node, uint16_t index, void *user))
{
    GuiBreadcrumbSlot *s = ensure_bc(ctx, idx);
    if (s) s->on_select = on_select;
}

/*
 * Compute the on-screen rect of one path item and the separator that
 * follows it.
 * Params: target_idx - 0-based item index; out_item - optional, receives
 *         the item rect; out_sep - optional, receives the separator rect
 *         that belongs between target_idx and target_idx+1.
 * Returns: false when the item does not exist, or the running x position
 *          already passed the usable right edge (the item would be
 *          clipped away entirely).
 * Layout math: items run left to right from the node's inner left edge
 * (padding + border).  Each item is its label width + 8 px (minimum
 * 14 px), each separator is its width + 8 px (minimum 12 px).
 */
static bool bc_compute_item(const GuiCtx *ctx, const GuiBreadcrumbSlot *s, const GuiNode *n,
                            const CssComputed *st, uint16_t target_idx, GuiRect *out_item,
                            GuiRect *out_sep)
{
    if (!s || !s->items || target_idx >= s->count) return false;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t cur_x = (int16_t)(n->x + inset);
    int16_t max_x = (int16_t)(n->x + n->w - 1 - inset);
    const char *sep = (s->separator && s->separator[0]) ? s->separator : "/";
    int16_t sep_w = (int16_t)(nav_str_w(ctx, sep, st->font_size) + 8);
    if (sep_w < 12) sep_w = 12;

    for (uint16_t i = 0u; i < s->count; i++) {
        int16_t iw = (int16_t)(nav_str_w(ctx, s->items[i], st->font_size) + 8);
        if (iw < 14) iw = 14;
        int16_t x2 = (int16_t)(cur_x + iw - 1);
        if (x2 > max_x) x2 = max_x;
        if (i == target_idx) {
            if (x2 < cur_x) return false;
            if (out_item) {
                *out_item = (GuiRect) { cur_x, (int16_t)(n->y + inset), x2,
                                        (int16_t)(n->y + n->h - 1 - inset) };
            }
            if (out_sep) {
                int16_t sx1 = (int16_t)(x2 + 1);
                int16_t sx2 = (int16_t)(sx1 + sep_w - 1);
                if (sx2 > max_x) sx2 = max_x;
                *out_sep = (GuiRect) { sx1, (int16_t)(n->y + inset), sx2,
                                       (int16_t)(n->y + n->h - 1 - inset) };
            }
            return true;
        }
        cur_x = (int16_t)(cur_x + iw + sep_w);
        if (cur_x > max_x) return false;
    }
    return false;
}

/*
 * Public rect query used by hover/click: the on-screen rect of one
 * breadcrumb item (see bc_compute_item for the layout math).  Returns
 * false for dead/non-breadcrumb nodes, missing items, or items that fall
 * outside the usable area.
 */
bool egui_breadcrumb_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_idx, GuiRect *out_rect)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_BREADCRUMB) return false;
    const GuiBreadcrumbSlot *s = find_bc_c(ctx, idx);
    if (!s || item_idx >= s->count) return false;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    return bc_compute_item(ctx, s, n, &st, item_idx, out_rect, (GuiRect *)0);
}

/*
 * Auto-size the breadcrumb for layout.
 * Writes *out_w / *out_h: height is the font line height + 10 px clamped
 * to 28 px (desktop) / 22 px (embedded); width is the sum of every item
 * label (+ 8 px padding, min 14 px) plus every separator between items
 * (+ 8 px, min 12 px), with an absolute minimum width of 80 px.  With no
 * items the 16 px fallback is raised to that minimum.
 */
void egui__breadcrumb_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                              int32_t *out_w, int32_t *out_h)
{
    const GuiBreadcrumbSlot *s = find_bc_c(ctx, idx);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int32_t h = (int32_t)lh + 10;
    if (h < (EGUI_DESKTOP ? 28 : 22)) h = EGUI_DESKTOP ? 28 : 22;
    int32_t w = 16;
    if (s && s->items && s->count > 0u) {
        const char *sep = (s->separator && s->separator[0]) ? s->separator : "/";
        int16_t sep_w = (int16_t)(nav_str_w(ctx, sep, st->font_size) + 8);
        if (sep_w < 12) sep_w = 12;
        w = 0;
        for (uint16_t i = 0u; i < s->count; i++) {
            int16_t iw = (int16_t)(nav_str_w(ctx, s->items[i], st->font_size) + 8);
            if (iw < 14) iw = 14;
            w += iw;
            if (i + 1u < s->count) w += sep_w;
        }
    }
    if (w < 80) w = 80;
    *out_w = w;
    *out_h = h;
}

/*
 * Move the hover state over the path.  Only items except the last (the
 * leaf is not a link) are hoverable; (x, y) are screen pixels.  The
 * state is rewritten and the node repainted only when the hovered item
 * changed.
 */
void egui__breadcrumb_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiBreadcrumbSlot *s = find_bc(ctx, idx);
    if (!s || s->count <= 1u) return;
    int16_t nh = -1;
    for (uint16_t i = 0u; i + 1u < s->count; i++) {
        GuiRect r;
        if (egui_breadcrumb_item_rect(ctx, idx, i, &r) && egui__pt_in_rect(r, x, y)) {
            nh = (int16_t)i;
            break;
        }
    }
    if (s->hover_idx != nh) {
        s->hover_idx = nh;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Clear the hover state (pointer left the node); repaints only when an
 * item was actually hovered.
 */
void egui__breadcrumb_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiBreadcrumbSlot *s = find_bc(ctx, idx);
    if (s && s->hover_idx != -1) {
        s->hover_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Pointer click: fires on_select for the first non-leaf item under
 * (x, y).  Clicks on the leaf or in the gaps do nothing.
 */
void egui__breadcrumb_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiBreadcrumbSlot *s = find_bc(ctx, idx);
    if (!s || s->count <= 1u) return;
    for (uint16_t i = 0u; i + 1u < s->count; i++) {
        GuiRect r;
        if (egui_breadcrumb_item_rect(ctx, idx, i, &r) && egui__pt_in_rect(r, x, y)) {
            if (s->on_select) s->on_select(idx, i, ctx->user_data);
            return;
        }
    }
}

/*
 * Keyboard navigation over the hoverable items (indices 0..count-2).
 *   LEFT  - move to the previous item; from no hover start at the last
 *           hoverable item (count-2).
 *   RIGHT - move to the next item; from no hover start at the first.
 *   ENTER / SPACE - activate the hovered item via on_select (no-op when
 *           nothing is hovered).
 */
void egui__breadcrumb_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiBreadcrumbSlot *s = find_bc(ctx, idx);
    if (!s || s->count <= 1u) return;
    int16_t max_i = (int16_t)(s->count - 2u);
    if (key == EGUI_KEY_LEFT) {
        if (s->hover_idx < 0) s->hover_idx = max_i;
        else if (s->hover_idx > 0) s->hover_idx--;
        egui_invalidate_node(ctx, idx);
    } else if (key == EGUI_KEY_RIGHT) {
        if (s->hover_idx < 0) s->hover_idx = 0;
        else if (s->hover_idx < max_i) s->hover_idx++;
        egui_invalidate_node(ctx, idx);
    } else if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        if (s->hover_idx >= 0 && (uint16_t)s->hover_idx + 1u < s->count && s->on_select) {
            s->on_select(idx, (uint16_t)s->hover_idx, ctx->user_data);
        }
    }
}

/*
 * Paint the breadcrumb path.
 * Optional panel background/border come from st (only drawn when the CSS
 * provides them).  Every non-leaf item is a blue link (#2563EB); the
 * leaf uses the node's text color (default near-black).  Separators are
 * gray (#94A3B8).  A hovered non-leaf item gets a 2 px underline 3 px
 * inside its rect.  A blue focus ring is drawn on ST_FOCUSED.
 */
void egui__breadcrumb_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w, st->border_color);
    }

    const GuiBreadcrumbSlot *s = find_bc_c(ctx, idx);
    if (!s || !s->items || s->count == 0u) return;

    const char *sep = (s->separator && s->separator[0]) ? s->separator : "/";
    GuiColor link_c = nav_col(0xFF2563EBu, 0x231Du);
    GuiColor sep_c = nav_col(0xFF94A3B8u, 0x94B2u);
    GuiColor leaf_c = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : nav_col(0xFF0F172Au, 0x0841u);

    for (uint16_t i = 0u; i < s->count; i++) {
        GuiRect ir, sr;
        if (!bc_compute_item(ctx, s, n, st, i, &ir, &sr)) break;
        bool is_last = (i + 1u == s->count);
        bool is_hov = (!is_last && s->hover_idx == (int16_t)i);
        GuiColor fg = is_last ? leaf_c : link_c;
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, ir, s->items[i], st->font_size, fg,
                               TEXT_ALIGN_CENTER);
        if (is_hov) {
            int16_t uy = (int16_t)(ir.y2 - 2);
            egui_draw_rect(buf, stride, tile, clip,
                           (GuiRect) { (int16_t)(ir.x1 + 3), uy, (int16_t)(ir.x2 - 3), uy }, fg);
        }
        if (!is_last && sr.x2 >= sr.x1) {
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, sr, sep, st->font_size, sep_c,
                                   TEXT_ALIGN_CENTER);
        }
    }

    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, 1u, link_c);
    }
}

/* ============================================================ Pagination */

/*
 * Reset a pagination slot to its pristine state: no node link, one page,
 * current page 1, no hover, no callback.
 */
static void pg_reset(GuiPaginationSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->total_pages = 1u;
    s->current_page = 1u;
    s->hover_slot = -1;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

/*
 * Look up the pagination slot claiming node `idx`.
 * Returns: the GuiPaginationSlot*, or NULL when `idx` is dead, is not a
 *          TAG_PAGINATION node, or no slot in the pool claims it.
 */
static GuiPaginationSlot *find_pg(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGINATION) {
        return (GuiPaginationSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGINATIONS; i++) {
        if (ctx->paginations[i].node == idx) return &ctx->paginations[i];
    }
    return (GuiPaginationSlot *)0;
}

/*
 * const-variant of find_pg for read-only (measure/paint) paths.
 * Returns: const GuiPaginationSlot* or NULL as find_pg.
 */
static const GuiPaginationSlot *find_pg_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGINATION) {
        return (const GuiPaginationSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGINATIONS; i++) {
        if (ctx->paginations[i].node == idx) return &ctx->paginations[i];
    }
    return (const GuiPaginationSlot *)0;
}

/*
 * Find-or-create the pagination slot for node `idx`.
 * Returns: the claimed GuiPaginationSlot*, freshly pg_reset() when a free
 *          pool entry was claimed; NULL when `idx` is not a live
 *          TAG_PAGINATION node or the pool (EGUI_MAX_PAGINATIONS) is full.
 */
static GuiPaginationSlot *ensure_pg(GuiCtx *ctx, GuiIdx idx)
{
    GuiPaginationSlot *s = find_pg(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGINATION) {
        return (GuiPaginationSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGINATIONS; i++) {
        if (ctx->paginations[i].node == EGUI_NULL_IDX) {
            pg_reset(&ctx->paginations[i]);
            ctx->paginations[i].node = idx;
            return &ctx->paginations[i];
        }
    }
    return (GuiPaginationSlot *)0;
}

/*
 * Build the list of up to 9 buttons that make up the pagination row.
 *
 * Button-id convention (written into out_ids[]):
 *   -1  -> the "<" prev button,
 *   -2  -> the ">" next button,
 *    0  -> an "..." ellipsis placeholder,
 *   1.. -> a page-number button with that 1-based page id.
 *
 * Four windowing cases (after clamping total >= 1 and 1 <= cur <= total):
 *   total <= 7          : every page number [1..total].
 *   total > 7, cur <= 4: [1..5] ... total  (left window + tail).
 *   total > 7, cur >= total-3 : 1 ... [total-4..total]  (head + right window).
 *   total > 7, middle : 1 ... (cur-1) cur (cur+1) ... total  (3-page window).
 * The prev button is always first and next last, so the row width stays
 * constant within each case.
 * Returns: the number of ids written (5, 7 or 9; the array capacity is 9).
 */
static uint8_t pg_build_slots(uint16_t total, uint16_t cur, int32_t out_ids[9])
{
    if (total < 1u) total = 1u;
    if (cur < 1u) cur = 1u;
    if (cur > total) cur = total;
    uint8_t n = 0u;
    out_ids[n++] = -1; /* prev */
    if (total <= 7u) {
        for (uint16_t p = 1u; p <= total; p++) out_ids[n++] = (int32_t)p;
    } else if (cur <= 4u) {
        for (uint16_t p = 1u; p <= 5u; p++) out_ids[n++] = (int32_t)p;
        out_ids[n++] = 0; /* ellipsis */
        out_ids[n++] = (int32_t)total;
    } else if (cur >= (uint16_t)(total - 3u)) {
        out_ids[n++] = 1;
        out_ids[n++] = 0;
        for (uint16_t p = (uint16_t)(total - 4u); p <= total; p++) out_ids[n++] = (int32_t)p;
    } else {
        out_ids[n++] = 1;
        out_ids[n++] = 0;
        out_ids[n++] = (int32_t)(cur - 1u);
        out_ids[n++] = (int32_t)cur;
        out_ids[n++] = (int32_t)(cur + 1u);
        out_ids[n++] = 0;
        out_ids[n++] = (int32_t)total;
    }
    out_ids[n++] = -2; /* next */
    return n;
}

/*
 * Build the button ids for the current pagination state and compute the
 * on-screen rect of every button.
 *
 * The ids are produced by pg_build_slots(total, cur, out_ids) and the
 * rects are centered horizontally inside the node's inner box (inset by
 * padding + border on all sides).  Button width is evenly distributed over
 * the available width and clamped to [14, 32 desktop / 24 embedded] px;
 * the row is centered when the buttons do not fill the node.  Button
 * height is min(inner_h, 30 desktop / 22 embedded) and vertically
 * centered.
 *
 * Returns: the number of buttons written (0 when the node is dead or its
 *          inner box is empty).
 */
static uint8_t pg_slot_rects(const GuiCtx *ctx, GuiIdx idx, int32_t out_ids[9], GuiRect out_rects[9])
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGINATION) return 0u;
    const GuiPaginationSlot *s = find_pg_c(ctx, idx);
    uint16_t total = s ? s->total_pages : 1u;
    uint16_t cur = s ? s->current_page : 1u;
    uint8_t cnt = pg_build_slots(total, cur, out_ids);

    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t aw = (int16_t)(n->w - inset * 2);
    int16_t ah = (int16_t)(n->h - inset * 2);
    if (aw <= 0 || ah <= 0 || cnt == 0u) return 0u;

    int32_t icnt = (int32_t)cnt;
    int16_t gap = EGUI_DESKTOP ? 4 : 2;
    int32_t bw = ((int32_t)aw - (int32_t)gap * (icnt - 1)) / icnt;
    int16_t max_bw = EGUI_DESKTOP ? 32 : 24;
    if (bw > max_bw) bw = max_bw;
    if (bw < 14) bw = 14;
    int32_t used_w = bw * icnt + (int32_t)gap * (icnt - 1);
    int16_t start_x = (int16_t)(n->x + inset + (aw > used_w ? (aw - used_w) / 2 : 0));
    int16_t bh = ah > (EGUI_DESKTOP ? 30 : 22) ? (EGUI_DESKTOP ? 30 : 22) : ah;
    int16_t y1 = (int16_t)(n->y + inset + (ah - bh) / 2);
    int16_t y2 = (int16_t)(y1 + bh - 1);

    for (uint8_t i = 0u; i < cnt; i++) {
        int16_t x1 = (int16_t)(start_x + (int32_t)i * (bw + gap));
        int16_t x2 = (int16_t)(x1 + bw - 1);
        out_rects[i] = (GuiRect) { x1, y1, x2, y2 };
    }
    return cnt;
}

/*
 * Internal page change used by clicks and key navigation.
 * `page` is clamped to [1, total_pages]; when it differs from
 * s->current_page the current page is updated, a relayout is requested
 * (the windowed buttons change), the node is invalidated and s->on_change
 * is fired (when registered) with the new 1-based page.
 */
static void pg_commit(GuiCtx *ctx, GuiIdx idx, GuiPaginationSlot *s, uint16_t page)
{
    if (!s) return;
    if (s->total_pages < 1u) s->total_pages = 1u;
    if (page < 1u) page = 1u;
    if (page > s->total_pages) page = s->total_pages;
    if (s->current_page != page) {
        s->current_page = page;
        egui_request_relayout(ctx);
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, page, ctx->user_data);
    }
}

/*
 * Set the total page count and the current page.
 * Params: total_pages - clamped to >= 1; current_page - clamped to
 *         [1, total_pages].
 * Returns: true on success, false when the node is not a usable slot.
 * Side effects: resets the hover slot, requests a relayout (the windowed
 *          buttons may change shape) and invalidates the node.
 */
bool egui_pagination_set_total(GuiCtx *ctx, GuiIdx idx, uint16_t total_pages, uint16_t current_page)
{
    GuiPaginationSlot *s = ensure_pg(ctx, idx);
    if (!s) return false;
    if (total_pages < 1u) total_pages = 1u;
    if (current_page < 1u) current_page = 1u;
    if (current_page > total_pages) current_page = total_pages;
    s->total_pages = total_pages;
    s->current_page = current_page;
    s->hover_slot = -1;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Jump to a page from the outside (programmatic, no on_change callback).
 * `page` is clamped to [1, total_pages]; only repainted when it actually
 * changes.
 */
void egui_pagination_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page)
{
    GuiPaginationSlot *s = ensure_pg(ctx, idx);
    if (!s) return;
    if (s->total_pages < 1u) s->total_pages = 1u;
    if (page < 1u) page = 1u;
    if (page > s->total_pages) page = s->total_pages;
    if (s->current_page != page) {
        s->current_page = page;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Get the current 1-based page (1 when no slot exists).
 */
uint16_t egui_pagination_get_page(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiPaginationSlot *s = find_pg_c(ctx, idx);
    return s ? s->current_page : 1u;
}

/*
 * Register the on_change callback fired on user-initiated page changes
 * (click / arrow / page-up / page-down / home / end).  1-based page
 * number is passed.  NULL clears the callback.
 */
void egui_pagination_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_change)(GuiIdx node, uint16_t page, void *user))
{
    GuiPaginationSlot *s = ensure_pg(ctx, idx);
    if (s) s->on_change = on_change;
}

/*
 * Get the on-screen rect of one pagination button by its id
 * (see pg_build_slots for the -1 / -2 / 0 / 1.. convention).
 * Returns: false when no button with that id is currently shown (the
 *          ellipsis id 0 is never queryable), or the node is not a live
 *          pagination node.
 */
bool egui_pagination_btn_rect(const GuiCtx *ctx, GuiIdx idx, int32_t btn_id, GuiRect *out_rect)
{
    int32_t ids[9];
    GuiRect rects[9];
    uint8_t cnt = pg_slot_rects(ctx, idx, ids, rects);
    for (uint8_t i = 0u; i < cnt; i++) {
        if (ids[i] == btn_id && btn_id != 0) {
            if (out_rect) *out_rect = rects[i];
            return true;
        }
    }
    return false;
}

/*
 * Auto-size the pagination for layout.
 * Writes *out_w / *out_h: width is the number of buttons in the current
 * window (from pg_build_slots) times a nominal button width (30 px
 * desktop / 22 px embedded) plus the gaps (4 px desktop / 2 px embedded);
 * height is 32 px desktop / 24 px embedded.  Note: the requested width
 * depends on the current window, so the layout is stable as the user
 * pages within the same window.
 */
void egui__pagination_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                              int32_t *out_w, int32_t *out_h)
{
    const GuiPaginationSlot *s = find_pg_c(ctx, idx);
    uint16_t total = s ? s->total_pages : 1u;
    uint16_t cur = s ? s->current_page : 1u;
    int32_t ids[9];
    uint8_t cnt = pg_build_slots(total, cur, ids);
    int16_t bw = EGUI_DESKTOP ? 30 : 22;
    int16_t gap = EGUI_DESKTOP ? 4 : 2;
    (void)st;
    *out_w = (int32_t)cnt * bw + (int32_t)(cnt - 1u) * gap;
    *out_h = EGUI_DESKTOP ? 32 : 24;
}

/*
 * Move the hover state over the pagination buttons.  Ellipsis slots (id 0)
 * are not hoverable; only the first matching button is tracked.  The
 * state is rewritten and the node repainted only when it changed.
 * (x, y) are screen pixels.
 */
void egui__pagination_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiPaginationSlot *s = find_pg(ctx, idx);
    if (!s) return;
    int32_t ids[9];
    GuiRect rects[9];
    uint8_t cnt = pg_slot_rects(ctx, idx, ids, rects);
    int8_t nh = -1;
    for (uint8_t i = 0u; i < cnt; i++) {
        if (ids[i] != 0 && egui__pt_in_rect(rects[i], x, y)) {
            nh = (int8_t)i;
            break;
        }
    }
    if (s->hover_slot != nh) {
        s->hover_slot = nh;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Clear the hover state; repaints only when a button was actually
 * hovered.
 */
void egui__pagination_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiPaginationSlot *s = find_pg(ctx, idx);
    if (s && s->hover_slot != -1) {
        s->hover_slot = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Pointer click: navigate the pagination.  Ellipsis slots are not
 * clickable.  "<" (prev) moves to the previous page when not already on
 * page 1; ">" (next) moves to the next page when not on the last;
 * a numbered button jumps straight to that page.  All of these go
 * through pg_commit(), which fires on_change when the page actually
 * changed.
 */
void egui__pagination_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiPaginationSlot *s = find_pg(ctx, idx);
    if (!s) return;
    int32_t ids[9];
    GuiRect rects[9];
    uint8_t cnt = pg_slot_rects(ctx, idx, ids, rects);
    for (uint8_t i = 0u; i < cnt; i++) {
        if (ids[i] == 0 || !egui__pt_in_rect(rects[i], x, y)) continue;
        if (ids[i] == -1) {
            if (s->current_page > 1u) pg_commit(ctx, idx, s, (uint16_t)(s->current_page - 1u));
        } else if (ids[i] == -2) {
            if (s->current_page < s->total_pages) {
                pg_commit(ctx, idx, s, (uint16_t)(s->current_page + 1u));
            }
        } else {
            pg_commit(ctx, idx, s, (uint16_t)ids[i]);
        }
        return;
    }
}

/*
 * Keyboard navigation:
 *   LEFT / PAGE_UP   - previous page (no-op on page 1).
 *   RIGHT / PAGE_DWN - next page (no-op on the last page).
 *   HOME             - jump to page 1.
 *   END              - jump to the last page.
 * All of them go through pg_commit(), which fires on_change on change.
 */
void egui__pagination_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiPaginationSlot *s = find_pg(ctx, idx);
    if (!s) return;
    if (key == EGUI_KEY_LEFT || key == EGUI_KEY_PAGE_UP) {
        if (s->current_page > 1u) pg_commit(ctx, idx, s, (uint16_t)(s->current_page - 1u));
    } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_PAGE_DOWN) {
        if (s->current_page < s->total_pages) {
            pg_commit(ctx, idx, s, (uint16_t)(s->current_page + 1u));
        }
    } else if (key == EGUI_KEY_HOME) {
        pg_commit(ctx, idx, s, 1u);
    } else if (key == EGUI_KEY_END) {
        pg_commit(ctx, idx, s, s->total_pages);
    }
}

/*
 * Paint the pagination row.
 * Optional panel background/border from st, then one rounded button per
 * slot (radius 6 px desktop / 4 px embedded):
 *   - active page: blue fill (#2563EB), white label;
 *   - hovered: light gray (#E2E8F0) fill, normal label;
 *   - others: white fill, normal label, gray border (#CBD5E1);
 *   - disabled prev (on page 1) / next (on last page): gray label.
 * Ellipsis slots are drawn as gray "..." text without a button frame.
 * A blue focus ring is drawn on ST_FOCUSED.
 */
void egui__pagination_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w, st->border_color);
    }

    const GuiPaginationSlot *s = find_pg_c(ctx, idx);
    uint16_t total = s ? s->total_pages : 1u;
    uint16_t cur = s ? s->current_page : 1u;
    int32_t ids[9];
    GuiRect rects[9];
    uint8_t cnt = pg_slot_rects(ctx, idx, ids, rects);

    GuiColor btn_bg = nav_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor btn_hov = nav_col(0xFFE2E8F0u, 0xE73Cu);
    GuiColor btn_act = nav_col(0xFF2563EBu, 0x231Du);
    GuiColor bd_c = nav_col(0xFFCBD5E1u, 0xCE79u);
    GuiColor fg_c = (st->text_color != EGUI_COLOR_WHITE)
                        ? st->text_color
                        : nav_col(0xFF0F172Au, 0x0841u);
    GuiColor dis_c = nav_col(0xFF94A3B8u, 0x94B2u);
    uint8_t rad = EGUI_DESKTOP ? 6u : 4u;

    for (uint8_t i = 0u; i < cnt; i++) {
        int32_t id = ids[i];
        GuiRect r = rects[i];
        if (id == 0) {
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, r, "...", st->font_size, dis_c,
                                   TEXT_ALIGN_CENTER);
            continue;
        }
        bool is_prev_dis = (id == -1 && cur <= 1u);
        bool is_next_dis = (id == -2 && cur >= total);
        bool is_act = (id > 0 && (uint16_t)id == cur);
        bool is_hov = (s && s->hover_slot == (int8_t)i && !is_prev_dis && !is_next_dis && !is_act);
        GuiColor fill = is_act ? btn_act : (is_hov ? btn_hov : btn_bg);
        GuiColor fg = is_act ? EGUI_COLOR_WHITE : ((is_prev_dis || is_next_dis) ? dis_c : fg_c);
        egui_draw_rrect(buf, stride, tile, clip, r, rad, fill);
        egui_draw_rrect_border(buf, stride, tile, clip, r, rad, 1u, is_act ? btn_act : bd_c);

        char lbl[8];
        if (id == -1) {
            lbl[0] = '<';
            lbl[1] = '\0';
        } else if (id == -2) {
            lbl[0] = '>';
            lbl[1] = '\0';
        } else {
            nav_fmt_uint((uint16_t)id, lbl, (uint16_t)sizeof(lbl));
        }
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, r, lbl, st->font_size, fg,
                               TEXT_ALIGN_CENTER);
    }

    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, 1u, btn_act);
    }
}

/* ============================================================ Lifecycle */

/*
 * Called from egui_new() to reset the four slot pools owned by this file.
 * Every entry is reset to its pristine state and its node field set to
 * EGUI_NULL_IDX (the "free" marker used by ensure_*).
 */
void egui__nav_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_SEGMENTEDS; i++) seg_reset(&ctx->segmenteds[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) chip_reset(&ctx->chips[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_BREADCRUMBS; i++) bc_reset(&ctx->breadcrumbs[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_PAGINATIONS; i++) pg_reset(&ctx->paginations[i]);
}

/*
 * Called from the node-removal path when node `idx` is destroyed.
 * Releases every pool entry in this file that still points at `idx` by
 * resetting it to its pristine state (node = EGUI_NULL_IDX), so the slot
 * can be claimed by a future node of the same tag.
 */
void egui__nav_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_SEGMENTEDS; i++) {
        if (ctx->segmenteds[i].node == idx) seg_reset(&ctx->segmenteds[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) {
        if (ctx->chips[i].node == idx) chip_reset(&ctx->chips[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_BREADCRUMBS; i++) {
        if (ctx->breadcrumbs[i].node == idx) bc_reset(&ctx->breadcrumbs[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGINATIONS; i++) {
        if (ctx->paginations[i].node == idx) pg_reset(&ctx->paginations[i]);
    }
}
