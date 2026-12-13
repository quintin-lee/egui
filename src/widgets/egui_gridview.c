/*
 * egui_gridview.c - virtualized 2D tile grid widget (TAG_GRIDVIEW).
 *
 * A gridview is a virtualized 2D tile grid: only the items in the
 * visible viewport are drawn, so it can host very large collections
 * without O(n) draw cost.
 *
 * Creation / configuration:
 *   - Node: egui_add_node(ctx, parent, TAG_GRIDVIEW, mask).
 *   - egui_gridview_set_model(ctx, idx, item_count, get_label) sets the
 *     total item count and the label-provider callback (may be NULL;
 *     the fallback label is the decimal hash "#N").
 *   - egui_gridview_set_cell_size(ctx, idx, cell_w, cell_h, gap) sets the
 *     tile geometry; egui_gridview_set_cols() fixes the column count
 *     (0 = auto-fit to the available width).
 *   - egui_gridview_set_draw_cell() installs a custom cell renderer
 *     (may be NULL; the built-in renderer paints a rounded tile with
 *     a centered label).
 *   - egui_gridview_set_on_select() / set_on_activate() install the
 *     selection-change and activate (click on already-selected)
 *     callbacks.
 *
 * Interaction model:
 *   - egui__gridview_click() commits a selection on click (fires
 *     on_select); clicking an already-selected item fires on_activate.
 *   - egui__gridview_key() drives keyboard navigation: LEFT/RIGHT move
 *     one item, UP/DOWN move one column, PAGE_UP/PAGE_DOWN jump two
 *     rows, HOME/END jump to the ends, ENTER/SPACE activate.
 *   - egui__gridview_hover() / clear_hover() track the hovered item
 *     (drawn with a light-grey tile fill).
 *   - egui_gridview_scroll_to() scrolls so the given item is visible.
 *
 * Render / scrollbar:
 *   - egui__gridview_paint() draws the grid (CSS background, border,
 *     visible tiles, built-in scrollbar via egui_scrollbar_rects).
 *   - egui__gridview_scrollbar_info() reports the body rect and
 *     scroll state so the host can draw / route its own scrollbar.
 */
#include "core/egui_internal.h"

/* gv_col - pick the 32-bit ARGB or 16-bit RGB565
 * representation of a color, matching the EGUI_COLOR_DEPTH
 * build setting. */
static GuiColor gv_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

