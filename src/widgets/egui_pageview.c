/*
 * egui_pageview.c - swipeable multi-page / carousel container (TAG_PAGEVIEW).
 *
 * A pageview lays out its child "pages" side by side, one page-width at a
 * time, and lets the user move between them by swiping (touch drag),
 * keyboard arrows (LEFT/RIGHT/HOME/END) or by clicking the indicator
 * dots.  Pages can optionally loop around the ends (EGUI_PAGEVIEW_LOOP).
 *
 * Each pageview owns one slot from the fixed ctx->pageviews[] pool
 * (EGUI_MAX_PAGEVIEWS, no allocation).  The slot tracks:
 *
 *   - the currently displayed page index (s->page, 0-based);
 *   - a live horizontal drag offset in pixels (s->drag_offset) so the
 *     pages follow the pointer while swiping;
 *   - behavior flags (indicators / loop / no-swipe);
 *   - an optional on_change callback.
 *
 * Page geometry: every page is placed at
 *     px = node.x + inset + (k - cur) * inner_w + drag_offset
 * so the visible page is centered and the others sit one page-width
 * away on either side.  When EGUI_PAGEVIEW_INDICATORS is set, a row of
 * dots is drawn in the bottom strip of the node.
 *
 * Swiping is direction-locked: the gesture only becomes a "swipe" once
 * the horizontal displacement reaches 6 px and dominates the vertical
 * one (adx >= ady), which lets vertical scrolling coexist with a
 * horizontal carousel.
 */
#include "core/egui_internal.h"

/*
 * Tag used to register / stop the page transition animation
 * (EGUI_EASE_OUT_QUAD, on the pageview node, id 0x3301).  The animation
 * value is the horizontal drag offset in pixels, eased from the release
 * point back to 0.
 */
#define EGUI_PAGEVIEW_ANIM_TAG 0x3301u

/* ----- shared helpers ----- */

/*
 * Pick the compile-time default color matching the active pixel format
 * (0xAARRGGBB in 32-bit mode, RGB565 in 16-bit mode).
 */
static GuiColor pv_col(uint32_t argb, uint16_t rgb565)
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
 * Reset a pageview slot to its pristine state: no node link, first page,
 * indicator dots enabled by default, no drag state, no callback.
 * EGUI_PAGEVIEW_INDICATORS (0x01) is the only flag set by default.
 */
static void pv_reset_slot(GuiPageViewSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->page = 0u;
    s->flags = EGUI_PAGEVIEW_INDICATORS;
    s->drag_offset = 0;
    s->drag_start_x = 0;
    s->drag_start_y = 0;
    s->dragging = false;
    s->swipe_locked = false;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

/*
 * Look up the pageview slot claiming node `idx`.
 * Returns: the GuiPageViewSlot*, or NULL when `idx` is dead, is not a
 *          TAG_PAGEVIEW node, or no slot in the pool claims it.
 */
static GuiPageViewSlot *find_pv_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGEVIEW) {
        return (GuiPageViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        if (ctx->pageviews[i].node == idx) return &ctx->pageviews[i];
    }
    return (GuiPageViewSlot *)0;
}

/*
 * const-variant of find_pv_slot for read-only (measure/paint) paths.
 * Returns: const GuiPageViewSlot* or NULL as find_pv_slot.
 */
static const GuiPageViewSlot *find_pv_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGEVIEW) {
        return (const GuiPageViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        if (ctx->pageviews[i].node == idx) return &ctx->pageviews[i];
    }
    return (const GuiPageViewSlot *)0;
}

/*
 * Find-or-create the pageview slot for node `idx`.
 * Returns: the claimed GuiPageViewSlot*, freshly pv_reset_slot() when a
 *          free pool entry was claimed; NULL when `idx` is not a live
 *          TAG_PAGEVIEW node or the pool (EGUI_MAX_PAGEVIEWS) is full.
 */
