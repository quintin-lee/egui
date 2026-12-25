/*
 * egui_tabs.c - TAG_TABS tabbed container widget implementation.
 */
#include "core/egui_internal.h"

#if EGUI_USE_TABS

GuiTabsSlot *egui__tabs_find_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (GuiTabsSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (GuiTabsSlot *)0;
}

const GuiTabsSlot *egui__tabs_find_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return (const GuiTabsSlot *)0;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) return &ctx->tabs[i];
    }
    return (const GuiTabsSlot *)0;
}
/* ------------------------- tabs helpers ------------------------- */
/**
 * Compute the natural pixel width (horizontal tabs) or height
 * (vertical tabs) of tab @p t.  For horizontal tabs this is the
 * text width plus horizontal padding and (if closable) the close-
 * button width, clamped to [min_w, 32767].  For vertical tabs it
 * is the line height plus 12 px padding, clamped to min_h.
 *
 * @param ctx       Context.
 * @param ts        The tabs slot (read-only).
 * @param t         Tab index.
 * @param font_size Font size in px used for measurement.
 * @param is_vert   true if tabs are in vertical layout.
 * @return           Natural length in px.
 */
static int16_t tabs_natural_len(const GuiCtx *ctx, const GuiTabsSlot *ts, uint16_t t,
                                uint8_t font_size, bool is_vert)
{
    if (is_vert) {
        int16_t lh = egui_font_line_height(ctx, font_size);
        int16_t h = (int16_t)(lh + 12);
        int16_t min_h = EGUI_LAYOUT_CTRL_MIN_H;
        return (h < min_h) ? min_h : h;
    }
    int16_t tw = 0, th = 0;
    if (ts->labels && t < ts->count && ts->labels[t]) {
        egui_measure_text(ctx, ts->labels[t], font_size, &tw, &th);
    }
    int16_t pad_tab = EGUI_DESKTOP ? 24 : 14;
    int16_t close_w = (ts->flags & EGUI_TABS_CLOSABLE) ? (EGUI_DESKTOP ? 18 : 14) : 0;
    int32_t w = (int32_t)tw + pad_tab + close_w;
    int32_t min_w = EGUI_DESKTOP ? 64 : 44;
    if (w < min_w) w = min_w;
    if (w > 32767) w = 32767;
    return (int16_t)w;
}

/**
 * Adjust ts->scroll_offset so the active tab is fully visible in
 * the scrollable viewport.  Only applies when EGUI_TABS_SCROLLABLE
 * is set and the total tab length exceeds the viewport.
 *
 * @param ctx  Context.
 * @param idx  TABS node.
 * @param ts   The tabs slot (mutable).
 * Side effects: may modify ts->scroll_offset.
 */
void egui__tabs_ensure_visible(const GuiCtx *ctx, GuiIdx idx, GuiTabsSlot *ts)
{
    if (!ts || ts->count == 0u || !(ts->flags & EGUI_TABS_SCROLLABLE)) return;
    GuiRect vp;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, (GuiRect *)0, (GuiRect *)0, &max_s) || max_s <= 0) {
        ts->scroll_offset = 0;
        return;
    }
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    int32_t vp_len = is_vert ? ((int32_t)vp.y2 - vp.y1 + 1) : ((int32_t)vp.x2 - vp.x1 + 1);
    int32_t pos = 0;
    int32_t tlen = 0;
    for (uint16_t t = 0u; t <= ts->active && t < ts->count; t++) {
        int16_t len = tabs_natural_len(ctx, ts, t, st.font_size, is_vert);
        if (t == ts->active)
            tlen = len;
        else
            pos += len;
    }
    int32_t off = ts->scroll_offset;
    if (pos < off)
        off = pos;
    else if (pos + tlen > off + vp_len)
        off = pos + tlen - vp_len;
    if (off < 0) off = 0;
    if (off > max_s) off = max_s;
    ts->scroll_offset = (int16_t)off;
}

/**
 * Find which tab (or its close button) is under (x,y).  The tab
 * rects are clipped to the scrollable viewport.
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param x         Screen x.
 * @param y         Screen y.
 * @param out_close Set to true if the hit point is inside the
 *                  close-button rect of the hit tab.
 * @return           Tab index, or -1.
 */