/* gv_fmt_hash - format \#\ + decimal into buf (capacity cap). */
static void gv_fmt_hash(uint32_t v, char *buf, uint16_t cap)
{
    if (!buf || cap < 3u) return;
    char rev[12];
    uint16_t rn = 0u;
    if (v == 0u) {
        rev[rn++] = '0';
    } else {
        while (v > 0u && rn < (uint16_t)sizeof(rev)) {
            rev[rn++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    uint16_t p = 0u;
    buf[p++] = '#';
    while (rn > 0u && p + 1u < cap) buf[p++] = rev[--rn];
    buf[p] = '\0';
}

/* gv_reset - reset a gridview slot to its defaults:
 * no items, 0 cols (auto), desktop 88x72 / 8px-gap cells
 * (embedded 68x52 / 4px), scroll 0, no selection/hover, no
 * callbacks. */
static void gv_reset(GuiGridViewSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->item_count = 0u;
    s->cols = 0u;
    s->cell_w = EGUI_DESKTOP ? 88 : 68;
    s->cell_h = EGUI_DESKTOP ? 72 : 52;
    s->gap = EGUI_DESKTOP ? 8 : 4;
    s->scroll_y = 0;
    s->selected_idx = -1;
    s->hover_idx = -1;
    s->get_label = (GuiGridLabelFn)0;
    s->draw_cell = (GuiGridDrawCellFn)0;
    s->on_select = (void (*)(GuiIdx, uint32_t, void *))0;
    s->on_activate = (void (*)(GuiIdx, uint32_t, void *))0;
}

/* find_gv - locate the gridview slot bound to a live
 * TAG_GRIDVIEW node (mutable context); NULL when unbound. */
static GuiGridViewSlot *find_gv(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GRIDVIEW) {
        return (GuiGridViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_GRIDVIEWS; i++) {
        if (ctx->gridviews[i].node == idx) return &ctx->gridviews[i];
    }
    return (GuiGridViewSlot *)0;
}

/* find_gv_c - const-context variant of find_gv. */
static const GuiGridViewSlot *find_gv_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GRIDVIEW) {
        return (const GuiGridViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_GRIDVIEWS; i++) {
        if (ctx->gridviews[i].node == idx) return &ctx->gridviews[i];
    }
    return (const GuiGridViewSlot *)0;
}

/* ensure_gv - find the slot, or claim a free pool entry for
 * the node and initialize it. NULL when the pool is full. */
static GuiGridViewSlot *ensure_gv(GuiCtx *ctx, GuiIdx idx)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GRIDVIEW) {
        return (GuiGridViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_GRIDVIEWS; i++) {
        if (ctx->gridviews[i].node == EGUI_NULL_IDX) {
            gv_reset(&ctx->gridviews[i]);
            ctx->gridviews[i].node = idx;
            return &ctx->gridviews[i];
        }
    }
    return (GuiGridViewSlot *)0;
}

/* gv_cols_for_width - the effective column count: the explicit
 * s->cols when set (> 0), otherwise auto-fit: floor((avail_w +
 * gap) / (cell_w + gap)), clamped to [1, 255]. */
static uint16_t gv_cols_for_width(const GuiGridViewSlot *s, int32_t avail_w)
{
    if (s && s->cols > 0u) return s->cols;
    int32_t cw = (s && s->cell_w > 0) ? s->cell_w : (EGUI_DESKTOP ? 88 : 68);
    int32_t gap = (s && s->gap >= 0) ? s->gap : 4;
    int32_t denom = cw + gap;
    if (denom <= 0) denom = 1;
    int32_t c = (avail_w + gap) / denom;
    if (c < 1) c = 1;
    if (c > 255) c = 255;
    return (uint16_t)c;
}

/* gv_metrics - resolve the grid body rect and tile geometry.
 *
 * The body is the node rect inset by (pad + border_w), minimum
 * 2px. A 7px column is reserved on the right when the grid is
 * scrollable (total_h > body height) to make room for the
 * built-in scrollbar. The column count, cell width, cell height
 * and gap are returned; max_scroll is the maximum vertical scroll
 * offset (0 when the grid fits) and total_h the full content
 * height in pixels.
 *
 * All out-params may be NULL. Returns false when the node is
 * dead/hidden or the body is too small (< 12px in either axis).
 */
static bool gv_metrics(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body, uint16_t *out_cols,
                       int16_t *out_col_w, int16_t *out_cell_h, int16_t *out_gap,
                       int32_t *out_max_scroll, int64_t *out_total_h)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_GRIDVIEW) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 2) inset = 2;

    GuiRect body = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                     (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    int32_t bw = (int32_t)body.x2 - body.x1 + 1;
    int32_t bh = (int32_t)body.y2 - body.y1 + 1;
    if (bw < 12 || bh < 12) return false;

    int16_t ch = (s && s->cell_h > 0) ? s->cell_h : (EGUI_DESKTOP ? 72 : 52);
    int16_t gap = (s && s->gap >= 0) ? s->gap : (EGUI_DESKTOP ? 8 : 4);
    uint32_t cnt = s ? s->item_count : 0u;

    uint16_t cols = gv_cols_for_width(s, bw);
    uint64_t rows = (cnt > 0u) ? (((uint64_t)cnt + cols - 1u) / cols) : 0u;
    int64_t total_h = (rows > 0u) ? ((int64_t)rows * ch + (int64_t)(rows - 1u) * gap) : 0;

    int32_t eff_w = bw;
    if (total_h > bh && bw > 20) {
        eff_w = bw - 7;
        cols = gv_cols_for_width(s, eff_w);
        rows = (cnt > 0u) ? (((uint64_t)cnt + cols - 1u) / cols) : 0u;
        total_h = (rows > 0u) ? ((int64_t)rows * ch + (int64_t)(rows - 1u) * gap) : 0;
    }

    int32_t total_gaps = (int32_t)(cols - 1u) * gap;
    int32_t col_w = (eff_w - total_gaps) / (int32_t)cols;
    if (col_w < 8) col_w = 8;

    int64_t max_s64 = (total_h > bh) ? (total_h - bh) : 0;
    int32_t max_s = (max_s64 > 0x7FFFFFFF) ? 0x7FFFFFFF : (int32_t)max_s64;

    if (out_body) *out_body = body;
    if (out_cols) *out_cols = cols;
    if (out_col_w) *out_col_w = (int16_t)(col_w > 32767 ? 32767 : col_w);
    if (out_cell_h) *out_cell_h = ch;
    if (out_gap) *out_gap = gap;
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = total_h;
    return true;
}

