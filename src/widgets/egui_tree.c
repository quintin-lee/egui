/*
 * egui_tree.c - virtualized hierarchical tree view widget (TAG_TREE).
 *
 * A tree node renders a flat, depth-encoded array of GuiTreeItem records.
 * Hierarchy is expressed purely by the per-item depth field: an item is a
 * "parent" when it carries EGUI_TREE_HAS_CHILDREN or when the next item's
 * depth is greater than its own. Children of a collapsed parent are skipped
 * by every visible-row walk (tree_walk_visible / tree_item_at_vis_row), so
 * only the currently visible rows are measured, hit-tested and painted.
 *
 * Per-node state lives in the ctx->trees[] slot table (EGUI_MAX_TREES
 * entries). Items themselves are borrowed from the caller, as are the
 * on_select / on_toggle / on_activate callbacks.
 */
#include "core/egui_internal.h"

/* ----- Slot lookup ----- */

/*
 * Find the tree slot bound to node idx.
 *
 * @param ctx  context; the node must be alive and tagged TAG_TREE.
 * @param idx  node index.
 * @return     pointer into ctx->trees[], or 0 when unbound.
 */
static GuiTreeSlot *find_tree_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TREE) {
        return (GuiTreeSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_TREES; i++) {
        if (ctx->trees[i].node == idx) return &ctx->trees[i];
    }
    return (GuiTreeSlot *)0;
}

/*
 * Const variant of find_tree_slot() for read-only callers (measure, paint,
 * hit tests). Same liveness/tag checks, returns const pointer.
 */
static const GuiTreeSlot *find_tree_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TREE) {
        return (const GuiTreeSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_TREES; i++) {
        if (ctx->trees[i].node == idx) return &ctx->trees[i];
    }
    return (const GuiTreeSlot *)0;
}

/*
 * Find or lazily allocate the tree slot for node idx, initializing it with
 * the platform defaults: row height 26 (desktop) / 20 (mobile) px, indent
 * step 16 / 12 px, nothing selected or hovered.
 *
 * @return pointer to the slot, or 0 when the node is not an alive tree or
 *         the slot table (EGUI_MAX_TREES) is full.
 */
static GuiTreeSlot *ensure_tree_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (ts) return ts;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TREE) {
        return (GuiTreeSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_TREES; i++) {
        if (ctx->trees[i].node == EGUI_NULL_IDX) {
            ts = &ctx->trees[i];
            ts->node = idx;
            ts->items = (GuiTreeItem *)0;
            ts->count = 0u;
            ts->row_height = EGUI_DESKTOP ? 26 : 20;
            ts->indent_px = EGUI_DESKTOP ? 16 : 12;
            ts->scroll_y = 0;
            ts->selected_item = -1;
            ts->hover_item = -1;
            ts->on_select = (void (*)(GuiIdx, uint16_t, void *))0;
            ts->on_toggle = (void (*)(GuiIdx, uint16_t, bool, void *))0;
            ts->on_activate = (void (*)(GuiIdx, uint16_t, void *))0;
            return ts;
        }
    }
    return (GuiTreeSlot *)0;
}

/* ----- Visible-row geometry ----- */

/*
 * Effective row height in px: the slot's row_height when positive, else the
 * platform default (26 desktop / 20 mobile).
 */
static int16_t tree_eff_row_h(const GuiTreeSlot *ts)
{
    if (ts && ts->row_height > 0) return ts->row_height;
    return EGUI_DESKTOP ? 26 : 20;
}

/*
 * Effective per-level indent step in px: the slot's indent_px when positive,
 * else the platform default (16 desktop / 12 mobile).
 */
static int16_t tree_eff_indent(const GuiTreeSlot *ts)
{
    if (ts && ts->indent_px > 0) return ts->indent_px;
    return EGUI_DESKTOP ? 16 : 12;
}

/*
 * True when item i has children: either it carries EGUI_TREE_HAS_CHILDREN,
 * or the next item (i+1) exists and is deeper (a depth-increase implies
 * nested content even without the explicit flag).
 */
static bool tree_has_children(const GuiTreeSlot *ts, uint16_t i)
{
    if (!ts || !ts->items || i >= ts->count) return false;
    if (ts->items[i].flags & EGUI_TREE_HAS_CHILDREN) return true;
    return (uint16_t)(i + 1u) < ts->count && ts->items[i + 1u].depth > ts->items[i].depth;
}

/*
 * Count visible rows; optionally report the visible-row index of target_item
 * (out_vis_row, set to -1 when the item itself is hidden under a collapsed
 * parent). Pass 0xFFFFu for target_item to skip the lookup.
 *
 * "hiding" means we are inside the subtree of a collapsed parent at depth
 * hidden_above; every deeper item is skipped until an item at depth
 * <= hidden_above re-opens the walk.
 *
 * @return number of visible rows (0 when there are no items).
 */
static uint16_t tree_walk_visible(const GuiTreeSlot *ts, uint16_t target_item,
                                  int32_t *out_vis_row)
{
    if (out_vis_row) *out_vis_row = -1;
    if (!ts || !ts->items || ts->count == 0u) return 0u;
    uint16_t vis = 0u;
    bool hiding = false;
    uint8_t hidden_above = 0u;
    for (uint16_t i = 0u; i < ts->count; i++) {
        if (hiding) {
            if (ts->items[i].depth > hidden_above) continue;
            hiding = false;
        }
        if (i == target_item && out_vis_row) *out_vis_row = (int32_t)vis;
        vis++;
        if (tree_has_children(ts, i) && !(ts->items[i].flags & EGUI_TREE_EXPANDED)) {
            hiding = true;
            hidden_above = ts->items[i].depth;
        }
    }
    return vis;
}

