/*
 * egui_nav_widgets.c - Segmented, Chip, Breadcrumb and Pagination widgets.
 */
#include "egui_internal.h"

#include <stddef.h>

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

static int16_t nav_str_w(const GuiCtx *ctx, const char *s, uint8_t font_size)
{
    int16_t w = 0, h = 0;
    if (!s || !s[0]) return 0;
    egui_measure_text(ctx, s, font_size, &w, &h);
    return w;
}

/* ============================================================ Segmented */

static void seg_reset(GuiSegmentedSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->options = (const char *const *)0;
    s->count = 0u;
    s->selected = 0u;
    s->hover_idx = -1;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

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

uint16_t egui_segmented_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiSegmentedSlot *s = find_seg_c(ctx, idx);
    return s ? s->selected : 0u;
}

void egui_segmented_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                  void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    GuiSegmentedSlot *s = ensure_seg(ctx, idx);
    if (s) s->on_change = on_change;
}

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
    int16_t sx1 = (int16_t)(ix1 + ((int32_t)item_idx * iw) / s->count);
    int16_t sx2 = (int16_t)(ix1 + (((int32_t)item_idx + 1) * iw) / s->count - 1);
    if (sx2 < sx1) sx2 = sx1;
    if (out_rect) *out_rect = (GuiRect) { sx1, iy1, sx2, iy2 };
    return true;
}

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

void egui__segmented_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiSegmentedSlot *s = find_seg(ctx, idx);
    if (s && s->hover_idx != -1) {
        s->hover_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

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

static void chip_reset(GuiChipSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->flags = 0u;
    s->hover_close = 0u;
    s->on_close = (void (*)(GuiIdx, void *))0;
}

static GuiChipSlot *find_chip(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return (GuiChipSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) {
        if (ctx->chips[i].node == idx) return &ctx->chips[i];
    }
    return (GuiChipSlot *)0;
}

static const GuiChipSlot *find_chip_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return (const GuiChipSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) {
        if (ctx->chips[i].node == idx) return &ctx->chips[i];
    }
    return (const GuiChipSlot *)0;
}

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

void egui_chip_set_checked(GuiCtx *ctx, GuiIdx idx, bool checked)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return;
    egui_set_state(ctx, idx, ST_CHECKED, checked);
}

bool egui_chip_is_checked(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHIP) return false;
    return (ctx->nodes[idx].state & ST_CHECKED) != 0u;
}

void egui_chip_set_on_close(GuiCtx *ctx, GuiIdx idx, void (*on_close)(GuiIdx node, void *user))
{
    GuiChipSlot *s = ensure_chip(ctx, idx);
    if (s) s->on_close = on_close;
}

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

void egui__chip_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiChipSlot *s = find_chip(ctx, idx);
    if (s && s->hover_close != 0u) {
        s->hover_close = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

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

static void bc_reset(GuiBreadcrumbSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->items = (const char *const *)0;
    s->count = 0u;
    s->hover_idx = -1;
    s->separator = "/";
    s->on_select = (void (*)(GuiIdx, uint16_t, void *))0;
}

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

void egui_breadcrumb_set_separator(GuiCtx *ctx, GuiIdx idx, const char *separator)
{
    GuiBreadcrumbSlot *s = ensure_bc(ctx, idx);
    if (!s) return;
    s->separator = (separator && separator[0]) ? separator : "/";
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

void egui_breadcrumb_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_select)(GuiIdx node, uint16_t index, void *user))
{
    GuiBreadcrumbSlot *s = ensure_bc(ctx, idx);
    if (s) s->on_select = on_select;
}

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

void egui__breadcrumb_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiBreadcrumbSlot *s = find_bc(ctx, idx);
    if (s && s->hover_idx != -1) {
        s->hover_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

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

static void pg_reset(GuiPaginationSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->total_pages = 1u;
    s->current_page = 1u;
    s->hover_slot = -1;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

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

uint16_t egui_pagination_get_page(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiPaginationSlot *s = find_pg_c(ctx, idx);
    return s ? s->current_page : 1u;
}

void egui_pagination_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_change)(GuiIdx node, uint16_t page, void *user))
{
    GuiPaginationSlot *s = ensure_pg(ctx, idx);
    if (s) s->on_change = on_change;
}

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

void egui__pagination_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiPaginationSlot *s = find_pg(ctx, idx);
    if (s && s->hover_slot != -1) {
        s->hover_slot = -1;
        egui_invalidate_node(ctx, idx);
    }
}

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

void egui__nav_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_SEGMENTEDS; i++) seg_reset(&ctx->segmenteds[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_CHIPS; i++) chip_reset(&ctx->chips[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_BREADCRUMBS; i++) bc_reset(&ctx->breadcrumbs[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_PAGINATIONS; i++) pg_reset(&ctx->paginations[i]);
}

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