/* gv_clamp_scroll - clamp s->scroll_y into [0, max_scroll];
 * reset to 0 when the node is no longer measurable. */
static void gv_clamp_scroll(const GuiCtx *ctx, GuiIdx idx, GuiGridViewSlot *s)
{
    int32_t max_s = 0;
    if (gv_metrics(ctx, idx, (GuiRect *)0, (uint16_t *)0, (int16_t *)0, (int16_t *)0,
                   (int16_t *)0, &max_s, (int64_t *)0)) {
        if (s->scroll_y < 0) s->scroll_y = 0;
        if (s->scroll_y > max_s) s->scroll_y = max_s;
    } else {
        s->scroll_y = 0;
    }
}

/* gv_commit_select - commit a selection change: update
 * selected_idx, invalidate the node, fire on_select. No-op when
 * the index is out of range or unchanged. */
static void gv_commit_select(GuiCtx *ctx, GuiIdx idx, GuiGridViewSlot *s, uint32_t item_idx)
{
    if (!s || item_idx >= s->item_count) return;
    int32_t next = (item_idx > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)item_idx;
    if (s->selected_idx != next) {
        s->selected_idx = next;
        egui_invalidate_node(ctx, idx);
        if (s->on_select) s->on_select(idx, item_idx, ctx->user_data);
    }
}

/* egui__gridview_init - initialize every gridview slot to its
 * defaults. Called once at context creation. */
void egui__gridview_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_GRIDVIEWS; i++) gv_reset(&ctx->gridviews[i]);
}

/* egui__gridview_free - reset the gridview slot bound to node
 *  when that node is destroyed. */
void egui__gridview_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_GRIDVIEWS; i++) {
        if (ctx->gridviews[i].node == idx) gv_reset(&ctx->gridviews[i]);
    }
}

/* egui__gridview_scrollbar_info - report the body rect, max
 * scroll offset, total content height and current (clamped)
 * scroll_y for this gridview. Returns false when the node is
 * dead/hidden or too small. Out-params may be NULL. */
bool egui__gridview_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                   int32_t *out_max_scroll, int64_t *out_total_h,
                                   int32_t *out_scroll_y)
{
    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    int32_t max_s = 0;
    int64_t th = 0;
    if (!gv_metrics(ctx, idx, out_body, (uint16_t *)0, (int16_t *)0, (int16_t *)0,
                    (int16_t *)0, &max_s, &th)) {
        return false;
    }
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = th;
    if (out_scroll_y) {
        int32_t sy = s ? s->scroll_y : 0;
        if (sy < 0) sy = 0;
        if (sy > max_s) sy = max_s;
        *out_scroll_y = sy;
    }
    return true;
}