/*
 * Inverse of the walk: item index for visible row want_vis, or -1 when the
 * row does not exist (want_vis < 0 or out of range).
 */
static int32_t tree_item_at_vis_row(const GuiTreeSlot *ts, int32_t want_vis)
{
    if (!ts || !ts->items || ts->count == 0u || want_vis < 0) return -1;
    int32_t vis = 0;
    bool hiding = false;
    uint8_t hidden_above = 0u;
    for (uint16_t i = 0u; i < ts->count; i++) {
        if (hiding) {
            if (ts->items[i].depth > hidden_above) continue;
            hiding = false;
        }
        if (vis == want_vis) return (int32_t)i;
        vis++;
        if (tree_has_children(ts, i) && !(ts->items[i].flags & EGUI_TREE_EXPANDED)) {
            hiding = true;
            hidden_above = ts->items[i].depth;
        }
    }
    return -1;
}

/*
 * Clamp ts->scroll_y into [0, max_scroll] for the tree's current viewport.
 * When the viewport cannot be computed (zero-sized or hidden ancestor) the
 * scroll offset is reset to 0.
 */
static void tree_clamp_scroll(const GuiCtx *ctx, GuiIdx idx, GuiTreeSlot *ts)
{
    GuiRect body;
    int32_t max_s = 0;
    if (egui_tree_viewport(ctx, idx, &body, &max_s)) {
        if (ts->scroll_y < 0) ts->scroll_y = 0;
        if (ts->scroll_y > max_s) ts->scroll_y = max_s;
    } else {
        ts->scroll_y = 0;
    }
}

/*
 * Select item_idx, skipping disabled items and no-ops. On a real change the
 * node is invalidated and on_select is invoked.
 */
static void tree_commit_select(GuiCtx *ctx, GuiIdx idx, GuiTreeSlot *ts, uint16_t item_idx)
{
    if (!ts || !ts->items || item_idx >= ts->count) return;
    if (ts->items[item_idx].flags & EGUI_TREE_DISABLED) return;
    int32_t next = (int32_t)item_idx;
    if (ts->selected_item == next) return;
    ts->selected_item = next;
    egui_invalidate_node(ctx, idx);
    if (ts->on_select) ts->on_select(idx, item_idx, ctx->user_data);
}

/* ----- Lifecycle ----- */

/*
 * Reset the whole tree slot table to defaults (desktop/mobile row heights
 * and indents, nothing selected/hovered, no callbacks). Called from
 * egui_init().
 */
void egui__tree_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_TREES; i++) {
        ctx->trees[i].node = EGUI_NULL_IDX;
        ctx->trees[i].items = (GuiTreeItem *)0;
        ctx->trees[i].count = 0u;
        ctx->trees[i].row_height = EGUI_DESKTOP ? 26 : 20;
        ctx->trees[i].indent_px = EGUI_DESKTOP ? 16 : 12;
        ctx->trees[i].scroll_y = 0;
        ctx->trees[i].selected_item = -1;
        ctx->trees[i].hover_item = -1;
        ctx->trees[i].on_select = (void (*)(GuiIdx, uint16_t, void *))0;
        ctx->trees[i].on_toggle = (void (*)(GuiIdx, uint16_t, bool, void *))0;
        ctx->trees[i].on_activate = (void (*)(GuiIdx, uint16_t, void *))0;
    }
}

/*
 * Release the slot bound to node idx when that node is removed. The item
 * array is caller-owned and intentionally NOT freed; the slot is just
 * cleared to its unbound state (items = 0, count = 0, no callbacks).
 */
void egui__tree_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_TREES; i++) {
        if (ctx->trees[i].node == idx) {
            ctx->trees[i].node = EGUI_NULL_IDX;
            ctx->trees[i].items = (GuiTreeItem *)0;
            ctx->trees[i].count = 0u;
            ctx->trees[i].scroll_y = 0;
            ctx->trees[i].selected_item = -1;
            ctx->trees[i].hover_item = -1;
            ctx->trees[i].on_select = (void (*)(GuiIdx, uint16_t, void *))0;
            ctx->trees[i].on_toggle = (void (*)(GuiIdx, uint16_t, bool, void *))0;
            ctx->trees[i].on_activate = (void (*)(GuiIdx, uint16_t, void *))0;
        }
    }
}

/*
 * Report the data needed to draw a scrollbar for this tree: the body rect,
 * the max scroll offset, the total content height (visible rows * row
 * height), and the current scroll_y.
 *
 * @return true when the tree has scrollable content (max_scroll > 0);
 *         out_* may be 0 to skip individual values.
 */
bool egui__tree_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                               int32_t *out_max_scroll, int64_t *out_total_h,
                               int32_t *out_scroll_y)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    if (!ts) return false;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_tree_viewport(ctx, idx, &body, &max_s) || max_s <= 0) return false;
    uint16_t vis = tree_walk_visible(ts, 0xFFFFu, (int32_t *)0);
    int16_t rh = tree_eff_row_h(ts);
    if (out_body) *out_body = body;
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = (int64_t)vis * (int64_t)rh;
    if (out_scroll_y) *out_scroll_y = ts->scroll_y;
    return true;
}

/* ----- Pointer input ----- */

/*
 * Map a pointer position (x, y) to the tree item index under it, or -1.
 * The x range is shrunk by 8 px when a scrollbar occupies the right edge,
 * so clicks on the scrollbar never select a row. -1 is also returned for
 * points outside the body or on a row that is hidden (collapsed ancestor).
 */
