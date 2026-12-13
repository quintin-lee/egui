/*
 * egui_accordion.c - collapsible section container (TAG_ACCORDION).
 */
#include "egui_internal.h"

static GuiAccordionSlot *find_acc_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ACCORDION) {
        return (GuiAccordionSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ACCORDIONS; i++) {
        if (ctx->accordions[i].node == idx) return &ctx->accordions[i];
    }
    return (GuiAccordionSlot *)0;
}

static const GuiAccordionSlot *find_acc_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ACCORDION) {
        return (const GuiAccordionSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ACCORDIONS; i++) {
        if (ctx->accordions[i].node == idx) return &ctx->accordions[i];
    }
    return (const GuiAccordionSlot *)0;
}

static GuiAccordionSlot *ensure_acc_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (as) return as;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ACCORDION) {
        return (GuiAccordionSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ACCORDIONS; i++) {
        if (ctx->accordions[i].node == EGUI_NULL_IDX) {
            as = &ctx->accordions[i];
            as->node = idx;
            as->titles = (const char *const *)0;
            as->panels = (const GuiIdx *)0;
            as->count = 0u;
            as->open_mask = 0u;
            as->flags = 0u;
            as->header_height = 0;
            as->active_idx = -1;
            as->hover_idx = -1;
            for (uint16_t k = 0u; k < EGUI_ACCORDION_MAX_SECTIONS; k++) {
                as->header_off_y[k] = 0;
            }
            as->on_toggle = (void (*)(GuiIdx, uint16_t, bool, void *))0;
            return as;
        }
    }
    return (GuiAccordionSlot *)0;
}

static int16_t acc_header_height(const GuiCtx *ctx, const GuiAccordionSlot *as, uint8_t font_size)
{
    if (as && as->header_height > 0) return as->header_height;
    int16_t lh = egui_font_line_height(ctx, font_size);
    int16_t hh = (int16_t)(lh + 12);
    int16_t min_hh = EGUI_DESKTOP ? 28 : 22;
    return (hh < min_hh) ? min_hh : hh;
}

static void acc_sync_panels(GuiCtx *ctx, const GuiAccordionSlot *as)
{
    if (!as || !as->panels) return;
    for (uint16_t i = 0u; i < as->count; i++) {
        GuiIdx p = as->panels[i];
        if (p != EGUI_NULL_IDX && egui__node_alive(ctx, p)) {
            egui_set_visible(ctx, p, (as->open_mask & (uint16_t)(1u << i)) != 0u);
        }
    }
}

void egui__accordion_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_ACCORDIONS; i++) {
        ctx->accordions[i].node = EGUI_NULL_IDX;
        ctx->accordions[i].titles = (const char *const *)0;
        ctx->accordions[i].panels = (const GuiIdx *)0;
        ctx->accordions[i].count = 0u;
        ctx->accordions[i].open_mask = 0u;
        ctx->accordions[i].flags = 0u;
        ctx->accordions[i].header_height = 0;
        ctx->accordions[i].active_idx = -1;
        ctx->accordions[i].hover_idx = -1;
        for (uint16_t k = 0u; k < EGUI_ACCORDION_MAX_SECTIONS; k++) {
            ctx->accordions[i].header_off_y[k] = 0;
        }
        ctx->accordions[i].on_toggle = (void (*)(GuiIdx, uint16_t, bool, void *))0;
    }
}

void egui__accordion_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_ACCORDIONS; i++) {
        if (ctx->accordions[i].node == idx) {
            ctx->accordions[i].node = EGUI_NULL_IDX;
            ctx->accordions[i].titles = (const char *const *)0;
            ctx->accordions[i].panels = (const GuiIdx *)0;
            ctx->accordions[i].count = 0u;
            ctx->accordions[i].open_mask = 0u;
            ctx->accordions[i].flags = 0u;
            ctx->accordions[i].header_height = 0;
            ctx->accordions[i].active_idx = -1;
            ctx->accordions[i].hover_idx = -1;
            ctx->accordions[i].on_toggle = (void (*)(GuiIdx, uint16_t, bool, void *))0;
        }
    }
}

