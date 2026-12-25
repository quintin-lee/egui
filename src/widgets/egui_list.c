/*
 * egui_list.c - TAG_CANVAS & virtualized TAG_LIST table widget implementation.
 */
#include "core/egui_internal.h"

#if EGUI_USE_LIST

/** Return the mutable GuiListSlot bound to @p idx, or NULL if unbound or dead. */
GuiListSlot *egui__list_find_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiListSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (GuiListSlot *)0;
}

/** Return the read-only GuiListSlot bound to @p idx, or NULL if unbound or dead. */
const GuiListSlot *egui__list_find_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiListSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == idx) return &ctx->lists[i];
    }
    return (const GuiListSlot *)0;
}

/** Find or allocate and zero-initialize a list slot for TAG_LIST node @p idx. */
static GuiListSlot *ensure_list_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LIST) return (GuiListSlot *)0;
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (ls) return ls;
    for (uint16_t i = 0; i < EGUI_MAX_LISTS; i++) {
        if (ctx->lists[i].node == EGUI_NULL_IDX) {
            ls = &ctx->lists[i];
            ls->node = idx;
            ls->row_count = 0u;
            ls->col_count = 1u;
            ls->sort_col = -1;
            ls->sort_dir = (uint8_t)EGUI_SORT_NONE;
            ls->resizable = true;
            ls->multi_select = false;
            ls->multi_count = 0u;
            ls->row_height = EGUI_LAYOUT_LIST_ROW_H;
            ls->header_height = 0;
            ls->headers = (const char *const *)0;
            for (uint8_t c = 0; c < EGUI_LIST_MAX_COLS; c++) ls->col_widths[c] = 0u;
            ls->scroll_y = 0;
            ls->scroll_x = 0;
            ls->selected_row = -1;
            ls->hover_row = -1;
            ls->get_cell = (GuiListCellFn)0;
            ls->draw_cell = (GuiListDrawCellFn)0;
            ls->on_select = (void (*)(GuiIdx, uint32_t, void *))0;
            ls->on_activate = (void (*)(GuiIdx, uint32_t, void *))0;
            ls->on_header_click = (void (*)(GuiIdx, uint8_t, void *))0;
            return ls;
        }
    }
    return (GuiListSlot *)0;
}

/**
 * Clamp ls->scroll_y to the valid range [0, max_s] computed from
 * the current viewport.  If the viewport cannot be computed (node
 * not laid out yet), scroll_y is clamped to >= 0.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param ls   The list slot.
 */
static int32_t list_col_metrics(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls,
                                GuiRect *out_body, int32_t *out_avail_w,
                                int32_t *out_total_w, int32_t out_w[EGUI_LIST_MAX_COLS])
{
    GuiRect body;
    int32_t max_sy = 0;
    if (!ls || !egui_list_viewport(ctx, idx, &body, &max_sy)) return 0;

    int16_t sb_w = (max_sy > 0) ? 8 : 0;
    int32_t avail_w = (int32_t)(body.x2 - body.x1 + 1) - sb_w;
    if (avail_w <= 4) return 0;

    uint8_t cols = (ls->col_count > 0u && ls->col_count <= EGUI_LIST_MAX_COLS) ? ls->col_count : 1u;
    int32_t fixed_w = 0;
    uint8_t flex_cnt = 0u;
    uint8_t last_flex = 0u;
    for (uint8_t c = 0u; c < cols; c++) {
        if (ls->col_widths[c] > 0u) {
            fixed_w += (int32_t)ls->col_widths[c];
        } else {
            flex_cnt++;
            last_flex = c;
        }
    }
    int32_t rem_w = avail_w - fixed_w;
    int32_t flex_each = 0;
    int32_t flex_rem = 0;
    if (flex_cnt > 0u) {
        if (fixed_w > 0 && rem_w < (int32_t)flex_cnt * 48) {
            flex_each = 48;
            flex_rem = 0;
        } else {
            if (rem_w < 0) rem_w = 0;
            flex_each = rem_w / (int32_t)flex_cnt;
            flex_rem = rem_w - flex_each * (int32_t)flex_cnt;
        }
    }

    int32_t total_w = 0;
    for (uint8_t c = 0u; c < cols; c++) {
        int32_t w = (ls->col_widths[c] > 0u) ? (int32_t)ls->col_widths[c]
                                             : (flex_each + (c == last_flex ? flex_rem : 0));
        if (w < 0) w = 0;
        if (out_w) out_w[c] = w;
        total_w += w;
    }
    if (out_body) *out_body = body;
    if (out_avail_w) *out_avail_w = avail_w;
    if (out_total_w) *out_total_w = total_w;
    return (int32_t)cols;
}