static int32_t tree_hit_item_y(const GuiCtx *ctx, GuiIdx idx, const GuiTreeSlot *ts,
                               int16_t x, int16_t y)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!ts || !egui_tree_viewport(ctx, idx, &body, &max_s)) return -1;
    int16_t avail_x2 = (max_s > 0) ? (int16_t)(body.x2 - 8) : body.x2;
    if (x < body.x1 || x > avail_x2 || y < body.y1 || y > body.y2) return -1;
    int16_t rh = tree_eff_row_h(ts);
    if (rh <= 0) return -1;
    // Convert to a scrolled content coordinate, then to a visible-row index.
    int32_t rel_y = ((int32_t)y - body.y1) + ts->scroll_y;
    if (rel_y < 0) return -1;
    int32_t vis_row = rel_y / rh;
    return tree_item_at_vis_row(ts, vis_row);
}

/*
 * Update ts->hover_item for a pointer at (x, y). Disabled items never take
 * the hover; a change invalidates the node so the hover highlight repaints.
 */
void egui__tree_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts) return;
    int32_t hi = tree_hit_item_y(ctx, idx, ts, x, y);
    if (hi >= 0 && (uint16_t)hi < ts->count && (ts->items[hi].flags & EGUI_TREE_DISABLED)) {
        hi = -1;
    }
    if (ts->hover_item != hi) {
        ts->hover_item = hi;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Drop the hover state (pointer left the tree). The clear is applied lazily
 * at paint time; no explicit invalidation is issued here.
 */
void egui__tree_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (ts && ts->hover_item != -1) ts->hover_item = -1;
}

/*
 * Handle a click at (x, y):
 *  - A click inside a parent's chevron column (the 13-px band reported by
 *    egui_tree_item_rect as out_chevron) toggles expand/collapse instead of
 *    selecting.
 *  - Any other click on a non-disabled, visible row selects it via
 *    tree_commit_select().
 * Disabled rows and points outside the body are ignored.
 */
void egui__tree_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts || !ts->items || ts->count == 0u) return;
    int32_t item = tree_hit_item_y(ctx, idx, ts, x, y);
    if (item < 0 || (uint16_t)item >= ts->count) return;
    uint16_t uidx = (uint16_t)item;
    if (ts->items[uidx].flags & EGUI_TREE_DISABLED) return;

    GuiRect rbox, cbox;
    if (tree_has_children(ts, uidx) && egui_tree_item_rect(ctx, idx, uidx, &rbox, &cbox) &&
        egui__pt_in_rect(cbox, x, y)) {
        egui_tree_toggle(ctx, idx, uidx);
        return;
    }
    tree_commit_select(ctx, idx, ts, uidx);
}

/* ----- Keyboard navigation ----- */

/*
 * Move the selection delta visible rows away from cur_item, skipping
 * disabled items in the travel direction.
 *
 * If cur_item is not currently visible (hidden under a collapsed ancestor,
 * or -1), the first enabled visible item is returned instead. The target
 * row is clamped to [0, vis_cnt - 1]; when that target row is disabled the
 * walk continues in the travel direction and, if it runs out, falls back
 * the other way, so arrow keys always land on *some* enabled item when
 * any exist.
 *
 * @return enabled item index, or -1 when there is no enabled item.
 */
static int32_t tree_step_visible(const GuiTreeSlot *ts, int32_t cur_item, int32_t delta)
{
    if (!ts || !ts->items || ts->count == 0u) return -1;
    uint16_t vis_cnt = tree_walk_visible(ts, 0xFFFFu, (int32_t *)0);
    if (vis_cnt == 0u) return -1;

    int32_t cur_vis = -1;
    if (cur_item >= 0 && (uint16_t)cur_item < ts->count) {
        tree_walk_visible(ts, (uint16_t)cur_item, &cur_vis);
    }
    if (cur_vis < 0) {
        for (int32_t v = 0; v < (int32_t)vis_cnt; v++) {
            int32_t cand = tree_item_at_vis_row(ts, v);
            if (cand >= 0 && !(ts->items[cand].flags & EGUI_TREE_DISABLED)) return cand;
        }
        return -1;
    }

    int32_t step_dir = (delta >= 0) ? 1 : -1;
    int32_t target_vis = cur_vis + delta;
    if (target_vis < 0) target_vis = 0;
    if (target_vis >= (int32_t)vis_cnt) target_vis = (int32_t)vis_cnt - 1;

    for (int32_t v = target_vis; v >= 0 && v < (int32_t)vis_cnt; v += step_dir) {
        int32_t cand = tree_item_at_vis_row(ts, v);
        if (cand >= 0 && !(ts->items[cand].flags & EGUI_TREE_DISABLED)) return cand;
    }
    for (int32_t v = target_vis - step_dir; v >= 0 && v < (int32_t)vis_cnt; v -= step_dir) {
        int32_t cand = tree_item_at_vis_row(ts, v);
        if (cand >= 0 && !(ts->items[cand].flags & EGUI_TREE_DISABLED)) return cand;
    }
    return -1;
}

/*
 * Keyboard navigation:
 *  - UP / DOWN / PAGE_UP / PAGE_DOWN / HOME / END move the selection
 *    (PAGE size = body height in rows, default 5 when unknown); after
 *    selecting, the tree scrolls the new row into view.
 *  - RIGHT expands the current item; when already expanded, moves into the
 *    first child (a deeper visible row).
 *  - LEFT collapses the current item when it is expanded, otherwise moves
 *    up to the nearest non-disabled ancestor row.
 *  - SPACE toggles parents, or fires on_activate on leaves.
 *  - ENTER fires on_activate, falling back to toggling a parent.
 * Navigation keys work with no selection (they pick the first enabled
 * item); item-specific keys are ignored when nothing is selected or it is
 * disabled.
 */