static GuiPageViewSlot *ensure_pv_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiPageViewSlot *s = find_pv_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGEVIEW) {
        return (GuiPageViewSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        if (ctx->pageviews[i].node == EGUI_NULL_IDX) {
            s = &ctx->pageviews[i];
            pv_reset_slot(s);
            s->node = idx;
            return s;
        }
    }
    return (GuiPageViewSlot *)0;
}

/*
 * Effective behavior flags of a pageview.  Falls back to
 * EGUI_PAGEVIEW_INDICATORS (dots shown) when no slot has been claimed
 * yet, so a never-touched node still draws its indicator row.
 */
static uint8_t pv_eff_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiPageViewSlot *s = find_pv_slot_c(ctx, idx);
    return s ? s->flags : EGUI_PAGEVIEW_INDICATORS;
}

/*
 * A direct child of the pageview is a "page" unless it is a modal popup
 * (TAG_MODAL) or is CSS-hidden / positioned absolutely (those are
 * overlays, not pages in the carousel).
 */
static bool pv_child_is_page(const GuiCtx *ctx, GuiIdx c)
{
    if (!egui__node_alive(ctx, c)) return false;
    const GuiNode *cn = &ctx->nodes[c];
    if (cn->tag == TAG_MODAL) return false;
    CssComputed cst;
    egui_resolve_style(ctx, cn, &cst);
    return cst.display != 1 && cst.position != POS_ABSOLUTE;
}

/*
 * Number of pages (in-page children) of the pageview.  Returns 0 for
 * dead nodes.
 */
static uint16_t pv_count_pages(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return 0u;
    uint16_t cnt = 0u;
    for (GuiIdx c = ctx->nodes[idx].first_child; c != EGUI_NULL_IDX;
         c = ctx->nodes[c].next_sibling) {
        if (pv_child_is_page(ctx, c)) cnt++;
    }
    return cnt;
}

/*
 * Pixel height reserved for the indicator-dot strip at the bottom of
 * the pageview.
 *   0        - indicators disabled, or the inner box is too short
 *              (< 24 px) to fit a strip;
 *   18 px    - desktop;
 *   14 px    - embedded.
 */
static int16_t pv_indicator_h(uint8_t flags, int16_t inner_h)
{
    if ((flags & EGUI_PAGEVIEW_INDICATORS) == 0u) return 0;
    if (inner_h < 24) return 0;
    return EGUI_DESKTOP ? 18 : 14;
}

/*
 * Per-frame step of the page transition animation.
 * `value` is the horizontal offset in pixels (0 = settled).  It is
 * clamped to the [-16000, 16000] pixel range, written to the slot's
 * drag offset, and the subtree is re-laid-out and repainted so the
 * pages glide with the eased value.
 */
static void pv_anim_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    (void)user;
    GuiPageViewSlot *s = find_pv_slot(ctx, node);
    if (!s) return;
    if (value > 16000) value = 16000;
    if (value < -16000) value = -16000;
    s->drag_offset = (int16_t)value;
    egui_layout_subtree(ctx, node);
    egui_invalidate_node(ctx, node);
}

/*
 * Move the carousel to `new_page` (0-based).
 *
 * When `anim_from` != 0 and `duration_ms` > 0, a transition animation
 * starts from the release offset `anim_from` (pixels) eased to 0 over
 * `duration_ms` with EGUI_EASE_OUT_QUAD; the drag offset is set to
 * `anim_from` so the pages start the glide where the finger let go.
 * Otherwise the page snaps instantly and any running transition
 * animation is stopped.
 *
 * The subtree is re-laid-out and repainted; the on_change callback is
 * fired (with the new page) only when the page actually changed.
 *
 * Params: new_page     - target page index;
 *         anim_from    - starting pixel offset of the animation
 *                        (0 = no animation);
 *         duration_ms  - transition duration.
 */