/** Return the maximum horizontal scroll offset across configured table columns. */
int32_t egui__list_max_scroll_x(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls)
{
    int32_t avail_w = 0;
    int32_t total_w = 0;
    if (list_col_metrics(ctx, idx, ls, (GuiRect *)0, &avail_w, &total_w, (int32_t *)0) <= 0) {
        return 0;
    }
    return (total_w > avail_w) ? (total_w - avail_w) : 0;
}

/** Clamp list scroll_y and scroll_x to valid bounds for the current viewport and columns. */
void egui__list_clamp_scroll(const GuiCtx *ctx, GuiIdx idx, GuiListSlot *ls)
{
    GuiRect body;
    int32_t max_s = 0;
    if (egui_list_viewport(ctx, idx, &body, &max_s)) {
        if (ls->scroll_y < 0) ls->scroll_y = 0;
        if (ls->scroll_y > max_s) ls->scroll_y = max_s;
        int32_t max_sx = egui__list_max_scroll_x(ctx, idx, ls);
        if (ls->scroll_x < 0) ls->scroll_x = 0;
        if (ls->scroll_x > max_sx) ls->scroll_x = max_sx;
    } else {
        if (ls->scroll_y < 0) ls->scroll_y = 0;
        if (ls->scroll_x < 0) ls->scroll_x = 0;
    }
}

/**
 * Map a screen y coordinate to a row index in the list body.
 * Accounts for the current scroll offset and the fixed row height.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param ls   The list slot (read-only).
 * @param y    Screen y coordinate.
 * @return     Row index (0-based), or -1 if the point is outside
 *             the list body.
 */
int32_t egui__list_row_at_y(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls, int16_t y)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_list_viewport(ctx, idx, &body, &max_s)) return -1;
    if (y < body.y1 || y > body.y2 || ls->row_height <= 0 || ls->row_count == 0u) return -1;
    int32_t eff_scroll = ls->scroll_y;
    if (eff_scroll < 0) eff_scroll = 0;
    if (eff_scroll > max_s) eff_scroll = max_s;
    int64_t r = ((int64_t)y - body.y1 + eff_scroll) / ls->row_height;
    if (r < 0 || (uint64_t)r >= ls->row_count) return -1;
    return (int32_t)r;
}

/**
 * Set the list's single-selection row to @p row and fire the
 * on_select callback if it changed.  Out-of-range values are
 * clamped to the last valid row.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param ls   The list slot (mutable).
 * @param row  Row to select, or -1 to clear.
 * Side effects: invalidates the node; fires ls->on_select.
 */
void egui__list_commit_select(GuiCtx *ctx, GuiIdx idx, GuiListSlot *ls, int32_t row)
{
    if (ls->row_count == 0u || row < 0) {
        row = -1;
    } else if ((uint32_t)row >= ls->row_count) {
        uint32_t last = ls->row_count - 1u;
        row = (last > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)last;
    }
    if (ls->selected_row != row) {
        ls->selected_row = row;
        egui_invalidate_node(ctx, idx);
        if (row >= 0 && ls->on_select) ls->on_select(idx, (uint32_t)row, ctx->user_data);
    }
}

/**
 * Compute the rectangle of the list's header row (the row above
 * the scrollable body).  Returns false if the list has no headers.
 *
 * @param ctx     Context.
 * @param idx     LIST node.
 * @param ls      The list slot (read-only).
 * @param out_hbox  Output: header bounding box.
 * @return          true if a header exists and its rect was computed.
 */
static bool list_header_rect(const GuiCtx *ctx, GuiIdx idx, const GuiListSlot *ls,
                             GuiRect *out_hbox)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!ls || !ls->headers || ls->header_height <= 0) return false;
    if (!egui_list_viewport(ctx, idx, &body, &max_s)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (out_hbox) {
        out_hbox->x1 = body.x1;
        out_hbox->y1 = (int16_t)(n->y + inset);
        out_hbox->x2 = body.x2;
        out_hbox->y2 = (int16_t)(body.y1 - 1);
    }
    return true;
}