void egui__tree_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts || !ts->items || ts->count == 0u) return;

    int32_t cur = ts->selected_item;
    if (key == EGUI_KEY_UP || key == EGUI_KEY_DOWN ||
        key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN ||
        key == EGUI_KEY_HOME || key == EGUI_KEY_END) {
        // Page size in rows, derived from the body height when known.
        int32_t page = 5;
        GuiRect body;
        int16_t rh = tree_eff_row_h(ts);
        if (egui_tree_viewport(ctx, idx, &body, (int32_t *)0) && rh > 0) {
            page = ((int32_t)body.y2 - body.y1 + 1) / rh;
            if (page < 1) page = 1;
        }
        int32_t next = -1;
        if (key == EGUI_KEY_HOME) {
            uint16_t vis_cnt = tree_walk_visible(ts, 0xFFFFu, (int32_t *)0);
            for (int32_t v = 0; v < (int32_t)vis_cnt; v++) {
                int32_t cand = tree_item_at_vis_row(ts, v);
                if (cand >= 0 && !(ts->items[cand].flags & EGUI_TREE_DISABLED)) {
                    next = cand;
                    break;
                }
            }
        } else if (key == EGUI_KEY_END) {
            uint16_t vis_cnt = tree_walk_visible(ts, 0xFFFFu, (int32_t *)0);
            for (int32_t v = (int32_t)vis_cnt - 1; v >= 0; v--) {
                int32_t cand = tree_item_at_vis_row(ts, v);
                if (cand >= 0 && !(ts->items[cand].flags & EGUI_TREE_DISABLED)) {
                    next = cand;
                    break;
                }
            }
        } else {
            int32_t d = 0;
            if (key == EGUI_KEY_UP) d = -1;
            else if (key == EGUI_KEY_DOWN) d = 1;
            else if (key == EGUI_KEY_PAGE_UP) d = -page;
            else if (key == EGUI_KEY_PAGE_DOWN) d = page;
            next = tree_step_visible(ts, cur, d);
        }
        if (next >= 0) {
            tree_commit_select(ctx, idx, ts, (uint16_t)next);
            egui_tree_scroll_to_item(ctx, idx, (uint16_t)next);
        }
        return;
    }

    if (cur < 0 || (uint16_t)cur >= ts->count) return;
    uint16_t uidx = (uint16_t)cur;
    if (ts->items[uidx].flags & EGUI_TREE_DISABLED) return;

    if (key == EGUI_KEY_RIGHT) {
        if (tree_has_children(ts, uidx)) {
            if (!(ts->items[uidx].flags & EGUI_TREE_EXPANDED)) {
                egui_tree_set_expanded(ctx, idx, uidx, true);
            } else {
                int32_t nxt = tree_step_visible(ts, cur, 1);
                if (nxt > cur && ts->items[nxt].depth > ts->items[uidx].depth) {
                    tree_commit_select(ctx, idx, ts, (uint16_t)nxt);
                    egui_tree_scroll_to_item(ctx, idx, (uint16_t)nxt);
                }
            }
        }
    } else if (key == EGUI_KEY_LEFT) {
        if (tree_has_children(ts, uidx) && (ts->items[uidx].flags & EGUI_TREE_EXPANDED)) {
            egui_tree_set_expanded(ctx, idx, uidx, false);
        } else if (ts->items[uidx].depth > 0u) {
            uint8_t want_d = ts->items[uidx].depth;
            for (int32_t p = cur - 1; p >= 0; p--) {
                if (ts->items[p].depth < want_d && !(ts->items[p].flags & EGUI_TREE_DISABLED)) {
                    tree_commit_select(ctx, idx, ts, (uint16_t)p);
                    egui_tree_scroll_to_item(ctx, idx, (uint16_t)p);
                    break;
                }
            }
        }
    } else if (key == EGUI_KEY_SPACE) {
        if (tree_has_children(ts, uidx)) egui_tree_toggle(ctx, idx, uidx);
        else if (ts->on_activate) ts->on_activate(idx, uidx, ctx->user_data);
    } else if (key == EGUI_KEY_ENTER) {
        if (ts->on_activate) ts->on_activate(idx, uidx, ctx->user_data);
        else if (tree_has_children(ts, uidx)) egui_tree_toggle(ctx, idx, uidx);
    }
}

/*
 * Paint the tree: background/border, focus ring (ST_FOCUSED), every
 * visible row, and the scrollbar.
 *
 * Rows are walked once with the same "hiding" state machine as
 * tree_walk_visible(): a collapsed parent starts skipping its subtree.
 * Per row: selection (sel_bg) and hover (hov_bg) fills, a chevron drawn
 * as two short lines (down = expanded, right = collapsed) for parents,
 * and the label left-aligned at cx1 + 16 px. Disabled rows use fg_dis;
 * the selected row uses the darker fg_sel. Rows outside the clip are
 * skipped, and a row fully below the clip terminates the walk.
 */
static GuiColor tree_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

static bool tree_is_dark(GuiColor c)
{
#if EGUI_COLOR_DEPTH == 32
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    return (r + g + b) < 384u;
#else
    uint32_t r = ((c >> 11) & 0x1Fu) * 8u;
    uint32_t g = ((c >> 5) & 0x3Fu) * 4u;
    uint32_t b = (c & 0x1Fu) * 8u;
    return (r + g + b) < 384u;
#endif
}