int16_t egui__tabs_hit_at(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool *out_close)
{
    if (out_close) *out_close = false;
    const GuiTabsSlot *ts = egui__tabs_find_slot_c(ctx, idx);
    if (!ts || ts->count == 0u) return -1;
    GuiRect vp;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, (GuiRect *)0, (GuiRect *)0, (int16_t *)0)) return -1;
    if (x < vp.x1 || x > vp.x2 || y < vp.y1 || y > vp.y2) return -1;
    for (uint16_t i = 0u; i < ts->count; i++) {
        GuiRect tr, cr;
        if (!egui_tabs_item_rect(ctx, idx, i, &tr, &cr)) continue;
        if (tr.x1 < vp.x1) tr.x1 = vp.x1;
        if (tr.y1 < vp.y1) tr.y1 = vp.y1;
        if (tr.x2 > vp.x2) tr.x2 = vp.x2;
        if (tr.y2 > vp.y2) tr.y2 = vp.y2;
        if (tr.x1 <= tr.x2 && tr.y1 <= tr.y2 && x >= tr.x1 && x <= tr.x2 && y >= tr.y1 &&
            y <= tr.y2) {
            if ((ts->flags & EGUI_TABS_CLOSABLE) && cr.x1 <= cr.x2 && x >= cr.x1 && x <= cr.x2 &&
                y >= cr.y1 && y <= cr.y2) {
                if (out_close) *out_close = true;
            }
            return (int16_t)i;
        }
    }
    return -1;
}

/**
 * Show the panel corresponding to the active tab and hide all
 * others.  Only applies when panels are associated via
 * egui_tabs_set_panels.
 *
 * @param ctx  Context.
 * @param ts   The tabs slot (read-only).
 * Side effects: calls egui_set_visible on each panel node.
 */
static void tabs_sync_panels(GuiCtx *ctx, const GuiTabsSlot *ts)
{
    if (!ts || !ts->panels || ts->panel_count == 0) return;
    for (uint16_t i = 0; i < ts->panel_count; i++) {
        if (ts->panels[i] != EGUI_NULL_IDX) {
            egui_set_visible(ctx, ts->panels[i], i == ts->active);
        }
    }
}

/**
 * Set the active tab to @p next, clamp it, sync panel visibility,
 * invalidate the node, and fire the on_change callback if the
 * active tab changed.
 *
 * @param ctx   Context.
 * @param idx   TABS node.
 * @param next  Desired tab index; clamped to [0, count-1].
 * Side effects: invalidates node; fires ts->on_change.
 */
void egui__tabs_commit_active(GuiCtx *ctx, GuiIdx idx, uint16_t next)
{
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (!ts || ts->count == 0) return;
    if (next >= ts->count) next = (uint16_t)(ts->count - 1);
    bool changed = (ts->active != next);
    ts->active = next;
    egui__tabs_ensure_visible(ctx, idx, ts);
    tabs_sync_panels(ctx, ts);
    egui_invalidate_node(ctx, idx);
    if (changed && ts->on_change) ts->on_change(idx, next, ctx->user_data);
}

/* ------------------------- tabs widget API ------------------------- */
/**
 * Configure the tab labels and active index for a TABS node.  The
 * labels array must outlive the node.  Panel visibility is synced
 * and a relayout is requested.
 *
 * @param ctx     Context.
 * @param idx     TABS node.
 * @param labels  Array of NUL-terminated tab label strings.
 * @param count   Number of tabs.
 * @param active  Initial active tab index (clamped to [0, count-1]).
 * @return        true on success.
 */