/* egui_gridview_set_model - set the item count and label
 * provider.  may be NULL (the \#N\ decimal hash is
 * used instead). The hover is cleared and the selection is
 * reset when the new count no longer covers it; the scroll is
 * re-clamped.
 */
bool egui_gridview_set_model(GuiCtx *ctx, GuiIdx idx, uint32_t item_count, GuiGridLabelFn get_label)
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (!s) return false;
    s->item_count = item_count;
    s->get_label = get_label;
    s->hover_idx = -1;
    if (s->selected_idx >= 0 && (uint32_t)s->selected_idx >= item_count) {
        s->selected_idx = -1;
    }
    gv_clamp_scroll(ctx, idx, s);
    egui_invalidate_node(ctx, idx);
    return true;
}

/* egui_gridview_set_cell_size - set the tile geometry:
 * cell_w/cell_h (positive values only) and the inter-tile gap
 * (>= 0). The scroll is re-clamped afterward. */
void egui_gridview_set_cell_size(GuiCtx *ctx, GuiIdx idx, int16_t cell_w, int16_t cell_h,
                                 int16_t gap)
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (!s) return;
    if (cell_w > 0) s->cell_w = cell_w;
    if (cell_h > 0) s->cell_h = cell_h;
    if (gap >= 0) s->gap = gap;
    gv_clamp_scroll(ctx, idx, s);
    egui_invalidate_node(ctx, idx);
}

/* egui_gridview_set_cols - fix the column count (0 = auto-fit
 * to the available width). The scroll is re-clamped. */
void egui_gridview_set_cols(GuiCtx *ctx, GuiIdx idx, uint16_t cols)
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (!s) return;
    s->cols = cols;
    gv_clamp_scroll(ctx, idx, s);
    egui_invalidate_node(ctx, idx);
}

/* egui_gridview_set_draw_cell - install a custom cell renderer
 * (NULL restores the built-in renderer). The renderer returns
 * true when it fully painted the cell; the built-in renderer
 * runs only when the custom one returns false. */
void egui_gridview_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiGridDrawCellFn draw_cell)
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (!s) return;
    s->draw_cell = draw_cell;
    egui_invalidate_node(ctx, idx);
}

/* egui_gridview_set_on_select - install the selection-change
 * callback (NULL clears it). Fired on every selection commit,
 * including via egui_gridview_set_selected(). */
void egui_gridview_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_select)(GuiIdx node, uint32_t item_idx, void *user))
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (s) s->on_select = on_select;
}

/* egui_gridview_set_on_activate - install the activate
 * callback (NULL clears it). Fired when the user clicks an
 * already-selected item or presses ENTER/SPACE on it. */
void egui_gridview_set_on_activate(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_activate)(GuiIdx node, uint32_t item_idx, void *user))
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (s) s->on_activate = on_activate;
}

/* egui_gridview_set_selected - set the selected item index;
 * negative or out-of-range indices clear the selection. Does not
 * scroll to the item (use egui_gridview_scroll_to() for that).
 */
void egui_gridview_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx)
{
    GuiGridViewSlot *s = ensure_gv(ctx, idx);
    if (!s) return;
    if (item_idx < 0 || (uint32_t)item_idx >= s->item_count) item_idx = -1;
    if (s->selected_idx != item_idx) {
        s->selected_idx = item_idx;
        egui_invalidate_node(ctx, idx);
    }
}

/* egui_gridview_get_selected - the selected item index (-1 when
 * none selected or the slot is unbound). */
int32_t egui_gridview_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    return s ? s->selected_idx : -1;
}

/* egui_gridview_set_scroll - set the vertical scroll offset,
 * clamped to [0, max_scroll]. No-op when the node is unbound.
 */