static bool tree_ends_with(const char *s, const char *suf)
{
    if (!s || !suf) return false;
    uint32_t sl = 0u, fl = 0u;
    while (s[sl] != '\0') sl++;
    while (suf[fl] != '\0') fl++;
    if (sl < fl) return false;
    for (uint32_t i = 0u; i < fl; i++) {
        char a = s[sl - fl + i];
        char b = suf[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

static GuiColor tree_file_accent(const char *label, bool dark)
{
    if (tree_ends_with(label, ".c") || tree_ends_with(label, ".h") ||
        tree_ends_with(label, ".cpp") || tree_ends_with(label, ".hpp")) {
        return dark ? tree_col(0xFF38BDF8u, 0x3DFEu) : tree_col(0xFF2563EBu, 0x231Du);
    }
    if (tree_ends_with(label, ".css")) {
        return dark ? tree_col(0xFFC084FCu, 0xC43Fu) : tree_col(0xFF9333EAu, 0x919Du);
    }
    if (tree_ends_with(label, ".py")) {
        return dark ? tree_col(0xFF4ADE80u, 0x4EEFu) : tree_col(0xFF16A34Au, 0x1509u);
    }
    if (tree_ends_with(label, ".md") || tree_ends_with(label, ".txt")) {
        return dark ? tree_col(0xFF60A5FAu, 0x653Fu) : tree_col(0xFF0284C7u, 0x0418u);
    }
    if (tree_ends_with(label, ".json") || tree_ends_with(label, ".cmake")) {
        return dark ? tree_col(0xFFFBBF24u, 0xFD84u) : tree_col(0xFFD97706u, 0xDB00u);
    }
    return dark ? tree_col(0xFF64748Bu, 0x6391u) : tree_col(0xFF94A3B8u, 0x9517u);
}

static void tree_paint_icon(GuiColor *buf, int16_t stride, const GuiRect *tile,
                            const GuiRect *clip, int16_t ix, int16_t cy,
                            bool is_dir, bool expanded, const char *label,
                            bool dark, bool is_dis)
{
    if (is_dir) {
        GuiColor fc = is_dis ? (dark ? tree_col(0xFF475569u, 0x4AABu)
                                     : tree_col(0xFF94A3B8u, 0x9517u))
                             : (dark ? (expanded ? tree_col(0xFFFBBF24u, 0xFD84u)
                                                 : tree_col(0xFFF59E0Bu, 0xFCE0u))
                                     : (expanded ? tree_col(0xFFD97706u, 0xDB00u)
                                                 : tree_col(0xFFF59E0Bu, 0xFCE0u)));
        GuiRect tab = { ix, (int16_t)(cy - 4), (int16_t)(ix + 3), (int16_t)(cy - 3) };
        GuiRect body = { ix, (int16_t)(cy - 2), (int16_t)(ix + 8), (int16_t)(cy + 3) };
        egui_draw_rect(buf, stride, tile, clip, tab, fc);
        egui_draw_rrect(buf, stride, tile, clip, body, 1u, fc);
    } else {
        GuiColor doc_bd = dark ? tree_col(0xFF475569u, 0x4AABu) : tree_col(0xFF94A3B8u, 0x9517u);
        GuiColor acc = is_dis ? doc_bd : tree_file_accent(label, dark);
        GuiRect doc = { (int16_t)(ix + 1), (int16_t)(cy - 4), (int16_t)(ix + 7), (int16_t)(cy + 4) };
        GuiRect dot = { (int16_t)(ix + 3), (int16_t)(cy - 1), (int16_t)(ix + 5), (int16_t)(cy + 1) };
        egui_draw_rrect_border(buf, stride, tile, clip, doc, 1u, 1u, doc_bd);
        egui_draw_rect(buf, stride, tile, clip, dot, acc);
    }
}

void egui__tree_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                      const GuiRect *tile, const GuiRect *clip,
                      const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    uint8_t bw = st->border_w ? st->border_w : 1u;
    egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, bw, edge);

    if (n->state & ST_FOCUSED) {
        GuiColor focus_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, 2u, focus_c);
    }

    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    GuiRect body;
    int32_t max_scroll = 0;
    if (!ts || !ts->items || ts->count == 0u ||
        !egui_tree_viewport(ctx, idx, &body, &max_scroll)) {
        return;
    }

    GuiRect bclip;
    if (!egui__rect_intersect(body, *clip, &bclip)) return;

    // When a scrollbar is present, row highlights stop 8 px short of the
    // right edge so they never run under the thumb; labels stop 6 px
    // further in.
    int16_t rh = tree_eff_row_h(ts);
    int16_t indent = tree_eff_indent(ts);
    int16_t right_pad = (max_scroll > 0) ? 8 : 0;
    int16_t text_x2 = (int16_t)(body.x2 - right_pad - 6);
    int16_t bg_x2 = (int16_t)(body.x2 - right_pad);

    bool dark = tree_is_dark(bg);
    GuiColor sel_bg = dark ? tree_col(0xFF172554u, 0x112Au) : tree_col(0xFFDBEAFEu, 0xBDFEu);
    GuiColor hov_bg = dark ? tree_col(0xFF1E293Bu, 0x1947u) : tree_col(0xFFF1F5F9u, 0xEF7Du);
    GuiColor fg_norm = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : (dark ? tree_col(0xFFE2E8F0u, 0xE73Cu)
                                   : tree_col(0xFF0F172Au, 0x0841u));
    GuiColor fg_sel = dark ? tree_col(0xFF93C5FDu, 0x963Fu) : tree_col(0xFF1E3A8Au, 0x19D1u);
    GuiColor fg_dis = dark ? tree_col(0xFF475569u, 0x4AABu) : tree_col(0xFF94A3B8u, 0x9517u);
    GuiColor chev_c = dark ? tree_col(0xFF94A3B8u, 0x9517u) : tree_col(0xFF64748Bu, 0x7BEFu);
    GuiColor guide_c = dark ? tree_col(0xFF253247u, 0x2188u) : tree_col(0xFFE2E8F0u, 0xE73Cu);

    // Same hiding walk as tree_walk_visible, but also computes each row's
    // screen rect (ry1/ry2) from the scroll offset, and bails out once the
    // rows are entirely below the clip.
    int32_t vis_idx = 0;
    bool hiding = false;
    uint8_t hidden_above = 0u;
    for (uint16_t i = 0u; i < ts->count; i++) {
        if (hiding) {
            if (ts->items[i].depth > hidden_above) continue;
            hiding = false;
        }

        int32_t ry1 = (int32_t)body.y1 + vis_idx * rh - ts->scroll_y;
        int32_t ry2 = ry1 + rh - 1;
        vis_idx++;

        if (tree_has_children(ts, i) && !(ts->items[i].flags & EGUI_TREE_EXPANDED)) {
            hiding = true;
            hidden_above = ts->items[i].depth;
        }

        if (ry2 < bclip.y1) continue;
        if (ry1 > bclip.y2) break;

        GuiRect rbox = { body.x1, (int16_t)ry1, bg_x2, (int16_t)ry2 };
        GuiRect rclip;
        if (rbox.x1 > rbox.x2 || !egui__rect_intersect(rbox, bclip, &rclip)) continue;

        bool is_dis = (ts->items[i].flags & EGUI_TREE_DISABLED) != 0u;
        bool is_sel = !is_dis && (ts->selected_item == (int32_t)i);
        bool is_hov = !is_dis && !is_sel && (ts->hover_item == (int32_t)i);
        if (is_sel || is_hov) {
            GuiRect hbox = { (int16_t)(body.x1 + 2), (int16_t)ry1,
                             (int16_t)(bg_x2 - 2), (int16_t)ry2 };
            if (hbox.x1 <= hbox.x2) {
                egui_draw_rrect(buf, stride, tile, &rclip, hbox, 4u, is_sel ? sel_bg : hov_bg);
            }
        }

        /* Vertical indent guides for ancestor nesting levels. */
        for (uint8_t d = 0u; d < ts->items[i].depth; d++) {
            int16_t gx = (int16_t)(body.x1 + 12 + (int16_t)d * indent);
            if (gx >= rclip.x1 && gx <= rclip.x2) {
                GuiRect gr = { gx, (int16_t)ry1, gx, (int16_t)ry2 };
                egui_draw_rect(buf, stride, tile, &rclip, gr, guide_c);
            }
        }

        // Chevron column starts 6 px left of the row's label column and is
        // indented one indent step per nesting level.
        int16_t cx1 = (int16_t)(body.x1 + 6 + (int16_t)ts->items[i].depth * indent);
        int16_t cy = (int16_t)((ry1 + ry2) / 2);
        bool is_dir = tree_has_children(ts, i);
        bool is_exp = (ts->items[i].flags & EGUI_TREE_EXPANDED) != 0u;
        if (is_dir) {
            int16_t cx = (int16_t)(cx1 + 6);
            GuiColor cc = is_dis ? fg_dis : chev_c;
            if (is_exp) {
                egui_draw_line(buf, stride, tile, &rclip,
                               (int16_t)(cx - 3), (int16_t)(cy - 2), cx, (int16_t)(cy + 2), 1u, cc);
                egui_draw_line(buf, stride, tile, &rclip,
                               cx, (int16_t)(cy + 2), (int16_t)(cx + 3), (int16_t)(cy - 2), 1u, cc);
            } else {
                egui_draw_line(buf, stride, tile, &rclip,
                               (int16_t)(cx - 2), (int16_t)(cy - 3), (int16_t)(cx + 2), cy, 1u, cc);
                egui_draw_line(buf, stride, tile, &rclip,
                               (int16_t)(cx + 2), cy, (int16_t)(cx - 2), (int16_t)(cy + 3), 1u, cc);
            }
        }

        int16_t ix = (int16_t)(cx1 + 14);
        if (ix + 8 <= text_x2) {
            tree_paint_icon(buf, stride, tile, &rclip, ix, cy, is_dir, is_exp,
                            ts->items[i].label, dark, is_dis);
        }

        if (ts->items[i].label) {
            GuiRect tr = { (int16_t)(cx1 + 26), (int16_t)ry1, text_x2, (int16_t)ry2 };
            GuiRect tclip;
            if (tr.x1 <= tr.x2 && egui__rect_intersect(tr, rclip, &tclip)) {
                GuiColor fg = is_dis ? fg_dis : (is_sel ? fg_sel : fg_norm);
                egui_paint_str_in_rect(ctx, buf, stride, tile, &tclip, tr,
                                       ts->items[i].label, st->font_size, fg, TEXT_ALIGN_LEFT);
            }
        }
    }

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
        GuiRect tclip;
        if (egui__rect_intersect(sb_tr, *clip, &tclip)) {
            GuiColor tr_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x2664748Bu : 0xDEFBu);
            bool hot = (ctx->sb_hover_node == idx || ctx->sb_drag_node == idx);
            GuiColor th_c = hot
                                ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xCC2563EBu : 0x1A7Bu)
                                : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x9964748Bu : 0x7BEFu);
            egui_draw_rrect(buf, stride, tile, &tclip, sb_tr, 2u, tr_c);
            GuiRect hclip;
            if (egui__rect_intersect(sb_th, *clip, &hclip)) {
                egui_draw_rrect(buf, stride, tile, &hclip, sb_th, 2u, th_c);
            }
        }
    }
}