void egui__accordion_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                             int16_t avail_w, int32_t *out_w, int32_t *out_h)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    int32_t max_w = EGUI_DESKTOP ? 180 : 120;
    int32_t total_h = 0;
    if (!as || as->count == 0u) {
        if (out_w) *out_w = max_w;
        if (out_h) *out_h = EGUI_DESKTOP ? 56 : 44;
        return;
    }
    int16_t hh = acc_header_height(ctx, as, st->font_size);
    for (uint16_t i = 0u; i < as->count; i++) {
        if (as->titles && as->titles[i]) {
            int16_t tw = 0, th = 0;
            egui_measure_text(ctx, as->titles[i], st->font_size, &tw, &th);
            if ((int32_t)tw + 32 > max_w) max_w = (int32_t)tw + 32;
        }
        total_h += hh;
        if ((as->open_mask & (uint16_t)(1u << i)) != 0u && as->panels) {
            GuiIdx p = as->panels[i];
            if (p != EGUI_NULL_IDX && egui__node_alive(ctx, p) && ctx->nodes[p].parent == idx) {
                CssComputed pst;
                egui_resolve_style(ctx, &ctx->nodes[p], &pst);
                if (pst.display != 1 && pst.position != POS_ABSOLUTE) {
                    int16_t pw = 0, ph = 0;
                    if (ctx->nodes[p].reserved & EGUI_SIZE_PINNED) {
                        pw = ctx->nodes[p].w;
                        ph = ctx->nodes[p].h;
                    } else {
                        egui__measure_with_width(ctx, p, avail_w, &pw, &ph);
                        if (pst.w_unit == UNIT_PX) pw = pst.w;
                        if (pst.h_unit == UNIT_PX) ph = pst.h;
                    }
                    if ((int32_t)pw > max_w) max_w = (int32_t)pw;
                    total_h += (int32_t)ph;
                }
            }
        }
        if ((uint16_t)(i + 1u) < as->count) total_h += (int32_t)st->gap;
    }
    if (out_w) *out_w = max_w;
    if (out_h) *out_h = total_h;
}

void egui__accordion_layout(GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                            int16_t inset, int16_t inner_w, int16_t inner_h)
{
    GuiNode *n = &ctx->nodes[idx];
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    int16_t ix = (int16_t)(n->x + inset);
    int16_t iy = (int16_t)(n->y + inset);
    int32_t cur_off = 0;
    int32_t max_w = inner_w;

    if (as && as->count > 0u) {
        int16_t hh = acc_header_height(ctx, as, st->font_size);
        for (uint16_t i = 0u; i < as->count; i++) {
            as->header_off_y[i] = (int16_t)(cur_off > 32767 ? 32767 : cur_off);
            cur_off += hh;
            GuiIdx p = (as->panels) ? as->panels[i] : EGUI_NULL_IDX;
            bool expanded = ((as->open_mask & (uint16_t)(1u << i)) != 0u);
            if (p != EGUI_NULL_IDX && egui__node_alive(ctx, p) && ctx->nodes[p].parent == idx) {
                CssComputed pst;
                egui_resolve_style(ctx, &ctx->nodes[p], &pst);
                if (expanded && pst.display != 1 && pst.position != POS_ABSOLUTE) {
                    int16_t pw = inner_w;
                    int16_t ph = 0;
                    if (ctx->nodes[p].reserved & EGUI_SIZE_PINNED) {
                        ph = ctx->nodes[p].h;
                        if (ctx->nodes[p].w > 0) pw = ctx->nodes[p].w;
                    } else {
                        int16_t mw = 0, mh = 0;
                        if (pst.w_unit == UNIT_PX) pw = pst.w;
                        else if (pst.w_unit == UNIT_PCT) {
                            pw = (int16_t)((int32_t)inner_w * pst.w / 100);
                        }
                        if (pw < 0) pw = 0;
                        if (pst.h_unit == UNIT_PX) {
                            ph = pst.h;
                        } else if (pst.h_unit == UNIT_PCT) {
                            ph = (int16_t)((int32_t)inner_h * pst.h / 100);
                        } else {
                            egui__measure_with_width(ctx, p, pw, &mw, &mh);
                            ph = mh;
                        }
                    }
                    if (ph < 0) ph = 0;
                    if (pw > max_w) max_w = pw;
                    egui__layout_node(ctx, p, ix, (int16_t)(iy + cur_off), pw, ph);
                    cur_off += ph;
                } else if (pst.position != POS_ABSOLUTE) {
                    egui__hide_subtree(ctx, p);
                }
            }
            if ((uint16_t)(i + 1u) < as->count) cur_off += (int32_t)st->gap;
        }
    }

    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (ctx->nodes[c].tag == TAG_MODAL) {
            if (!(egui_modal_is_open(ctx) && ctx->modal.node == c)) egui__hide_subtree(ctx, c);
            continue;
        }
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.position == POS_ABSOLUTE) continue;
        bool is_active_panel = false;
        if (as && as->panels) {
            for (uint16_t i = 0u; i < as->count; i++) {
                if (as->panels[i] == c && (as->open_mask & (uint16_t)(1u << i)) != 0u &&
                    cst.display != 1) {
                    is_active_panel = true;
                    break;
                }
            }
        }
        if (!is_active_panel) egui__hide_subtree(ctx, c);
    }