static void pv_commit_page(GuiCtx *ctx, GuiIdx idx, GuiPageViewSlot *s,
                           uint16_t new_page, int16_t anim_from, uint32_t duration_ms)
{
    uint16_t old_page = s->page;
    s->page = new_page;
    if (anim_from != 0 && duration_ms > 0u) {
        if (egui_anim_start(ctx, idx, EGUI_PAGEVIEW_ANIM_TAG, anim_from, 0, duration_ms,
                            EGUI_EASE_OUT_QUAD, pv_anim_step, (GuiAnimDoneFn)0)) {
            s->drag_offset = anim_from;
        } else {
            s->drag_offset = 0;
        }
    } else {
        egui_anim_stop(ctx, idx, EGUI_PAGEVIEW_ANIM_TAG);
        s->drag_offset = 0;
    }
    egui_layout_subtree(ctx, idx);
    egui_invalidate_node(ctx, idx);
    if (new_page != old_page && s->on_change) {
        s->on_change(idx, s->page, ctx->user_data);
    }
}

/*
 * Reset every pageview slot to its default state and clear the
 * in-progress drag pointer.  Called at context initialization.
 */
void egui__pageview_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        pv_reset_slot(&ctx->pageviews[i]);
    }
    ctx->pv_drag_node = EGUI_NULL_IDX;
}

/*
 * Release any pageview state claiming node `idx`: clear the
 * in-progress drag pointer (when it was this node) and reset the slot
 * that claims the node, so a destroyed pageview is never hit-tested.
 */
void egui__pageview_free(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->pv_drag_node == idx) ctx->pv_drag_node = EGUI_NULL_IDX;
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        if (ctx->pageviews[i].node == idx) {
            pv_reset_slot(&ctx->pageviews[i]);
        }
    }
}

/*
 * Measure the natural size of the pageview box (used when the node has
 * auto-sizing CSS).
 *
 * Starts from a platform default (280x160 px desktop / 180x100 px
 * embedded) and grows it to fit the largest page: each page's measured
 * w/h (plus its CSS margin on both sides) is compared against the
 * running max.  Pinned-size pages use their fixed w/h directly.
 * The height finally reserves the indicator strip via pv_indicator_h().
 *
 * Params: avail_w - available width hint for pages with auto width.
 * Returns: natural w/h written to *out_w / *out_h.
 */
void egui__pageview_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                           int16_t avail_w, int32_t *out_w, int32_t *out_h)
{
    int32_t max_w = EGUI_DESKTOP ? 280 : 180;
    int32_t max_h = EGUI_DESKTOP ? 160 : 100;
    const GuiNode *n = &ctx->nodes[idx];

    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (!pv_child_is_page(ctx, c)) continue;
        const GuiNode *cn = &ctx->nodes[c];
        CssComputed cst;
        egui_resolve_style(ctx, cn, &cst);
        int16_t cw = 0, ch = 0;
        if (cn->reserved & EGUI_SIZE_PINNED) {
            cw = cn->w;
            ch = cn->h;
        } else {
            int16_t c_known_w = (cst.w_unit == UNIT_PX) ? cst.w : avail_w;
            if (cst.w_unit != UNIT_PX || cst.h_unit != UNIT_PX) {
                egui__measure_with_width(ctx, c, c_known_w, &cw, &ch);
            }
            if (cst.w_unit == UNIT_PX) cw = cst.w;
            if (cst.h_unit == UNIT_PX) ch = cst.h;
        }
        int32_t pw = (int32_t)cw + cst.margin * 2;
        int32_t ph = (int32_t)ch + cst.margin * 2;
        if (pw > max_w) max_w = pw;
        if (ph > max_h) max_h = ph;
    }

    int32_t ind = (int32_t)pv_indicator_h(pv_eff_flags(ctx, idx), (int16_t)max_h);
    (void)st;
    *out_w = max_w;
    *out_h = max_h + ind;
}

/*
 * Rect of the "page" area inside the pageview ({x1,y1,x2,y2}
 * inclusive): the node's content box minus padding/border on every
 * side, with the bottom indicator strip removed.  The result is where
 * each page is painted; it is also the swipe gesture hit-box.
 * Returns: false when the node is not a live pageview, has zero size,
 *          or the indicator strip eats the whole inner box.
 */