/* ----- Public API ----- */

/*
 * Bind the flat item array to the tree (borrowed, not copied). The scroll
 * offset and hover are reset; the selection is kept only while it stays in
 * [0, count). Items may be 0 to clear the tree (count must be 0 then).
 *
 * @return true on success, false when the node is not an alive tree or the
 *         slot table is full. Always invalidates the node.
 */
bool egui_tree_set_items(GuiCtx *ctx, GuiIdx idx, GuiTreeItem *items, uint16_t count)
{
    GuiTreeSlot *ts = ensure_tree_slot(ctx, idx);
    if (!ts) return false;
    ts->items = items;
    ts->count = items ? count : 0u;
    ts->scroll_y = 0;
    ts->hover_item = -1;
    if (ts->selected_item >= (int32_t)ts->count) ts->selected_item = -1;
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Set the row height in px; non-positive values fall back to the platform
 * default (26 desktop / 20 mobile). The scroll offset is re-clamped
 * afterwards. Invalidates the node.
 */
void egui_tree_set_row_height(GuiCtx *ctx, GuiIdx idx, int16_t row_height)
{
    GuiTreeSlot *ts = ensure_tree_slot(ctx, idx);
    if (!ts) return;
    ts->row_height = (row_height > 0) ? row_height : (EGUI_DESKTOP ? 26 : 20);
    tree_clamp_scroll(ctx, idx, ts);
    egui_invalidate_node(ctx, idx);
}

/*
 * Set the per-level indent step in px; non-positive values fall back to
 * the platform default (16 desktop / 12 mobile). Invalidates the node.
 */
void egui_tree_set_indent(GuiCtx *ctx, GuiIdx idx, int16_t indent_px)
{
    GuiTreeSlot *ts = ensure_tree_slot(ctx, idx);
    if (!ts) return;
    ts->indent_px = (indent_px > 0) ? indent_px : (EGUI_DESKTOP ? 16 : 12);
    egui_invalidate_node(ctx, idx);
}

/*
 * Select item_index (-1 clears the selection). Out-of-range values become
 * -1; disabled items refuse selection. On a real change the node is
 * invalidated and on_select fires.
 */
void egui_tree_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_index)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts) return;
    if (item_index < 0 || (uint16_t)item_index >= ts->count) item_index = -1;
    if (item_index >= 0 && (ts->items[item_index].flags & EGUI_TREE_DISABLED)) return;
    if (ts->selected_item == item_index) return;
    ts->selected_item = item_index;
    egui_invalidate_node(ctx, idx);
    if (item_index >= 0 && ts->on_select) {
        ts->on_select(idx, (uint16_t)item_index, ctx->user_data);
    }
}