void egui_gridview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (!s) return;
    int32_t max_s = 0;
    if (!gv_metrics(ctx, idx, (GuiRect *)0, (uint16_t *)0, (int16_t *)0, (int16_t *)0,
                    (int16_t *)0, &max_s, (int64_t *)0)) {
        max_s = 0;
    }
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > max_s) scroll_y = max_s;
    if (s->scroll_y != scroll_y) {
        s->scroll_y = scroll_y;
        egui_invalidate_node(ctx, idx);
    }
}

/* egui_gridview_get_scroll - the current vertical scroll
 * offset (0 when the slot is unbound). */
int32_t egui_gridview_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    return s ? s->scroll_y : 0;
}

/* egui_gridview_scroll_to - scroll so the given item is fully
 * visible: the item's row is brought into the viewport from the
 * top when above it, or from the bottom when below it. No-op
 * when the item index is out of range. */
void egui_gridview_scroll_to(GuiCtx *ctx, GuiIdx idx, uint32_t item_idx)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (!s || item_idx >= s->item_count) return;
    GuiRect body;
    uint16_t cols = 1u;
    int16_t cw = 0, ch = 0, gap = 0;
    int32_t max_s = 0;
    if (!gv_metrics(ctx, idx, &body, &cols, &cw, &ch, &gap, &max_s, (int64_t *)0) || cols == 0u) {
        return;
    }
    uint32_t row = item_idx / cols;
    int64_t top = (int64_t)row * ((int64_t)ch + gap);
    int64_t bot = top + ch - 1;
    int32_t bh = (int32_t)body.y2 - body.y1 + 1;
    int32_t sy = s->scroll_y;
    if (top < sy) sy = (int32_t)top;
    else if (bot >= (int64_t)sy + bh) sy = (int32_t)(bot - bh + 1);
    egui_gridview_set_scroll(ctx, idx, sy);
}

/* egui_gridview_effective_cols - the column count that will
 * actually be used for the current node width (explicit cols or
 * auto-fit); 1 when the node is dead/hidden/too small. */
uint16_t egui_gridview_effective_cols(const GuiCtx *ctx, GuiIdx idx)
{
    uint16_t cols = 1u;
    if (!gv_metrics(ctx, idx, (GuiRect *)0, &cols, (int16_t *)0, (int16_t *)0,
                    (int16_t *)0, (int32_t *)0, (int64_t *)0)) {
        return 1u;
    }
    return cols;
}

/* egui_gridview_viewport - the body rect and max scroll offset
 * for this gridview. Out-params may be NULL. */
bool egui_gridview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body, int32_t *out_max_scroll)
{
    return gv_metrics(ctx, idx, out_body, (uint16_t *)0, (int16_t *)0, (int16_t *)0,
                      (int16_t *)0, out_max_scroll, (int64_t *)0);
}

/* egui_gridview_item_rect - the screen-space rect of the
 * given item (accounting for the current scroll offset). Returns
 * false when the item is out of range or the rect does not
 * fit in int16_t. */
bool egui_gridview_item_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t item_idx, GuiRect *out_rect)
{
    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    if (!s || item_idx >= s->item_count) return false;
    GuiRect body;
    uint16_t cols = 1u;
    int16_t cw = 0, ch = 0, gap = 0;
    int32_t max_s = 0;
    if (!gv_metrics(ctx, idx, &body, &cols, &cw, &ch, &gap, &max_s, (int64_t *)0) || cols == 0u) {
        return false;
    }
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    uint32_t row = item_idx / cols;
    uint32_t col = item_idx % cols;
    int64_t ry = (int64_t)body.y1 + (int64_t)row * ((int64_t)ch + gap) - sy;
    if (ry < -32768 || ry + ch > 32767) return false;
    int16_t x1 = (int16_t)(body.x1 + (int32_t)col * ((int32_t)cw + gap));
    int16_t y1 = (int16_t)ry;
    if (out_rect) {
        *out_rect = (GuiRect) { x1, y1, (int16_t)(x1 + cw - 1), (int16_t)(y1 + ch - 1) };
    }
    return true;
}