bool egui__pageview_content_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out)
{
    if (!out || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGEVIEW) {
        return false;
    }
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    if (inner_w <= 0 || inner_h <= 0) return false;

    int16_t ind_h = pv_indicator_h(pv_eff_flags(ctx, idx), inner_h);
    int16_t page_h = (int16_t)(inner_h - ind_h);
    if (page_h <= 0) return false;

    out->x1 = (int16_t)(n->x + inset);
    out->y1 = (int16_t)(n->y + inset);
    out->x2 = (int16_t)(out->x1 + inner_w - 1);
    out->y2 = (int16_t)(out->y1 + page_h - 1);
    return true;
}

/*
 * Lay out every page of the carousel (called from the layout pass).
 *
 * Each page `k` (0-based, in child order) is placed at
 *     px = node.x + inset + (k - cur) * inner_w + drag_offset
 * i.e. one page-width per step away from the current page, shifted by
 * the live swipe offset so the pages follow the finger.  The x
 * position is clamped to [-16000, 16000] (pixels) before use.
 *
 * Modal children (TAG_MODAL) are hidden unless that modal is the one
 * currently open; CSS-hidden children are skipped; absolutely
 * positioned overlays are not part of the carousel and are skipped too
 * (they lay out independently).  The current page index is clamped to
 * the valid range first, so a page count that shrank under the user's
 * feet never points past the last page.
 *
 * On desktop builds the node's scroll fields are cleared so a
 * pageview never scrolls vertically.
 */
void egui__pageview_layout(GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                          int16_t inset, int16_t inner_w, int16_t inner_h)
{
    (void)st;
    GuiNode *n = &ctx->nodes[idx];
    GuiPageViewSlot *s = find_pv_slot(ctx, idx);
    uint8_t flags = s ? s->flags : EGUI_PAGEVIEW_INDICATORS;
    int16_t ind_h = pv_indicator_h(flags, inner_h);
    int16_t page_h = (int16_t)(inner_h - ind_h);
    if (page_h < 0) page_h = 0;

    uint16_t count = pv_count_pages(ctx, idx);
    uint16_t cur = 0u;
    int16_t drag_off = 0;
    if (s) {
        if (count == 0u) s->page = 0u;
        else if (s->page >= count) s->page = (uint16_t)(count - 1u);
        cur = s->page;
        drag_off = s->drag_offset;
    }

    uint16_t k = 0u;
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (ctx->nodes[c].tag == TAG_MODAL) {
            if (!(egui_modal_is_open(ctx) && ctx->modal.node == c)) egui__hide_subtree(ctx, c);
            continue;
        }
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1) {
            egui__hide_subtree(ctx, c);
            continue;
        }
        if (cst.position == POS_ABSOLUTE) continue;

        int32_t px = (int32_t)n->x + inset + ((int32_t)k - (int32_t)cur) * (int32_t)inner_w +
                     (int32_t)drag_off;
        if (px > 16000) px = 16000;
        if (px < -16000) px = -16000;
        int16_t py = (int16_t)(n->y + inset);
        egui__layout_node(ctx, c, (int16_t)px, py, inner_w, page_h);
        k++;
    }

#if EGUI_DESKTOP
    n->content_w = inner_w;
    n->content_h = inner_h;
    n->scroll_x = 0;
    n->scroll_y = 0;
#endif
}

/*
 * Resolve which pageview (if any) owns a raw hit-test point.
 *
 * Walks up from `raw_hit` (the topmost node the hit-test hit) to the
 * root.  A slider on the way always wins (sliders swallow drags).
 * When a TAG_PAGEVIEW ancestor is found, the pageview claims the
 * gesture only when it is enabled, has swiping allowed
 * (EGUI_PAGEVIEW_NO_SWIPE clear) and has more than one page;
 * otherwise the gesture is handed back to the ordinary drag pipeline.
 *
 * Returns: the claiming pageview node, or EGUI_NULL_IDX when no
 *         pageview takes the gesture.
 */