/*
 * Currently selected item index, or -1 when nothing is selected or no slot
 * is bound to idx.
 */
int32_t egui_tree_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    return ts ? ts->selected_item : -1;
}

/*
 * Expand or collapse a parent item (only items with children, otherwise a
 * no-op; no-op when the state is already as requested).
 *
 * Collapsing hides the subtree, so if the current selection ends up
 * underneath item_index it is moved onto item_index itself and on_select
 * fires for it in addition to on_toggle.
 *
 * @param expanded  true to expand, false to collapse.
 * Side effects: tree_clamp_scroll, node invalidation, on_toggle, and
 * optionally on_select (selection rescue).
 */
void egui_tree_set_expanded(GuiCtx *ctx, GuiIdx idx, uint16_t item_index, bool expanded)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts || !ts->items || item_index >= ts->count) return;
    if (!tree_has_children(ts, item_index)) return;
    bool was = (ts->items[item_index].flags & EGUI_TREE_EXPANDED) != 0u;
    if (was == expanded) return;

    if (expanded) {
        ts->items[item_index].flags = (uint8_t)(ts->items[item_index].flags | EGUI_TREE_EXPANDED);
    } else {
        ts->items[item_index].flags = (uint8_t)(ts->items[item_index].flags & (uint8_t)~EGUI_TREE_EXPANDED);
    }

    // If the selected row lived inside the subtree being hidden, hoist the
    // selection up to the collapsed parent.
    bool sel_moved = false;
    if (!expanded && ts->selected_item > (int32_t)item_index &&
        (uint16_t)ts->selected_item < ts->count) {
        uint8_t parent_d = ts->items[item_index].depth;
        for (uint16_t k = (uint16_t)(item_index + 1u); k < ts->count; k++) {
            if (ts->items[k].depth <= parent_d) break;
            if ((int32_t)k == ts->selected_item) {
                ts->selected_item = (int32_t)item_index;
                sel_moved = true;
                break;
            }
        }
    }

    tree_clamp_scroll(ctx, idx, ts);
    egui_invalidate_node(ctx, idx);
    if (ts->on_toggle) ts->on_toggle(idx, item_index, expanded, ctx->user_data);
    if (sel_moved && ts->on_select) {
        ts->on_select(idx, (uint16_t)ts->selected_item, ctx->user_data);
    }
}

/*
 * Query the expand state of item_index; false for out-of-range items and
 * for non-parents.
 */
bool egui_tree_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    if (!ts || !ts->items || item_index >= ts->count) return false;
    return (ts->items[item_index].flags & EGUI_TREE_EXPANDED) != 0u;
}

/*
 * Flip the expand state of item_index (see egui_tree_set_expanded()).
 */
void egui_tree_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t item_index)
{
    bool cur = egui_tree_is_expanded(ctx, idx, item_index);
    egui_tree_set_expanded(ctx, idx, item_index, !cur);
}

/*
 * Set the scroll offset in px, clamped to [0, max_scroll] of the current
 * viewport. No-op when unchanged; otherwise invalidates the node.
 */
void egui_tree_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts) return;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_tree_viewport(ctx, idx, &body, &max_s)) max_s = 0;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > max_s) scroll_y = max_s;
    if (ts->scroll_y == scroll_y) return;
    ts->scroll_y = scroll_y;
    egui_invalidate_node(ctx, idx);
}

/*
 * Current scroll offset in px; 0 when no slot is bound to idx.
 */