#if EGUI_DESKTOP
    n->content_w = (int16_t)(max_w > 32767 ? 32767 : max_w);
    n->content_h = (int16_t)(cur_off > 32767 ? 32767 : cur_off);
    n->scroll_x = 0;
    n->scroll_y = 0;
#else
    (void)max_w;
#endif
}

int16_t egui__accordion_hit_header(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    if (!as || as->count == 0u) return -1;
    for (uint16_t i = 0u; i < as->count; i++) {
        GuiRect hr;
        if (egui_accordion_header_rect(ctx, idx, i, &hr) && egui__pt_in_rect(hr, x, y)) {
            return (int16_t)i;
        }
    }
    return -1;
}

void egui__accordion_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (!as) return;
    int16_t hi = egui__accordion_hit_header(ctx, idx, x, y);
    if (as->hover_idx != hi) {
        as->hover_idx = hi;
        egui_invalidate_node(ctx, idx);
    }
}

void egui__accordion_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (as && as->hover_idx != -1) as->hover_idx = -1;
}

bool egui__accordion_is_header_hovered(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    return as && as->hover_idx >= 0;
}

void egui__accordion_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (!as) return;
    int16_t hi = egui__accordion_hit_header(ctx, idx, x, y);
    if (hi >= 0) {
        as->active_idx = hi;
        egui_accordion_toggle(ctx, idx, (uint16_t)hi);
    }
}

void egui__accordion_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (!as || as->count == 0u) return;
    if (as->active_idx < 0 || (uint16_t)as->active_idx >= as->count) as->active_idx = 0;

    if (key == EGUI_KEY_UP) {
        if (as->active_idx > 0) {
            as->active_idx--;
            egui_invalidate_node(ctx, idx);
        }
    } else if (key == EGUI_KEY_DOWN) {
        if ((uint16_t)(as->active_idx + 1) < as->count) {
            as->active_idx++;
            egui_invalidate_node(ctx, idx);
        }
    } else if (key == EGUI_KEY_HOME) {
        if (as->active_idx != 0) {
            as->active_idx = 0;
            egui_invalidate_node(ctx, idx);
        }
    } else if (key == EGUI_KEY_END) {
        int16_t last = (int16_t)(as->count - 1u);
        if (as->active_idx != last) {
            as->active_idx = last;
            egui_invalidate_node(ctx, idx);
        }
    } else if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        egui_accordion_toggle(ctx, idx, (uint16_t)as->active_idx);
    }
}