/**
 * Determine which column divider under the header is hit by
 * (x,y), for column-resize interaction.  The hit zone extends
 * 3 px on each side of the divider center.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param x    Screen x.
 * @param y    Screen y.
 * @return     Column index (int8_t, -1 = miss), 0-based, for the
 *             divider between column c and c+1.
 */
int8_t egui__list_hit_header_div(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    GuiRect hbox;
    if (!ls || !ls->resizable || ls->col_count <= 1u) return -1;
    if (!list_header_rect(ctx, idx, ls, &hbox)) return -1;
    if (y < hbox.y1 || y > hbox.y2) return -1;
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    uint8_t cols = egui_list_col_rects(ctx, idx, cx, cw);
    if (cols <= 1u) return -1;
    for (uint8_t c = 0u; c < (uint8_t)(cols - 1u); c++) {
        int32_t div_x = (int32_t)cx[c] + cw[c];
        if (div_x >= hbox.x1 && div_x <= hbox.x2 &&
            x >= div_x - 3 && x <= div_x + 3) {
            return (int8_t)c;
        }
    }
    return -1;
}

/**
 * Determine which header column contains (x,y).
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param x    Screen x.
 * @param y    Screen y.
 * @return     Column index (0-based), or -1.
 */
int8_t egui__list_hit_header_col(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    GuiRect hbox;
    if (!ls || !list_header_rect(ctx, idx, ls, &hbox)) return -1;
    if (y < hbox.y1 || y > hbox.y2 || x < hbox.x1 || x > hbox.x2) return -1;
    int16_t cx[EGUI_LIST_MAX_COLS];
    int16_t cw[EGUI_LIST_MAX_COLS];
    uint8_t cols = egui_list_col_rects(ctx, idx, cx, cw);
    for (uint8_t c = 0u; c < cols; c++) {
        int32_t rx = (int32_t)cx[c] + cw[c];
        if (cw[c] > 0 && x >= cx[c] && x < rx) return (int8_t)c;
    }
    return -1;
}

/**
 * Apply a column-resize drag: compute the new width of the
 * currently dragged divider and store it in col_widths.  Width is
 * clamped to [24, 2000] px.
 *
 * @param ctx  Context.
 * @param x    Current screen x of the drag.
 * Side effects: updates ctx->lists[list_resize_node].col_widths;
 *   invalidates the list node.
 */
void egui__list_apply_resize(GuiCtx *ctx, int16_t x)
{
    GuiIdx idx = ctx->list_resize_node;
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls || ctx->list_resize_col < 0 || (uint8_t)ctx->list_resize_col >= ls->col_count) return;
    int32_t nw = (int32_t)ctx->list_resize_start_w + ((int32_t)x - (int32_t)ctx->list_resize_start_x);
    if (nw < 24) nw = 24;
    if (nw > 2000) nw = 2000;
    uint8_t col = (uint8_t)ctx->list_resize_col;
    if (ls->col_widths[col] != (uint16_t)nw) {
        ls->col_widths[col] = (uint16_t)nw;
        egui__list_clamp_scroll(ctx, idx, ls);
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Remove multi-select entries that are now out of range
 * (row index >= ls->row_count).  Used when row_count shrinks.
 *
 * @param ls  The list slot (mutable).
 * Side effects: compactly rewrites ls->multi_rows[] and updates
 *   ls->multi_count.
 */
static void list_prune_multi(GuiListSlot *ls)
{
    uint16_t out = 0u;
    for (uint16_t i = 0u; i < ls->multi_count; i++) {
        if (ls->multi_rows[i] < ls->row_count) ls->multi_rows[out++] = ls->multi_rows[i];
    }
    ls->multi_count = out;
}

/**
 * Toggle a single row in the multi-select array.  If already
 * present, remove it (memmove shift); if not present and there is
 * room, append it.
 *
 * @param ls   The list slot (mutable).
 * @param row  Row index to toggle.
 */
void egui__list_toggle_multi(GuiListSlot *ls, uint32_t row)
{
    for (uint16_t i = 0u; i < ls->multi_count; i++) {
        if (ls->multi_rows[i] == row) {
            for (uint16_t j = i; (uint16_t)(j + 1u) < ls->multi_count; j++) {
                ls->multi_rows[j] = ls->multi_rows[j + 1u];
            }
            ls->multi_count--;
            return;
        }
    }
    if (ls->multi_count < EGUI_LIST_MAX_MULTI) ls->multi_rows[ls->multi_count++] = row;
}

#endif /* EGUI_USE_LIST */

/* ------------------------- canvas & list widget API ------------------------- */
/**
 * Set the custom draw callback on a CANVAS node.  The callback is
 * invoked by the renderer with the node's tile for pixel-level
 * drawing.
 *
 * @param ctx      Context.
 * @param idx      CANVAS node.
 * @param on_draw  Draw function, or NULL.
 * @return         true on success.
 */
bool egui_canvas_set_draw(GuiCtx *ctx, GuiIdx idx, GuiCanvasDrawFn on_draw)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CANVAS) return false;
    GuiCanvasSlot *slot = (GuiCanvasSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_CANVASES; i++) {
        if (ctx->canvases[i].node == idx) {
            slot = &ctx->canvases[i];
            break;
        }
        if (!slot && ctx->canvases[i].node == EGUI_NULL_IDX) slot = &ctx->canvases[i];
    }
    if (!slot) return false;
    slot->node = idx;
    slot->on_draw = on_draw;
    egui_invalidate_node(ctx, idx);
    return true;
}