/* gv_hit_item - map a screen pixel to the item under it (the
 * one whose tile contains the point after accounting for
 * scroll_y), or -1 when the point is in a gap, outside the
 * body, or past the last item. */
static int32_t gv_hit_item(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    if (!s || s->item_count == 0u) return -1;
    GuiRect body;
    uint16_t cols = 1u;
    int16_t cw = 0, ch = 0, gap = 0;
    int32_t max_s = 0;
    if (!gv_metrics(ctx, idx, &body, &cols, &cw, &ch, &gap, &max_s, (int64_t *)0) || cols == 0u) {
        return -1;
    }
    if (!egui__pt_in_rect(body, x, y)) return -1;

    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int64_t rel_y = (int64_t)(y - body.y1) + sy;
    int32_t rel_x = (int32_t)x - body.x1;
    int32_t row_step = (int32_t)ch + gap;
    int32_t col_step = (int32_t)cw + gap;
    if (row_step <= 0 || col_step <= 0 || rel_y < 0 || rel_x < 0) return -1;

    uint64_t row = (uint64_t)(rel_y / row_step);
    int64_t y_in = rel_y % row_step;
    if (y_in >= ch) return -1;

    uint64_t col = (uint64_t)(rel_x / col_step);
    int32_t x_in = rel_x % col_step;
    if (col >= cols || x_in >= cw) return -1;

    uint64_t item = row * cols + col;
    if (item >= s->item_count || item > 0x7FFFFFFFu) return -1;
    return (int32_t)item;
}

/* egui__gridview_hover - update the hovered item to the one
 * under the given screen point (-1 when none); invalidates the
 * node when the hover target changes. */
void egui__gridview_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (!s) return;
    int32_t nh = gv_hit_item(ctx, idx, x, y);
    if (s->hover_idx != nh) {
        s->hover_idx = nh;
        egui_invalidate_node(ctx, idx);
    }
}

/* egui__gridview_clear_hover - clear the hovered item
 * (pointer left the node); invalidates when it was set. */
void egui__gridview_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (s && s->hover_idx != -1) {
        s->hover_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/* egui__gridview_click - commit the item under the click:
 * a click on a non-selected item commits the selection
 * (on_select); a click on the already-selected item fires
 * on_activate. No-op when the click lands in a gap. */
void egui__gridview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (!s || s->item_count == 0u) return;
    int32_t hit = gv_hit_item(ctx, idx, x, y);
    if (hit < 0) return;
    bool was_sel = (s->selected_idx == hit);
    if (!was_sel) {
        gv_commit_select(ctx, idx, s, (uint32_t)hit);
    } else if (s->on_activate) {
        s->on_activate(idx, (uint32_t)hit, ctx->user_data);
    }
}

/* egui__gridview_key - keyboard navigation:
 *
 *   ENTER / SPACE : activate the selected item (on_activate).
 *   LEFT / RIGHT  : move to the previous / next item.
 *   UP / DOWN     : move up / down one row (clamped to the grid
 *                  edges).
 *   PAGE_UP / PAGE_DOWN : jump up / down two rows.
 *   HOME / END    : jump to the first / last item.
 *
 * After a move the selection is committed and the view is
 * scrolled to the new item (egui_gridview_scroll_to).
 */