void egui__accordion_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip,
                           const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w,
                               st->border_color);
    }

    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    if (!as || as->count == 0u) return;

    bool focused = (n->state & ST_FOCUSED) != 0u;
    bool disabled = (n->state & ST_DISABLED) != 0u;
    GuiColor bg_idle = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF1F5F9u : 0xEF7Du);
    GuiColor bg_open = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFAu);
    GuiColor bg_hover = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFDBEAFEu : 0xBDFEu);
    GuiColor line_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    GuiColor chev_c = disabled
                          ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x9CD3u)
                          : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF334155u : 0x31A6u);
    GuiColor fg = (st->text_color != EGUI_COLOR_WHITE)
                      ? st->text_color
                      : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : 0x0841u);
    GuiColor focus_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);

    for (uint16_t i = 0u; i < as->count; i++) {
        GuiRect hr;
        if (!egui_accordion_header_rect(ctx, idx, i, &hr)) continue;
        GuiRect hclip;
        if (!egui__rect_intersect(hr, *clip, &hclip)) continue;

        bool expanded = ((as->open_mask & (uint16_t)(1u << i)) != 0u);
        bool hovered = !disabled && (as->hover_idx == (int16_t)i);
        GuiColor hbg = hovered ? bg_hover : (expanded ? bg_open : bg_idle);
        egui_draw_rect(buf, stride, tile, &hclip, hr, hbg);

        GuiRect sep = { hr.x1, hr.y2, hr.x2, hr.y2 };
        egui_draw_rect(buf, stride, tile, &hclip, sep, line_c);

        if (focused && as->active_idx == (int16_t)i) {
            GuiRect fr = hr;
            if (fr.x2 - fr.x1 >= 4 && fr.y2 - fr.y1 >= 4) {
                egui_draw_rrect_border(buf, stride, tile, &hclip, fr, 2, 2, focus_c);
            }
        }

        int16_t cx = (int16_t)(hr.x1 + 12);
        int16_t cy = (int16_t)((hr.y1 + hr.y2) / 2);
        if (expanded) {
            egui_draw_line(buf, stride, tile, &hclip,
                           (int16_t)(cx - 4), (int16_t)(cy - 2), cx, (int16_t)(cy + 2), 1u, chev_c);
            egui_draw_line(buf, stride, tile, &hclip,
                           cx, (int16_t)(cy + 2), (int16_t)(cx + 4), (int16_t)(cy - 2), 1u, chev_c);
        } else {
            egui_draw_line(buf, stride, tile, &hclip,
                           (int16_t)(cx - 2), (int16_t)(cy - 4), (int16_t)(cx + 2), cy, 1u, chev_c);
            egui_draw_line(buf, stride, tile, &hclip,
                           (int16_t)(cx + 2), cy, (int16_t)(cx - 2), (int16_t)(cy + 4), 1u, chev_c);
        }

        if (as->titles && as->titles[i]) {
            GuiRect tr = { (int16_t)(hr.x1 + 24), hr.y1,
                           (int16_t)(hr.x2 - 6), (int16_t)(hr.y2 - 1) };
            if (tr.x1 <= tr.x2 && tr.y1 <= tr.y2) {
                egui_paint_str_in_rect(ctx, buf, stride, tile, &hclip, tr, as->titles[i],
                                       st->font_size, fg, TEXT_ALIGN_LEFT);
            }
        }
    }
}