GuiIdx egui__pageview_find_ancestor(const GuiCtx *ctx, GuiIdx raw_hit)
{
    GuiIdx cur = raw_hit;
    while (cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur)) {
        const GuiNode *cn = &ctx->nodes[cur];
        if (cn->tag == TAG_SLIDER) return EGUI_NULL_IDX;
        if (cn->tag == TAG_PAGEVIEW) {
            if (cn->state & ST_DISABLED) return EGUI_NULL_IDX;
            if ((pv_eff_flags(ctx, cur) & EGUI_PAGEVIEW_NO_SWIPE) != 0u) return EGUI_NULL_IDX;
            return (pv_count_pages(ctx, cur) > 1u) ? cur : EGUI_NULL_IDX;
        }
        cur = cn->parent;
    }
    return EGUI_NULL_IDX;
}

/*
 * Begin a pageview drag: record the pointer start position (pixels),
 * zero any in-flight transition animation and drag offset, and arm
 * the slot for subsequent drag_move / drag_end callbacks.
 *
 * `swipe_locked` starts false: the gesture is not yet classified as a
 * horizontal swipe, so vertical scrolling is still possible until
 * drag_move() locks the direction.
 */
void egui__pageview_drag_begin(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    egui_anim_stop(ctx, idx, EGUI_PAGEVIEW_ANIM_TAG);
    s->drag_start_x = x;
    s->drag_start_y = y;
    s->drag_offset = 0;
    s->dragging = true;
    s->swipe_locked = false;
}

/*
 * Move a pageview drag: track the pointer (pixels) and slide the
 * pages live.
 *
 * The first move that reaches the swipe threshold locks the gesture:
 *   - adx >= 6 px (horizontal displacement of at least 6 pixels);
 *   - adx >= ady (horizontal movement dominates the vertical one).
 * Until then the function returns false so the gesture can fall through
 * to vertical scrolling.  Once locked, every move drives the drag
 * offset and the subtree is re-laid-out / repainted.
 *
 * Drag offset clamping (all in pixels):
 *   - non-looping pageview: at most page_w / 3 past either end, so the
 *     user gets a "rubber" resistance;
 *   - always: at most one full page_w either way.
 * Returns: true when the gesture is an active swipe and the pages
 *          moved (or were clamped); false when the gesture has not
 *          locked in yet.
 */
bool egui__pageview_drag_move(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiPageViewSlot *s = find_pv_slot(ctx, idx);
    if (!s || !s->dragging) return false;
    uint16_t count = pv_count_pages(ctx, idx);
    if (count <= 1u) return false;

    int32_t dx = (int32_t)x - (int32_t)s->drag_start_x;
    int32_t dy = (int32_t)y - (int32_t)s->drag_start_y;
    if (!s->swipe_locked) {
        int32_t adx = dx < 0 ? -dx : dx;
        int32_t ady = dy < 0 ? -dy : dy;
        if (adx < 6 || adx < ady) return false;
        s->swipe_locked = true;
    }

    GuiRect cr;
    int16_t page_w = egui__pageview_content_rect(ctx, idx, &cr) ? (int16_t)(cr.x2 - cr.x1 + 1) : 100;
    bool loop = (s->flags & EGUI_PAGEVIEW_LOOP) != 0u;
    if (!loop) {
        int32_t max_r = page_w / 3;
        if (s->page == 0u && dx > max_r) dx = max_r;
        if (s->page + 1u >= count && dx < -max_r) dx = -max_r;
    }
    if (dx > page_w) dx = page_w;
    if (dx < -page_w) dx = -page_w;

    if (s->drag_offset != (int16_t)dx) {
        s->drag_offset = (int16_t)dx;
        egui_layout_subtree(ctx, idx);
        egui_invalidate_node(ctx, idx);
    }
    return true;
}

/*
 * End a pageview drag: decide which page to snap to and commit it.
 *
 * When the gesture never locked in (swipe_locked false), the offset
 * simply resets to 0 and no page change happens.
 *
 * Snap threshold: one quarter of a page width (minimum 20 px).
 *   - drag left past -thresh -> next page (wraps to the first page when
 *     EGUI_PAGEVIEW_LOOP is set and the last page is showing);
 *   - drag right past +thresh -> previous page (wraps to the last page
 *     in loop mode when the first page is showing).
 *
 * The transition animation starts from the release offset.  For a
 * loop edge-to-edge wrap, the step is forced to one page width (±1)
 * instead of the full index distance, so the pages glide the shortest
 * way around the carousel.  The commit is a 140 ms EGUI_EASE_OUT_QUAD
 * animation via pv_commit_page().
 * Returns: true when the gesture was a swipe (page may or may not
 *          have changed); false otherwise.
 */
