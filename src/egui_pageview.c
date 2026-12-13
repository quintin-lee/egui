/*
 * egui_pageview.c - swipeable multi-page / carousel container (TAG_PAGEVIEW).
 */
#include "egui_internal.h"

#define EGUI_PAGEVIEW_ANIM_TAG 0x3301u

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

static uint8_t pv_eff_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiPageViewSlot *s = find_pv_slot_c(ctx, idx);
    return s ? s->flags : EGUI_PAGEVIEW_INDICATORS;
}

static bool pv_child_is_page(const GuiCtx *ctx, GuiIdx c)
{
    if (!egui__node_alive(ctx, c)) return false;
    const GuiNode *cn = &ctx->nodes[c];
    if (cn->tag == TAG_MODAL) return false;
    CssComputed cst;
    egui_resolve_style(ctx, cn, &cst);
    return cst.display != 1 && cst.position != POS_ABSOLUTE;
}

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

static int16_t pv_indicator_h(uint8_t flags, int16_t inner_h)
{
    if ((flags & EGUI_PAGEVIEW_INDICATORS) == 0u) return 0;
    if (inner_h < 24) return 0;
    return EGUI_DESKTOP ? 18 : 14;
}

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

void egui__pageview_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        pv_reset_slot(&ctx->pageviews[i]);
    }
    ctx->pv_drag_node = EGUI_NULL_IDX;
}

void egui__pageview_free(GuiCtx *ctx, GuiIdx idx)
{
    if (ctx->pv_drag_node == idx) ctx->pv_drag_node = EGUI_NULL_IDX;
    for (uint16_t i = 0u; i < EGUI_MAX_PAGEVIEWS; i++) {
        if (ctx->pageviews[i].node == idx) {
            pv_reset_slot(&ctx->pageviews[i]);
        }
    }
}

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

bool egui_pageview_configure(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return false;
    s->flags = flags;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_pageview_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    uint16_t count = pv_count_pages(ctx, idx);
    if (count == 0u) page = 0u;
    else if (page >= count) page = (uint16_t)(count - 1u);
    pv_commit_page(ctx, idx, s, page, 0, 0u);
}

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

uint16_t egui_pageview_get_page(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiPageViewSlot *s = find_pv_slot_c(ctx, idx);
    return s ? s->page : 0u;
}

uint16_t egui_pageview_get_count(const GuiCtx *ctx, GuiIdx idx)
{
    return pv_count_pages(ctx, idx);
}

void egui_pageview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_pageview_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    return pv_eff_flags(ctx, idx);
}

void egui_pageview_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, uint16_t page, void *user))
{
    GuiPageViewSlot *s = ensure_pv_slot(ctx, idx);
    if (!s) return;
    s->on_change = on_change;
}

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