bool egui_accordion_set_sections(GuiCtx *ctx, GuiIdx idx, const char *const *titles,
                                 const GuiIdx *panels, uint16_t count)
{
    GuiAccordionSlot *as = ensure_acc_slot(ctx, idx);
    if (!as) return false;
    if (count > EGUI_ACCORDION_MAX_SECTIONS) count = EGUI_ACCORDION_MAX_SECTIONS;
    as->titles = titles;
    as->panels = panels;
    as->count = count;
    as->open_mask = (count > 0u) ? 1u : 0u;
    as->active_idx = (count > 0u) ? 0 : -1;
    as->hover_idx = -1;
    acc_sync_panels(ctx, as);
    ctx->relayout = true;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) egui_layout_subtree(ctx, idx);
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_accordion_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiAccordionSlot *as = ensure_acc_slot(ctx, idx);
    if (!as) return;
    as->flags = flags;
    if (!(flags & EGUI_ACCORDION_MULTI) && as->open_mask != 0u) {
        uint16_t keep = 0u;
        for (uint16_t i = 0u; i < as->count; i++) {
            if (as->open_mask & (uint16_t)(1u << i)) {
                keep = (uint16_t)(1u << i);
                break;
            }
        }
        if (keep != as->open_mask) {
            as->open_mask = keep;
            acc_sync_panels(ctx, as);
            ctx->relayout = true;
            if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) egui_layout_subtree(ctx, idx);
        }
    }
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_accordion_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    return as ? as->flags : 0u;
}

void egui_accordion_set_expanded(GuiCtx *ctx, GuiIdx idx, uint16_t index, bool expanded)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (!as || index >= as->count) return;
    uint16_t bit = (uint16_t)(1u << index);
    bool was = ((as->open_mask & bit) != 0u);
    if (was == expanded && ((as->flags & EGUI_ACCORDION_MULTI) || !expanded || as->open_mask == bit)) {
        return;
    }
    if (expanded) {
        if (as->flags & EGUI_ACCORDION_MULTI) as->open_mask = (uint16_t)(as->open_mask | bit);
        else as->open_mask = bit;
    } else {
        as->open_mask = (uint16_t)(as->open_mask & (uint16_t)~bit);
    }
    acc_sync_panels(ctx, as);
    ctx->relayout = true;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) egui_layout_subtree(ctx, idx);
    egui_invalidate_node(ctx, idx);
    if (was != expanded && as->on_toggle) {
        as->on_toggle(idx, index, expanded, ctx->user_data);
    }
}

bool egui_accordion_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    if (!as || index >= as->count) return false;
    return (as->open_mask & (uint16_t)(1u << index)) != 0u;
}

void egui_accordion_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    bool cur = egui_accordion_is_expanded(ctx, idx, index);
    egui_accordion_set_expanded(ctx, idx, index, !cur);
}

void egui_accordion_set_header_height(GuiCtx *ctx, GuiIdx idx, int16_t height)
{
    GuiAccordionSlot *as = ensure_acc_slot(ctx, idx);
    if (!as) return;
    if (height < 0) height = 0;
    as->header_height = height;
    ctx->relayout = true;
    if (ctx->nodes[idx].w > 0 && ctx->nodes[idx].h > 0) egui_layout_subtree(ctx, idx);
    egui_invalidate_node(ctx, idx);
}

void egui_accordion_set_on_toggle(GuiCtx *ctx, GuiIdx idx,
                                  void (*on_toggle)(GuiIdx node, uint16_t index,
                                                    bool expanded, void *user))
{
    GuiAccordionSlot *as = ensure_acc_slot(ctx, idx);
    if (!as) return;
    as->on_toggle = on_toggle;
}

bool egui_accordion_header_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t index, GuiRect *out_rect)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    if (!as || index >= as->count) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t iw = (int16_t)(n->w - inset * 2);
    int16_t ih = (int16_t)(n->h - inset * 2);
    if (iw <= 0 || ih <= 0) return false;

    int16_t hh = acc_header_height(ctx, as, st.font_size);
    int16_t hx1 = (int16_t)(n->x + inset);
    int16_t hy1 = (int16_t)(n->y + inset + as->header_off_y[index]);
    int16_t hx2 = (int16_t)(hx1 + iw - 1);
    int16_t hy2 = (int16_t)(hy1 + hh - 1);
    int16_t max_y2 = (int16_t)(n->y + n->h - 1 - inset);
    if (hy1 > max_y2) return false;
    if (hy2 > max_y2) hy2 = max_y2;
    if (out_rect) *out_rect = (GuiRect){ hx1, hy1, hx2, hy2 };
    return true;
}