bool egui__pageview_drag_end(GuiCtx *ctx, GuiIdx idx)
{
    GuiPageViewSlot *s = find_pv_slot(ctx, idx);
    if (!s) return false;
    bool was_swipe = s->swipe_locked;
    s->dragging = false;
    s->swipe_locked = false;
    if (!was_swipe) {
        s->drag_offset = 0;
        return false;
    }

    uint16_t count = pv_count_pages(ctx, idx);
    GuiRect cr;
    int16_t page_w = egui__pageview_content_rect(ctx, idx, &cr) ? (int16_t)(cr.x2 - cr.x1 + 1) : 100;
    int16_t thresh = (int16_t)(page_w / 4);
    if (thresh < 20) thresh = 20;

    int16_t off = s->drag_offset;
    uint16_t target = s->page;
    bool loop = (s->flags & EGUI_PAGEVIEW_LOOP) != 0u;

    if (count > 1u) {
        if (off <= -thresh) {
            if (s->page + 1u < count) target = (uint16_t)(s->page + 1u);
            else if (loop) target = 0u;
        } else if (off >= thresh) {
            if (s->page > 0u) target = (uint16_t)(s->page - 1u);
            else if (loop) target = (uint16_t)(count - 1u);
        }
    }

    int32_t anim_from = off;
    if (target != s->page) {
        int32_t step = (int32_t)target - (int32_t)s->page;
        if (loop && s->page == 0u && target == count - 1u) step = -1;
        else if (loop && s->page == count - 1u && target == 0u) step = 1;
        anim_from = (int32_t)off + step * (int32_t)page_w;
    }
    if (anim_from > 16000) anim_from = 16000;
    if (anim_from < -16000) anim_from = -16000;
    pv_commit_page(ctx, idx, s, target, (int16_t)anim_from, 140u);
    return true;
}

/*
 * Click handler: when the click lands on an indicator dot, scroll to
 * that page with a 140 ms transition.  No-op when indicators are
 * disabled or the click misses every dot.
 */
void egui__pageview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiPageViewSlot *s = find_pv_slot(ctx, idx);
    if (!s || (s->flags & EGUI_PAGEVIEW_INDICATORS) == 0u) return;
    uint16_t count = pv_count_pages(ctx, idx);
    for (uint16_t p = 0u; p < count; p++) {
        GuiRect dr;
        if (egui_pageview_dot_rect(ctx, idx, p, &dr) && egui__pt_in_rect(dr, x, y)) {
            egui_pageview_scroll_to(ctx, idx, p, 140u);
            return;
        }
    }
}

/*
 * Keyboard control of the carousel (instant page changes, no
 * animation):
 *   LEFT / RIGHT - previous / next page; in EGUI_PAGEVIEW_LOOP mode
 *                  the arrows wrap around the ends;
 *   HOME / END   - jump to the first / last page.
 */
void egui__pageview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    uint16_t count = pv_count_pages(ctx, idx);
    if (!s || count == 0u) return;
    bool loop = (s->flags & EGUI_PAGEVIEW_LOOP) != 0u;

    if (key == EGUI_KEY_LEFT) {
        if (s->page > 0u) egui_pageview_set_page(ctx, idx, (uint16_t)(s->page - 1u));
        else if (loop && count > 1u) egui_pageview_set_page(ctx, idx, (uint16_t)(count - 1u));
    } else if (key == EGUI_KEY_RIGHT) {
        if (s->page + 1u < count) egui_pageview_set_page(ctx, idx, (uint16_t)(s->page + 1u));
        else if (loop && count > 1u) egui_pageview_set_page(ctx, idx, 0u);
    } else if (key == EGUI_KEY_HOME) {
        egui_pageview_set_page(ctx, idx, 0u);
    } else if (key == EGUI_KEY_END) {
        egui_pageview_set_page(ctx, idx, (uint16_t)(count - 1u));
    }
}