bool egui_tabs_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *labels, uint16_t count,
                         uint16_t active)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS) return false;
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (!ts) {
        for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
            if (ctx->tabs[i].node == EGUI_NULL_IDX) {
                ts = &ctx->tabs[i];
                ts->node = idx;
                ts->hover_tab = -1;
                ts->hover_close = -1;
                ts->flags = 0u;
                ts->scroll_offset = 0;
                ts->panels = (const GuiIdx *)0;
                ts->panel_count = 0;
                ts->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
                ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (!ts) return false;
    ts->labels = labels;
    ts->count = labels ? count : 0u;
    ts->active = (ts->count > 0u && active < ts->count) ? active : 0u;
    ts->hover_tab = -1;
    ts->hover_close = -1;
    egui__tabs_ensure_visible(ctx, idx, ts);
    tabs_sync_panels(ctx, ts);
    ctx->relayout = true;
    egui_invalidate_node(ctx, idx);
    return true;
}

/**
 * Associate body panels with the tabs of a TABS node.  Only the
 * panel at the active index is shown; others are hidden.  The
 * panels array must outlive the node.
 *
 * @param ctx     Context.
 * @param idx     TABS node.
 * @param panels  Array of node indices (one per tab).
 * @param count   Number of panels (should equal the tab count).
 * Side effects: calls tabs_sync_panels; shows/hides panels.
 */
void egui_tabs_set_panels(GuiCtx *ctx, GuiIdx idx, const GuiIdx *panels, uint16_t count)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS) return;
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (!ts) {
        for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
            if (ctx->tabs[i].node == EGUI_NULL_IDX) {
                ts = &ctx->tabs[i];
                ts->node = idx;
                ts->labels = (const char *const *)0;
                ts->count = 0u;
                ts->active = 0u;
                ts->hover_tab = -1;
                ts->hover_close = -1;
                ts->flags = 0u;
                ts->scroll_offset = 0;
                ts->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
                ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (!ts) return;
    ts->panels = panels;
    ts->panel_count = panels ? count : 0u;
    tabs_sync_panels(ctx, ts);
}

/**
 * @return the active tab index, or 0 if not found.
 */
uint16_t egui_tabs_get_active(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTabsSlot *ts = egui__tabs_find_slot_c(ctx, idx);
    return ts ? ts->active : 0;
}

/**
 * Set the active tab index.  Panel visibility is synced and the
 * node is invalidated.
 *
 * @param ctx    Context.
 * @param idx    TABS node.
 * @param index  New active tab (clamped to [0, count-1]).
 * Side effects: egui__tabs_ensure_visible; tabs_sync_panels; invalidates
 *   the node.
 */
void egui_tabs_set_active(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (!ts || ts->count == 0) return;
    if (index >= ts->count) index = (uint16_t)(ts->count - 1);
    if (ts->active != index) {
        ts->active = index;
        egui__tabs_ensure_visible(ctx, idx, ts);
        tabs_sync_panels(ctx, ts);
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * Set the tab-change callback on a TABS node.
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param on_change Callback (node, index, user_data).
 */
void egui_tabs_set_on_change(GuiCtx *ctx, GuiIdx idx,
                             void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS) return;
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (!ts) {
        for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
            if (ctx->tabs[i].node == EGUI_NULL_IDX) {
                ts = &ctx->tabs[i];
                ts->node = idx;
                ts->labels = (const char *const *)0;
                ts->count = 0;
                ts->active = 0;
                ts->hover_tab = -1;
                ts->hover_close = -1;
                ts->flags = 0u;
                ts->scroll_offset = 0;
                ts->panels = (const GuiIdx *)0;
                ts->panel_count = 0;
                ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
                break;
            }
        }
    }
    if (ts) ts->on_change = on_change;
}

static GuiTabsSlot *ensure_tabs_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TABS)
        return (GuiTabsSlot *)0;
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (ts) return ts;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == EGUI_NULL_IDX) {
            ts = &ctx->tabs[i];
            ts->node = idx;
            ts->labels = (const char *const *)0;
            ts->count = 0;
            ts->active = 0;
            ts->hover_tab = -1;
            ts->hover_close = -1;
            ts->flags = 0u;
            ts->scroll_offset = 0;
            ts->panels = (const GuiIdx *)0;
            ts->panel_count = 0;
            ts->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
            ts->on_close = (void (*)(GuiIdx, uint16_t, void *))0;
            return ts;
        }
    }
    return (GuiTabsSlot *)0;
}

/**
 * Set the flag bits on a TABS node (EGUI_TABS_CLOSABLE,
 * EGUI_TABS_SCROLLABLE, EGUI_TABS_VERTICAL, …).  Requests a
 * relayout when flags change.
 *
 * @param ctx    Context.
 * @param idx    TABS node.
 * @param flags  New flag value.
 */
void egui_tabs_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiTabsSlot *ts = ensure_tabs_slot(ctx, idx);
    if (!ts) return;
    if (ts->flags != flags) {
        ts->flags = flags;
        egui__tabs_ensure_visible(ctx, idx, ts);
        ctx->relayout = true;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current flags of a TABS node, or 0.
 */
uint8_t egui_tabs_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTabsSlot *ts = egui__tabs_find_slot_c(ctx, idx);
    return ts ? ts->flags : 0u;
}

/**
 * Set the tab-close callback on a TABS node (only relevant when
 * EGUI_TABS_CLOSABLE is set).
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param on_close  Callback (node, index, user_data).
 */
void egui_tabs_set_on_close(GuiCtx *ctx, GuiIdx idx,
                            void (*on_close)(GuiIdx node, uint16_t index, void *user))
{
    GuiTabsSlot *ts = ensure_tabs_slot(ctx, idx);
    if (ts) ts->on_close = on_close;
}