#if EGUI_USE_LIST

/**
 * Compute the scrollable body rect of a LIST node (excluding the
 * header row) and the maximum scroll offset.  The body is the node
 * box minus padding, border, and header height.
 *
 * @param ctx           Context.
 * @param idx           LIST node.
 * @param out_body      Output: body rect.
 * @param out_max_scroll Output: max scroll in px.
 * @return              true on success.
 */
bool egui_list_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                        int32_t *out_max_scroll)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_LIST) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    if (!ls || n->w <= 0 || n->h <= 0) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t hdr_h = (ls->headers && ls->header_height > 0) ? ls->header_height : 0;
    int16_t bx1 = (int16_t)(n->x + inset);
    int16_t by1 = (int16_t)(n->y + inset + hdr_h);
    int16_t bx2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t by2 = (int16_t)(n->y + n->h - 1 - inset);
    if (bx1 > bx2 || by1 > by2) return false;

    int32_t body_h = (int32_t)by2 - by1 + 1;
    int16_t rh = ls->row_height > 0 ? ls->row_height : EGUI_LAYOUT_LIST_ROW_H;
    int64_t total_h = (int64_t)ls->row_count * (int64_t)rh;
    int64_t ms = total_h - (int64_t)body_h;
    if (ms < 0) ms = 0;
    if (ms > 0x7FFFFFFF) ms = 0x7FFFFFFF;
    if (out_body) *out_body = (GuiRect) { bx1, by1, bx2, by2 };
    if (out_max_scroll) *out_max_scroll = (int32_t)ms;
    return true;
}

/**
 * Set the row count, row height, and cell-getter callback for a
 * LIST node.  Out-of-range selection and multi-select entries are
 * pruned; scroll is clamped.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param row_count  Number of rows.
 * @param row_height  Row height in px (0 = default).
 * @param get_cell   Callback to fetch cell text (or NULL).
 * @return           true on success.
 */
bool egui_list_configure(GuiCtx *ctx, GuiIdx idx, uint32_t row_count, int16_t row_height,
                         GuiListCellFn get_cell)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return false;
    ls->row_count = row_count;
    ls->row_height = row_height > 0 ? row_height : EGUI_LAYOUT_LIST_ROW_H;
    ls->get_cell = get_cell;
    if (ls->selected_row >= 0 && (uint32_t)ls->selected_row >= row_count) {
        ls->selected_row = -1;
    }
    list_prune_multi(ls);
    ls->hover_row = -1;
    egui__list_clamp_scroll(ctx, idx, ls);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Configure the column layout of a LIST node: number of columns,
 * optional header labels, column widths, and header height.
 * @p col_widths may be NULL (all columns flex).  @p col_count
 * must be in [1, EGUI_LIST_MAX_COLS].
 *
 * @param ctx           Context.
 * @param idx           LIST node.
 * @param col_count     Number of columns.
 * @param headers       Array of column header strings, or NULL.
 * @param col_widths    Array of column widths (px), or NULL.
 * @param header_height Header row height in px (0 = no header).
 * @return              true on success.
 */