int32_t egui_tree_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    return ts ? ts->scroll_y : 0;
}

/*
 * Scroll so item_index's visible row is in view: scroll up when the row
 * top is above the viewport, scroll down when the row bottom is below it.
 * No-op when the item is hidden (collapsed ancestor) or the viewport
 * cannot be computed.
 */
void egui_tree_scroll_to_item(GuiCtx *ctx, GuiIdx idx, uint16_t item_index)
{
    GuiTreeSlot *ts = find_tree_slot(ctx, idx);
    if (!ts || item_index >= ts->count) return;
    int32_t vis_row = -1;
    tree_walk_visible(ts, item_index, &vis_row);
    if (vis_row < 0) return;

    GuiRect body;
    int32_t max_s = 0;
    if (!egui_tree_viewport(ctx, idx, &body, &max_s)) return;
    int16_t rh = tree_eff_row_h(ts);
    int32_t body_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t top = vis_row * rh;
    int32_t bot = top + rh;
    int32_t next = ts->scroll_y;
    if (top < next) next = top;
    else if (bot > next + body_h) next = bot - body_h;
    egui_tree_set_scroll(ctx, idx, next);
}

/*
 * Number of rows currently visible (collapsed subtrees excluded); 0 when
 * no slot is bound to idx.
 */
uint16_t egui_tree_visible_count(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    return ts ? tree_walk_visible(ts, 0xFFFFu, (int32_t *)0) : 0u;
}

/*
 * Install the three event callbacks (any of them may be 0 to disable):
 *  - on_select(node, item_index, user)   on selection change
 *  - on_toggle(node, item_index, expanded, user) on expand/collapse
 *  - on_activate(node, item_index, user) on ENTER / leaf SPACE
 */
void egui_tree_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                             void (*on_select)(GuiIdx node, uint16_t item_index, void *user),
                             void (*on_toggle)(GuiIdx node, uint16_t item_index,
                                               bool expanded, void *user),
                             void (*on_activate)(GuiIdx node, uint16_t item_index, void *user))
{
    GuiTreeSlot *ts = ensure_tree_slot(ctx, idx);
    if (!ts) return;
    ts->on_select = on_select;
    ts->on_toggle = on_toggle;
    ts->on_activate = on_activate;
}

/*
 * Report the tree's body rect (interior after border + padding) and its
 * max scroll offset (visible rows * row height minus body height, in 64-bit
 * to avoid overflow, clamped to INT32).
 *
 * @return false when the slot is unbound, the node has no area, or an
 *         ancestor is hidden; out_* may be 0 to skip.
 */
bool egui_tree_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                        int32_t *out_max_scroll)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    if (!ts) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t bw = st.border_w ? (int16_t)st.border_w : 1;
    int16_t inset = (int16_t)(st.pad + bw);
    int16_t x1 = (int16_t)(n->x + inset);
    int16_t y1 = (int16_t)(n->y + inset);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t y2 = (int16_t)(n->y + n->h - 1 - inset);
    if (x1 > x2 || y1 > y2) return false;

    uint16_t vis_cnt = tree_walk_visible(ts, 0xFFFFu, (int32_t *)0);
    int16_t rh = tree_eff_row_h(ts);
    int64_t total_h = (int64_t)vis_cnt * (int64_t)rh;
    int32_t body_h = (int32_t)y2 - y1 + 1;
    int64_t max_s = (total_h > body_h) ? (total_h - body_h) : 0;
    if (max_s > 0x7FFFFFFF) max_s = 0x7FFFFFFF;
    if (out_body) *out_body = (GuiRect){ x1, y1, x2, y2 };
    if (out_max_scroll) *out_max_scroll = (int32_t)max_s;
    return true;
}

/*
 * Screen-space rects of item_index's row and its chevron column.
 *
 * out_row spans the full row width (shrunk 8 px on the right when a
 * scrollbar is present); out_chevron is the 13-px-wide hit band used to
 * decide "clicking the chevron" in egui__tree_click(). y coords may lie
 * off-screen when the item is scrolled out; they are bounded to
 * [-32000, 32000] to stay in int16 range.
 *
 * @return false when the slot is unbound, the item is out of range, hidden
 *         (collapsed ancestor), or the viewport cannot be computed.
 */
bool egui_tree_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index,
                         GuiRect *out_row, GuiRect *out_chevron)
{
    const GuiTreeSlot *ts = find_tree_slot_c(ctx, idx);
    if (!ts || !ts->items || item_index >= ts->count) return false;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_tree_viewport(ctx, idx, &body, &max_s)) return false;

    int32_t vis_row = -1;
    tree_walk_visible(ts, item_index, &vis_row);
    if (vis_row < 0) return false;

    int16_t rh = tree_eff_row_h(ts);
    int16_t indent = tree_eff_indent(ts);
    int32_t ry1 = (int32_t)body.y1 + vis_row * rh - ts->scroll_y;
    int32_t ry2 = ry1 + rh - 1;
    if (ry1 < -32000) ry1 = -32000;
    if (ry2 > 32000) ry2 = 32000;
    int16_t rx2 = (max_s > 0) ? (int16_t)(body.x2 - 8) : body.x2;
    if (out_row) *out_row = (GuiRect){ body.x1, (int16_t)ry1, rx2, (int16_t)ry2 };
    if (out_chevron) {
        int16_t cx1 = (int16_t)(body.x1 + 6 + (int16_t)ts->items[item_index].depth * indent);
        int16_t cx2 = (int16_t)(cx1 + 13);
        if (cx2 > rx2) cx2 = rx2;
        *out_chevron = (GuiRect){ cx1, (int16_t)ry1, cx2, (int16_t)ry2 };
    }
    return true;
}