/**
 * Set the scroll offset of a scrollable TABS node.  The offset is
 * clamped to [0, max_scroll].
 *
 * @param ctx    Context.
 * @param idx    TABS node.
 * @param offset New scroll offset in px.
 * Side effects: invalidates the node if the offset changed.
 */
void egui_tabs_set_scroll(GuiCtx *ctx, GuiIdx idx, int16_t offset)
{
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, idx);
    if (!ts) return;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, &max_s)) {
        return;
    }
    if (offset < 0) offset = 0;
    if (offset > max_s) offset = max_s;
    if (ts->scroll_offset != offset) {
        ts->scroll_offset = offset;
        egui_invalidate_node(ctx, idx);
    }
}

/**
 * @return the current scroll offset, clamped to [0, max_scroll].
 */
int16_t egui_tabs_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTabsSlot *ts = egui__tabs_find_slot_c(ctx, idx);
    if (!ts) return 0;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, &max_s)) {
        return 0;
    }
    if (ts->scroll_offset < 0) return 0;
    return (ts->scroll_offset > max_s) ? max_s : ts->scroll_offset;
}

/**
 * Fill in the scroll-related rects for a TABS node: the tab strip
 * viewport, the prev/next arrow rects (when scrollable), and the
 * maximum scroll offset.
 *
 * @param ctx            Context.
 * @param idx            TABS node.
 * @param out_vp         Output: tab strip viewport rect.
 * @param out_prev       Output: prev-arrow rect.
 * @param out_next       Output: next-arrow rect.
 * @param out_max_scroll Output: maximum scroll offset in px.
 * @return               true if the node has a valid viewport.
 */
bool egui_tabs_scroll_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_vp, GuiRect *out_prev,
                           GuiRect *out_next, int16_t *out_max_scroll)
{
    const GuiTabsSlot *ts = egui__tabs_find_slot_c(ctx, idx);
    if (!ts || ts->count == 0u) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return false;
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
    if (ix1 > ix2 || iy1 > iy2) return false;

    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    bool is_scroll = (ts->flags & EGUI_TABS_SCROLLABLE) != 0u;
    GuiRect vp = {ix1, iy1, ix2, iy2};
    GuiRect prev_r = {0, 0, -1, -1};
    GuiRect next_r = {0, 0, -1, -1};
    int16_t max_s = 0;

    if (is_scroll) {
        int32_t total = 0;
        for (uint16_t t = 0u; t < ts->count; t++) {
            total += tabs_natural_len(ctx, ts, t, st.font_size, is_vert);
        }
        int32_t avail = is_vert ? ((int32_t)iy2 - iy1 + 1) : ((int32_t)ix2 - ix1 + 1);
        int16_t arrow_sz = EGUI_DESKTOP ? 20 : 16;
        if (total > avail && avail > arrow_sz * 2 + 8) {
            if (is_vert) {
                prev_r = (GuiRect){ix1, iy1, ix2, (int16_t)(iy1 + arrow_sz - 1)};
                next_r = (GuiRect){ix1, (int16_t)(iy2 - arrow_sz + 1), ix2, iy2};
                vp = (GuiRect){ix1, (int16_t)(iy1 + arrow_sz + 2), ix2,
                               (int16_t)(iy2 - arrow_sz - 2)};
                int32_t vp_len = (int32_t)vp.y2 - vp.y1 + 1;
                int32_t diff = total - vp_len;
                max_s = (diff > 32767) ? 32767 : (int16_t)(diff > 0 ? diff : 0);
            } else {
                prev_r = (GuiRect){ix1, iy1, (int16_t)(ix1 + arrow_sz - 1), iy2};
                next_r = (GuiRect){(int16_t)(ix2 - arrow_sz + 1), iy1, ix2, iy2};
                vp = (GuiRect){(int16_t)(ix1 + arrow_sz + 2), iy1, (int16_t)(ix2 - arrow_sz - 2),
                               iy2};
                int32_t vp_len = (int32_t)vp.x2 - vp.x1 + 1;
                int32_t diff = total - vp_len;
                max_s = (diff > 32767) ? 32767 : (int16_t)(diff > 0 ? diff : 0);
            }
        }
    }
    if (out_vp) *out_vp = vp;
    if (out_prev) *out_prev = prev_r;
    if (out_next) *out_next = next_r;
    if (out_max_scroll) *out_max_scroll = max_s;
    return true;
}