bool egui_list_set_columns(GuiCtx *ctx, GuiIdx idx, uint8_t col_count,
                           const char *const *headers, const uint16_t *col_widths,
                           int16_t header_height)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls || col_count == 0u || col_count > EGUI_LIST_MAX_COLS) return false;
    ls->col_count = col_count;
    ls->headers = headers;
    ls->header_height = (headers && header_height > 0) ? header_height : 0;
    for (uint8_t c = 0; c < EGUI_LIST_MAX_COLS; c++) {
        ls->col_widths[c] = (col_widths && c < col_count) ? col_widths[c] : 0u;
    }
    if (ls->sort_col >= (int8_t)col_count) {
        ls->sort_col = -1;
        ls->sort_dir = (uint8_t)EGUI_SORT_NONE;
    }
    egui__list_clamp_scroll(ctx, idx, ls);
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Update the row count of a LIST node.  Out-of-range selection and
 * multi-select entries are pruned; scroll is clamped.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param row_count  New row count.
 */
void egui_list_set_row_count(GuiCtx *ctx, GuiIdx idx, uint32_t row_count)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->row_count = row_count;
    if (ls->selected_row >= 0 && (uint32_t)ls->selected_row >= row_count) {
        ls->selected_row = -1;
    }
    list_prune_multi(ls);
    if (ls->hover_row >= 0 && (uint32_t)ls->hover_row >= row_count) {
        ls->hover_row = -1;
    }
    egui__list_clamp_scroll(ctx, idx, ls);
    egui_invalidate_node(ctx, idx);
}

/**
 * Set the single-selection row of a LIST node.  Out-of-range values
 * are clamped to the last valid row.  @p row = -1 clears the
 * selection.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param row  Row index, or -1.
 */
void egui_list_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t row)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls) return;
    if (ls->row_count == 0u || row < 0) {
        row = -1;
    } else if ((uint32_t)row >= ls->row_count) {
        uint32_t last = ls->row_count - 1u;
        row = (last > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)last;
    }
    if (ls->selected_row != row) {
        ls->selected_row = row;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the currently selected row, or -1.
 */
int32_t egui_list_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    return ls ? ls->selected_row : -1;
}

/**
 * Set the scroll offset of a LIST node.  The value is clamped to
 * [0, max_scroll].
 *
 * @param ctx      Context.
 * @param idx      LIST node.
 * @param scroll_y  New scroll offset in px.
 * Side effects: invalidates the node if the scroll changed.
 */
void egui_list_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls) return;
    int32_t prev = ls->scroll_y;
    ls->scroll_y = scroll_y;
    egui__list_clamp_scroll(ctx, idx, ls);
    if (ls->scroll_y != prev) egui_invalidate_node(ctx, idx);
}

/**
 * @return the current scroll offset, clamped to [0, max_scroll].
 */
int32_t egui_list_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    if (!ls) return 0;
    GuiRect body;
    int32_t max_s = 0;
    if (egui_list_viewport(ctx, idx, &body, &max_s)) {
        if (ls->scroll_y < 0) return 0;
        if (ls->scroll_y > max_s) return max_s;
    }
    return ls->scroll_y;
}

/** Set the horizontal table scroll offset (clamped to column width) and invalidate. */
void egui_list_set_scroll_x(GuiCtx *ctx, GuiIdx idx, int32_t scroll_x)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls) return;
    int32_t prev = ls->scroll_x;
    ls->scroll_x = scroll_x;
    egui__list_clamp_scroll(ctx, idx, ls);
    if (ls->scroll_x != prev) egui_invalidate_node(ctx, idx);
}

/** Return the current horizontal table scroll offset clamped to valid bounds. */
int32_t egui_list_get_scroll_x(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    if (!ls) return 0;
    int32_t max_sx = egui__list_max_scroll_x(ctx, idx, ls);
    if (ls->scroll_x < 0) return 0;
    if (ls->scroll_x > max_sx) return max_sx;
    return ls->scroll_x;
}