/*
 * Paint the pageview chrome: the background/border of the node box,
 * then the row of indicator dots in the bottom strip (when
 * EGUI_PAGEVIEW_INDICATORS is enabled).
 *
 * A focused pageview gets a 1 px blue focus ring (radius 4 when the
 * CSS radius is unset); otherwise a CSS border when set, else a light
 * gray default.  The active dot is filled blue (same as the focus
 * ring), idle dots light gray; dot radius is 4 px on desktop, 3 px on
 * embedded.  The page content itself is painted by the ordinary node
 * paint pass (egui__paint_node) - only the chrome and dots live here.
 */
void egui__pageview_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) {
        egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    }
    GuiColor bd = st->border_w ? st->border_color : pv_col(0xFFCBD5E1u, 0xBDF7);
    if (n->state & ST_FOCUSED) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb,
                               st->radius ? st->radius : 4u, 1u, pv_col(0xFF2563EBu, 0x231F));
    } else if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w, bd);
    }

    uint8_t flags = pv_eff_flags(ctx, idx);
    if ((flags & EGUI_PAGEVIEW_INDICATORS) == 0u) return;

    uint16_t count = pv_count_pages(ctx, idx);
    if (count == 0u) return;
    const GuiPageViewSlot *s = find_pv_slot_c(ctx, idx);
    uint16_t active = (s && s->page < count) ? s->page : 0u;
    GuiColor dot_act = pv_col(0xFF2563EBu, 0x231F);
    GuiColor dot_idle = pv_col(0xFF94A3B8u, 0x9537);
    int16_t r_dot = EGUI_DESKTOP ? 4 : 3;

    for (uint16_t p = 0u; p < count; p++) {
        GuiRect dr;
        if (!egui_pageview_dot_rect(ctx, idx, p, &dr)) continue;
        int16_t cx = (int16_t)((dr.x1 + dr.x2) / 2);
        int16_t cy = (int16_t)((dr.y1 + dr.y2) / 2);
        egui_draw_circle(buf, stride, tile, clip, cx, cy, r_dot,
                         (p == active) ? dot_act : dot_idle, true);
    }
}

/* ----- public API ----- */

/*
 * Set the behavior flags (EGUI_PAGEVIEW_INDICATORS 0x01,
 * EGUI_PAGEVIEW_LOOP 0x02, EGUI_PAGEVIEW_NO_SWIPE 0x04) of a pageview.
 *
 * The flag change can affect the indicator strip height, so the node is
 * re-relayed and repainted.  No-op (returns false) when no slot could
 * be claimed for the node.
 */
bool egui_pageview_configure(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return false;
    s->flags = flags;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Jump instantly to page `page` (0-based, clamped to [0, count-1]).
 * No transition animation; the on_change callback fires when the page
 * changed.
 */
void egui_pageview_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    uint16_t count = pv_count_pages(ctx, idx);
    if (count == 0u) page = 0u;
    else if (page >= count) page = (uint16_t)(count - 1u);
    pv_commit_page(ctx, idx, s, page, 0, 0u);
}

/*
 * Animated scroll to page `page` (0-based, clamped to [0, count-1])
 * over `duration_ms` with EGUI_EASE_OUT_QUAD.
 *
 * The pages glide from the opposite side: the animation starts at
 * offset (page - cur) * page_width, so a forward scroll slides the
 * carousel left.  duration_ms == 0 (or scrolling to the current page)
 * falls back to an instant set.
 */