void egui__gridview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiGridViewSlot *s = find_gv(ctx, idx);
    if (!s || s->item_count == 0u) return;
    uint16_t cols = egui_gridview_effective_cols(ctx, idx);
    if (cols == 0u) cols = 1u;

    if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        if (s->selected_idx >= 0 && (uint32_t)s->selected_idx < s->item_count && s->on_activate) {
            s->on_activate(idx, (uint32_t)s->selected_idx, ctx->user_data);
        }
        return;
    }

    uint32_t last = s->item_count - 1u;
    uint32_t cur = (s->selected_idx >= 0 && (uint32_t)s->selected_idx <= last)
                       ? (uint32_t)s->selected_idx
                       : 0u;
    uint32_t next = cur;
    if (s->selected_idx < 0) {
        next = (key == EGUI_KEY_END) ? last : 0u;
    } else if (key == EGUI_KEY_LEFT) {
        if (cur > 0u) next = cur - 1u;
    } else if (key == EGUI_KEY_RIGHT) {
        if (cur < last) next = cur + 1u;
    } else if (key == EGUI_KEY_UP) {
        next = (cur >= cols) ? (cur - cols) : 0u;
    } else if (key == EGUI_KEY_DOWN) {
        next = (cur + cols <= last) ? (cur + cols) : last;
    } else if (key == EGUI_KEY_PAGE_UP) {
        uint32_t jump = (uint32_t)cols * 2u;
        next = (cur > jump) ? (cur - jump) : 0u;
    } else if (key == EGUI_KEY_PAGE_DOWN) {
        uint32_t jump = (uint32_t)cols * 2u;
        next = (cur + jump <= last) ? (cur + jump) : last;
    } else if (key == EGUI_KEY_HOME) {
        next = 0u;
    } else if (key == EGUI_KEY_END) {
        next = last;
    } else {
        return;
    }

    gv_commit_select(ctx, idx, s, next);
    egui_gridview_scroll_to(ctx, idx, next);
}

/* egui__gridview_paint - render the gridview.
 *
 * 1. CSS background / border (rounded rect + 1px border; blue
 *    border when focused).
 * 2. Visible tiles: only the rows intersecting the clip are
 *    drawn. Each tile is a rounded rect with a 1px border and a
 *    centered label; the built-in label is \#N\ (decimal) when
 *    no get_label is installed. The custom draw_cell callback
 *    runs first and can fully paint the tile (return true to
 *    suppress the built-in rendering).
 * 3. Scrollbar: the built-in scrollbar track + thumb, drawn when
 *    the grid is scrollable and egui_scrollbar_rects reports the
 *    rects (the thumb is highlighted when hovered/dragged).
 */