/**
 * Scroll the list so that @p row is visible in the body.  If the
 * row is already visible, the scroll position is unchanged.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param row  Row index to scroll to (clamped to row_count-1).
 */
void egui_list_scroll_to_row(GuiCtx *ctx, GuiIdx idx, uint32_t row)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls || ls->row_count == 0u || ls->row_height <= 0) return;
    if (row >= ls->row_count) row = ls->row_count - 1u;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_list_viewport(ctx, idx, &body, &max_s)) return;
    int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
    int64_t r_top = (int64_t)row * ls->row_height;
    int64_t r_bot = r_top + ls->row_height;
    int32_t cur = ls->scroll_y;
    if (cur < 0) cur = 0;
    if (cur > max_s) cur = max_s;
    int32_t want = cur;
    if (r_top < cur) want = (r_top > 0x7FFFFFFF) ? max_s : (int32_t)r_top;
    else if (r_bot > (int64_t)cur + body_h) {
        int64_t w = r_bot - body_h;
        want = (w > max_s) ? max_s : (int32_t)w;
    }
    egui_list_set_scroll(ctx, idx, want);
}

/**
 * Set the on_select and on_activate callbacks for a LIST node.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param on_select  Fired on single-select change.
 * @param on_activate  Fired on Enter/Space activation.
 */
void egui_list_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                             void (*on_select)(GuiIdx node, uint32_t row, void *user),
                             void (*on_activate)(GuiIdx node, uint32_t row, void *user))
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->on_select = on_select;
    ls->on_activate = on_activate;
}

/**
 * Set the sort column and direction.  @p col = -1 with
 * EGUI_SORT_NONE clears sorting.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param col  Column index, or -1.
 * @param dir  EGUI_SORT_ASC, EGUI_SORT_DESC, or EGUI_SORT_NONE.
 */
void egui_list_set_sort(GuiCtx *ctx, GuiIdx idx, int8_t col, GuiSortDir dir)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    if (col < 0 || (uint8_t)col >= ls->col_count) {
        col = -1;
        dir = EGUI_SORT_NONE;
    }
    if (ls->sort_col != col || ls->sort_dir != (uint8_t)dir) {
        ls->sort_col = col;
        ls->sort_dir = (uint8_t)dir;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current sort column, or -1.
 */
int8_t egui_list_get_sort_col(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    return ls ? ls->sort_col : -1;
}

/**
 * @return the current sort direction.
 */
GuiSortDir egui_list_get_sort_dir(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    return ls ? (GuiSortDir)ls->sort_dir : EGUI_SORT_NONE;
}

/**
 * Set the header-click callback on a LIST node.  Fired when a
 * header column is clicked.
 *
 * @param ctx            Context.
 * @param idx            LIST node.
 * @param on_header_click  Callback (node, col, user_data).
 */
void egui_list_set_on_header_click(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_header_click)(GuiIdx node, uint8_t col, void *user))
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (ls) ls->on_header_click = on_header_click;
}

/**
 * Enable or disable column resizing on a LIST node.  Disabling
 * cancels any in-progress resize drag and clears the hover state.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param resizable  true to allow column resizing.
 */
void egui_list_set_resizable(GuiCtx *ctx, GuiIdx idx, bool resizable)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->resizable = resizable;
    if (!resizable && ctx->list_resize_node == idx) {
        ctx->list_resize_node = EGUI_NULL_IDX;
        ctx->list_resize_col = -1;
    }
    if (!resizable && ctx->hovered_node == idx) ctx->list_hover_div = -1;
}

/**
 * Set a custom cell-draw callback on a LIST node.  The callback
 * replaces the default text rendering for each visible cell.
 *
 * @param ctx        Context.
 * @param idx        LIST node.
 * @param draw_cell  Draw function, or NULL to restore defaults.
 */
void egui_list_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiListDrawCellFn draw_cell)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->draw_cell = draw_cell;
    egui_invalidate_node(ctx, idx);
}

/**
 * Enable or disable multi-select on a LIST node.  Disabling clears
 * the multi-select array.
 *
 * @param ctx      Context.
 * @param idx      LIST node.
 * @param enabled  true to allow multi-select.
 */