void egui_pageview_scroll_to(GuiCtx *ctx, GuiIdx idx, uint16_t page, uint32_t duration_ms)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    uint16_t count = pv_count_pages(ctx, idx);
    if (count == 0u) page = 0u;
    else if (page >= count) page = (uint16_t)(count - 1u);
    if (duration_ms == 0u || page == s->page) {
        pv_commit_page(ctx, idx, s, page, 0, 0u);
        return;
    }
    GuiRect cr;
    int16_t page_w = egui__pageview_content_rect(ctx, idx, &cr) ? (int16_t)(cr.x2 - cr.x1 + 1) : 100;
    int32_t anim_from = ((int32_t)page - (int32_t)s->page) * (int32_t)page_w;
    if (anim_from > 16000) anim_from = 16000;
    if (anim_from < -16000) anim_from = -16000;
    pv_commit_page(ctx, idx, s, page, (int16_t)anim_from, duration_ms);
}

/*
 * Currently displayed page index (0-based); 0 when the node has no
 * claimed slot yet.
 */
uint16_t egui_pageview_get_page(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiPageViewSlot *s = find_pv_slot_c(ctx, idx);
    return s ? s->page : 0u;
}

/*
 * Number of pages (in-page children) of the pageview; 0 for dead
 * nodes.
 */
uint16_t egui_pageview_get_count(const GuiCtx *ctx, GuiIdx idx)
{
    return pv_count_pages(ctx, idx);
}

/*
 * Set the behavior flags without the claim-and-report contract of
 * egui_pageview_configure(): silently no-ops when the node has no
 * slot.  Relays and repaints the node.
 */
void egui_pageview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

/*
 * Current effective behavior flags (see pv_eff_flags for the fallback
 * to EGUI_PAGEVIEW_INDICATORS when no slot is claimed).
 */
uint8_t egui_pageview_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    return pv_eff_flags(ctx, idx);
}

/*
 * Register the on_change callback, fired (with node + new page +
 * ctx->user_data) whenever the displayed page changes, whether by
 * swipe, keyboard, dot click or API call.  Pass NULL to clear.
 */
void egui_pageview_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, uint16_t page, void *user))
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    s->on_change = on_change;
}

/*
 * Hit rect ({x1,y1,x2,y2} inclusive) of the indicator dot of page
 * `page` (0-based) - the generous click target, not the drawn 4/3 px
 * dot.
 *
 * Layout math: the dots are centered in the node width.  Each dot
 * reserves `pitch` px (16 desktop / 12 embedded); the row starts at
 * x0 = node.x + inset + (inner_w - count * pitch) / 2 and the dot
 * center is x0 + page * pitch + pitch / 2.  Vertically the dots sit in
 * the middle of the indicator strip (cy = node.y + h - inset -
 * ind_h / 2).  The returned square has radius `hit_r` (6 desktop /
 * 5 embedded) around the center.
 *
 * Returns: false when the node is not a live pageview, indicators are
 *          disabled, the node is hidden or zero-sized, the index is out
 *          of range, or the strip height is 0; otherwise writes
 *          *out_rect and returns true.
 */
bool egui_pageview_dot_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t page, GuiRect *out_rect)
{
    if (!out_rect || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_PAGEVIEW) {
        return false;
    }
    if ((pv_eff_flags(ctx, idx) & EGUI_PAGEVIEW_INDICATORS) == 0u) return false;
    uint16_t count = pv_count_pages(ctx, idx);
    if (page >= count || count == 0u) return false;

    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    int16_t ind_h = pv_indicator_h(pv_eff_flags(ctx, idx), inner_h);
    if (ind_h <= 0 || inner_w <= 0) return false;

    int16_t pitch = EGUI_DESKTOP ? 16 : 12;
    int16_t hit_r = EGUI_DESKTOP ? 6 : 5;
    int32_t total_w = (int32_t)count * (int32_t)pitch;
    int32_t x0 = (int32_t)n->x + inset + ((int32_t)inner_w - total_w) / 2;
    int32_t cx = x0 + (int32_t)page * (int32_t)pitch + (int32_t)pitch / 2;
    int32_t cy = (int32_t)n->y + n->h - inset - ind_h / 2;

    out_rect->x1 = (int16_t)(cx - hit_r);
    out_rect->y1 = (int16_t)(cy - hit_r);
    out_rect->x2 = (int16_t)(cx + hit_r);
    out_rect->y2 = (int16_t)(cy + hit_r);
    return true;
}