void egui__gridview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 8u : 6u);
    GuiColor bg = st->has_bg ? st->bg_color : gv_col(0xFFF8FAFCu, 0xF7DFu);
    GuiColor bd = st->border_w ? st->border_color : gv_col(0xFFCBD5E1u, 0xCE79u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, bd);
    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, 1u, gv_col(0xFF2563EBu, 0x231Du));
    }

    const GuiGridViewSlot *s = find_gv_c(ctx, idx);
    if (!s || s->item_count == 0u) return;

    GuiRect body;
    uint16_t cols = 1u;
    int16_t cw = 0, ch = 0, gap = 0;
    int32_t max_s = 0;
    if (!gv_metrics(ctx, idx, &body, &cols, &cw, &ch, &gap, &max_s, (int64_t *)0) || cols == 0u) {
        return;
    }

    GuiRect bclip;
    if (!egui__rect_intersect(body, *clip, &bclip)) return;

    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int32_t row_step = (int32_t)ch + gap;
    if (row_step <= 0) return;

    int64_t vis_top = (int64_t)(bclip.y1 - body.y1) + sy;
    int64_t vis_bot = (int64_t)(bclip.y2 - body.y1) + sy;
    if (vis_bot < 0) return;
    if (vis_top < 0) vis_top = 0;

    uint64_t first_row = (uint64_t)(vis_top / row_step);
    uint64_t last_row = (uint64_t)(vis_bot / row_step);
    uint64_t total_rows = ((uint64_t)s->item_count + cols - 1u) / cols;
    if (first_row >= total_rows) return;
    if (last_row >= total_rows) last_row = total_rows - 1u;

    GuiColor cell_bg = gv_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor cell_hov = gv_col(0xFFE2E8F0u, 0xE73Cu);
    GuiColor cell_sel = gv_col(0xFFDBEAFEu, 0xD6FFu);
    GuiColor bd_norm = gv_col(0xFFE2E8F0u, 0xE73Cu);
    GuiColor bd_sel = gv_col(0xFF2563EBu, 0x231Du);
    GuiColor fg_norm = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : gv_col(0xFF0F172Au, 0x0841u);
    GuiColor fg_sel = gv_col(0xFF1D4ED8u, 0x1A7Bu);
    uint8_t crad = EGUI_DESKTOP ? 6u : 4u;

    for (uint64_t row = first_row; row <= last_row; row++) {
        int64_t ry64 = (int64_t)body.y1 + (int64_t)row * row_step - sy;
        if (ry64 < -32768 || ry64 + ch > 32767) continue;
        int16_t ry1 = (int16_t)ry64;
        int16_t ry2 = (int16_t)(ry1 + ch - 1);

        for (uint16_t col = 0u; col < cols; col++) {
            uint64_t item64 = row * cols + col;
            if (item64 >= s->item_count) break;
            uint32_t item = (uint32_t)item64;
            int16_t rx1 = (int16_t)(body.x1 + (int32_t)col * ((int32_t)cw + gap));
            GuiRect cr = { rx1, ry1, (int16_t)(rx1 + cw - 1), ry2 };
            GuiRect cclip;
            if (!egui__rect_intersect(cr, bclip, &cclip)) continue;

            bool is_sel = (s->selected_idx >= 0 && (uint32_t)s->selected_idx == item);
            bool is_hov = (s->hover_idx >= 0 && (uint32_t)s->hover_idx == item);

            bool custom_done = false;
            if (s->draw_cell) {
                custom_done = s->draw_cell(ctx, idx, item, cr, tile, &cclip, buf, stride,
                                           is_sel, is_hov, ctx->user_data);
            }
            if (!custom_done) {
                GuiColor fill = is_sel ? cell_sel : (is_hov ? cell_hov : cell_bg);
                GuiColor cbd = is_sel ? bd_sel : bd_norm;
                egui_draw_rrect(buf, stride, tile, &cclip, cr, crad, fill);
                egui_draw_rrect_border(buf, stride, tile, &cclip, cr, crad, 1u, cbd);
                char lbl[48];
                lbl[0] = '\0';
                if (s->get_label) s->get_label(item, lbl, (uint16_t)sizeof(lbl), ctx->user_data);
                if (!lbl[0]) gv_fmt_hash(item, lbl, (uint16_t)sizeof(lbl));
                GuiRect tb = { (int16_t)(cr.x1 + 4), (int16_t)(cr.y1 + 2),
                               (int16_t)(cr.x2 - 4), (int16_t)(cr.y2 - 2) };
                GuiRect tclip;
                if (tb.x1 <= tb.x2 && tb.y1 <= tb.y2 && egui__rect_intersect(tb, cclip, &tclip)) {
                    egui_paint_str_in_rect(ctx, buf, stride, tile, &tclip, tb, lbl, st->font_size,
                                           is_sel ? fg_sel : fg_norm, TEXT_ALIGN_CENTER);
                }
            }
        }
    }

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
        GuiRect tclip;
        if (egui__rect_intersect(sb_tr, *clip, &tclip)) {
            GuiColor tr_c = gv_col(0x2664748Bu, 0xDEFBu);
            bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
            GuiColor th_c = hot ? gv_col(0xCC2563EBu, 0x1A7Bu) : gv_col(0x9964748Bu, 0x7BEFu);
            egui_draw_rrect(buf, stride, tile, &tclip, sb_tr, 2u, tr_c);
            GuiRect hclip;
            if (egui__rect_intersect(sb_th, *clip, &hclip)) {
                egui_draw_rrect(buf, stride, tile, &hclip, sb_th, 2u, th_c);
            }
        }
    }
}