/**
 * Compute the screen-space rect of a specific tab, and its
 * close-button rect (if closable).  In non-scrollable mode the
 * tabs divide the strip evenly; in scrollable mode each tab has
 * its natural width and the offset is applied.
 *
 * @param ctx       Context.
 * @param idx       TABS node.
 * @param tab_index Tab index (0-based).
 * @param out_tab   Output: tab rect.
 * @param out_close Output: close-button rect (degenerate if not
 *                  closable or too small).
 * @return          true if a valid tab rect was computed.
 */
bool egui_tabs_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t tab_index, GuiRect *out_tab,
                         GuiRect *out_close)
{
    const GuiTabsSlot *ts = egui__tabs_find_slot_c(ctx, idx);
    if (!ts || tab_index >= ts->count) return false;
    GuiRect vp;
    int16_t max_s = 0;
    if (!egui_tabs_scroll_info(ctx, idx, &vp, (GuiRect *)0, (GuiRect *)0, &max_s)) return false;

    bool is_vert = (ts->flags & EGUI_TABS_VERTICAL) != 0u;
    bool is_scroll = (ts->flags & EGUI_TABS_SCROLLABLE) != 0u;
    int16_t off_scroll = ts->scroll_offset;
    if (off_scroll < 0) off_scroll = 0;
    if (off_scroll > max_s) off_scroll = max_s;

    GuiRect seg = {0, 0, -1, -1};
    if (!is_scroll) {
        if (is_vert) {
            int16_t vh = (int16_t)(vp.y2 - vp.y1 + 1);
            int16_t sy1 = (int16_t)(vp.y1 + (int32_t)tab_index * vh / (int32_t)ts->count);
            int16_t sy2 =
                (int16_t)(vp.y1 + (int32_t)(tab_index + 1u) * vh / (int32_t)ts->count - 1);
            seg = (GuiRect){vp.x1, sy1, vp.x2, sy2};
        } else {
            int16_t vw = (int16_t)(vp.x2 - vp.x1 + 1);
            int16_t sx1 = (int16_t)(vp.x1 + (int32_t)tab_index * vw / (int32_t)ts->count);
            int16_t sx2 =
                (int16_t)(vp.x1 + (int32_t)(tab_index + 1u) * vw / (int32_t)ts->count - 1);
            seg = (GuiRect){sx1, vp.y1, sx2, vp.y2};
        }
    } else {
        CssComputed st;
        egui_resolve_style(ctx, &ctx->nodes[idx], &st);
        int32_t pos = 0;
        for (uint16_t t = 0u; t < tab_index; t++) {
            pos += tabs_natural_len(ctx, ts, t, st.font_size, is_vert);
        }
        int16_t tlen = tabs_natural_len(ctx, ts, tab_index, st.font_size, is_vert);
        if (is_vert) {
            int32_t sy1 = (int32_t)vp.y1 + pos - off_scroll;
            int32_t sy2 = sy1 + tlen - 1;
            if (sy1 < -32000 || sy2 > 32000 || sy2 < vp.y1 || sy1 > vp.y2) return false;
            seg = (GuiRect){vp.x1, (int16_t)sy1, vp.x2, (int16_t)sy2};
        } else {
            int32_t sx1 = (int32_t)vp.x1 + pos - off_scroll;
            int32_t sx2 = sx1 + tlen - 1;
            if (sx1 < -32000 || sx2 > 32000 || sx2 < vp.x1 || sx1 > vp.x2) return false;
            seg = (GuiRect){(int16_t)sx1, vp.y1, (int16_t)sx2, vp.y2};
        }
    }

    if (out_close) {
        *out_close = (GuiRect){0, 0, -1, -1};
        if ((ts->flags & EGUI_TABS_CLOSABLE) != 0u) {
            int16_t csz = EGUI_DESKTOP ? 14 : 12;
            int16_t sw = (int16_t)(seg.x2 - seg.x1 + 1);
            int16_t sh = (int16_t)(seg.y2 - seg.y1 + 1);
            if (sw >= csz + 10 && sh >= csz + 2) {
                int16_t cx2 = (int16_t)(seg.x2 - 4);
                int16_t cx1 = (int16_t)(cx2 - csz + 1);
                int16_t cy1 = (int16_t)(seg.y1 + (sh - csz) / 2);
                int16_t cy2 = (int16_t)(cy1 + csz - 1);
                *out_close = (GuiRect){cx1, cy1, cx2, cy2};
            }
        }
    }
    if (out_tab) *out_tab = seg;
    return seg.x1 <= seg.x2 && seg.y1 <= seg.y2;
}

#else
typedef int egui_disabled_tu_tabs_t;
#endif /* EGUI_USE_TABS */