void egui_list_set_multi_select(GuiCtx *ctx, GuiIdx idx, bool enabled)
{
    GuiListSlot *ls = ensure_list_slot(ctx, idx);
    if (!ls) return;
    ls->multi_select = enabled;
    if (!enabled) ls->multi_count = 0u;
    egui_invalidate_node(ctx, idx);
}

/**
 * @return true if @p row is currently selected (single or multi).
 */
bool egui_list_is_row_selected(const GuiCtx *ctx, GuiIdx idx, uint32_t row)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    if (!ls) return false;
    if (!ls->multi_select) return ls->selected_row >= 0 && (uint32_t)ls->selected_row == row;
    for (uint16_t i = 0u; i < ls->multi_count; i++) {
        if (ls->multi_rows[i] == row) return true;
    }
    return false;
}

/**
 * Toggle the multi-select state of @p row.  Only applies when
 * multi-select is enabled.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 * @param row  Row index.
 * Side effects: invalidates the node.
 */
void egui_list_toggle_row_selected(GuiCtx *ctx, GuiIdx idx, uint32_t row)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls || row >= ls->row_count || !ls->multi_select) return;
    egui__list_toggle_multi(ls, row);
    egui_invalidate_node(ctx, idx);
}

/**
 * Clear all selections (single and multi) on a LIST node.
 *
 * @param ctx  Context.
 * @param idx  LIST node.
 */
void egui_list_clear_selection(GuiCtx *ctx, GuiIdx idx)
{
    GuiListSlot *ls = egui__list_find_slot(ctx, idx);
    if (!ls) return;
    if (ls->selected_row != -1 || ls->multi_count > 0u) {
        ls->selected_row = -1;
        ls->multi_count = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the number of selected rows (0 or 1 for single-select,
 *         up to EGUI_LIST_MAX_MULTI for multi-select).
 */
uint16_t egui_list_get_selected_count(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    if (!ls) return 0u;
    if (!ls->multi_select) return (ls->selected_row >= 0) ? 1u : 0u;
    return ls->multi_count;
}

/**
 * Compute the x positions and widths of all columns in a LIST node.
 * Fixed-width columns (col_widths > 0) are laid out first; the
 * remaining width is divided equally among flex columns (width 0),
 * with the last flex column absorbing the remainder.
 *
 * @param ctx    Context.
 * @param idx    LIST node.
 * @param out_x  Output array of column x positions (size EGUI_LIST_MAX_COLS).
 * @param out_w  Output array of column widths (size EGUI_LIST_MAX_COLS).
 * @return       Number of columns written.
 */
uint8_t egui_list_col_rects(const GuiCtx *ctx, GuiIdx idx,
                            int16_t out_x[EGUI_LIST_MAX_COLS],
                            int16_t out_w[EGUI_LIST_MAX_COLS])
{
    const GuiListSlot *ls = egui__list_find_slot_c(ctx, idx);
    GuiRect body;
    int32_t avail_w = 0;
    int32_t total_w = 0;
    int32_t widths[EGUI_LIST_MAX_COLS];
    int32_t ncols = list_col_metrics(ctx, idx, ls, &body, &avail_w, &total_w, widths);
    if (ncols <= 0) return 0u;

    int32_t max_sx = (total_w > avail_w) ? (total_w - avail_w) : 0;
    int32_t eff_sx = ls->scroll_x;
    if (eff_sx < 0) eff_sx = 0;
    if (eff_sx > max_sx) eff_sx = max_sx;

    int32_t x_cur = (int32_t)body.x1 - eff_sx;
    uint8_t cols = (uint8_t)ncols;
    for (uint8_t c = 0u; c < cols; c++) {
        int32_t x_clamped = x_cur;
        if (x_clamped < -30000) x_clamped = -30000;
        if (x_clamped > 30000) x_clamped = 30000;
        int32_t w = widths[c];
        if (w > 30000) w = 30000;
        if (out_x) out_x[c] = (int16_t)x_clamped;
        if (out_w) out_w[c] = (int16_t)w;
        x_cur += widths[c];
    }
    return cols;
}

#endif /* EGUI_USE_LIST */

