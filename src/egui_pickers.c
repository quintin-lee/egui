/*
 * egui_pickers.c - pure-integer calendar datepicker (TAG_DATEPICKER)
 *                  and HSV/RGB/swatch colorpicker (TAG_COLORPICKER).
 */
#include "egui_internal.h"

static GuiColor pk_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

/* ================================================================ DatePicker */

static bool dp_is_leap(int16_t y)
{
    int32_t yy = (int32_t)y;
    return (yy % 4 == 0) && ((yy % 100 != 0) || (yy % 400 == 0));
}

static uint8_t dp_days_in_month(int16_t y, uint8_t m)
{
    static const uint8_t k_dim[12] = {
        31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u
    };
    if (m < 1u || m > 12u) return 30u;
    uint8_t d = k_dim[m - 1u];
    if (m == 2u && dp_is_leap(y)) d++;
    return d;
}

static uint8_t dp_weekday(int16_t y, uint8_t m, uint8_t d)
{
    static const uint8_t k_t[12] = {
        0u, 3u, 2u, 5u, 0u, 3u, 5u, 1u, 4u, 6u, 2u, 4u
    };
    int32_t yy = (int32_t)y;
    if (m < 3u) yy -= 1;
    uint8_t mi = (m >= 1u && m <= 12u) ? (uint8_t)(m - 1u) : 0u;
    int32_t w = (yy + yy / 4 - yy / 100 + yy / 400 + (int32_t)k_t[mi] + (int32_t)d) % 7;
    if (w < 0) w += 7;
    return (uint8_t)w;
}

static int32_t dp_pack(int16_t y, uint8_t m, uint8_t d)
{
    return (int32_t)y * 512 + (int32_t)m * 32 + (int32_t)d;
}

static void dp_normalize(int16_t *y, uint8_t *m, uint8_t *d)
{
    if (*y < 1900) *y = 1900;
    if (*y > 2200) *y = 2200;
    if (*m < 1u) *m = 1u;
    if (*m > 12u) *m = 12u;
    uint8_t dim = dp_days_in_month(*y, *m);
    if (*d < 1u) *d = 1u;
    if (*d > dim) *d = dim;
}

static bool dp_in_bounds(const GuiDatePickerSlot *s, int16_t y, uint8_t m, uint8_t d)
{
    int32_t cur = dp_pack(y, m, d);
    int32_t lo = dp_pack(s->min_year, s->min_month, s->min_day);
    int32_t hi = dp_pack(s->max_year, s->max_month, s->max_day);
    return cur >= lo && cur <= hi;
}

static void dp_clamp(const GuiDatePickerSlot *s, int16_t *y, uint8_t *m, uint8_t *d)
{
    dp_normalize(y, m, d);
    int32_t cur = dp_pack(*y, *m, *d);
    int32_t lo = dp_pack(s->min_year, s->min_month, s->min_day);
    int32_t hi = dp_pack(s->max_year, s->max_month, s->max_day);
    if (cur < lo) {
        *y = s->min_year;
        *m = s->min_month;
        *d = s->min_day;
    } else if (cur > hi) {
        *y = s->max_year;
        *m = s->max_month;
        *d = s->max_day;
    }
}

static void dp_step_days(int16_t *y, uint8_t *m, uint8_t *d, int32_t delta)
{
    int16_t cy = *y;
    uint8_t cm = *m;
    uint8_t cd = *d;
    while (delta > 0) {
        uint8_t dim = dp_days_in_month(cy, cm);
        int32_t rem = (int32_t)dim - (int32_t)cd;
        if (delta <= rem) {
            cd = (uint8_t)((int32_t)cd + delta);
            delta = 0;
        } else {
            delta -= (rem + 1);
            cd = 1u;
            if (cm == 12u) {
                cm = 1u;
                cy++;
            } else {
                cm++;
            }
        }
    }
    while (delta < 0) {
        int32_t back = -delta;
        if (back < (int32_t)cd) {
            cd = (uint8_t)((int32_t)cd - back);
            delta = 0;
        } else {
            delta += (int32_t)cd;
            if (cm == 1u) {
                cm = 12u;
                cy--;
            } else {
                cm--;
            }
            cd = dp_days_in_month(cy, cm);
        }
    }
    *y = cy;
    *m = cm;
    *d = cd;
}

static void dp_reset_slot(GuiDatePickerSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->year = 2025;
    s->month = 1u;
    s->day = 1u;
    s->view_year = 2025;
    s->view_month = 1u;
    s->min_year = 1970;
    s->min_month = 1u;
    s->min_day = 1u;
    s->max_year = 2099;
    s->max_month = 12u;
    s->max_day = 31u;
    s->hover_part = -1;
    s->on_change = (void (*)(GuiIdx, int16_t, uint8_t, uint8_t, void *))0;
}

static GuiDatePickerSlot *find_dp_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DATEPICKER) {
        return (GuiDatePickerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++) {
        if (ctx->datepickers[i].node == idx) return &ctx->datepickers[i];
    }
    return (GuiDatePickerSlot *)0;
}

static const GuiDatePickerSlot *find_dp_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DATEPICKER) {
        return (const GuiDatePickerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++) {
        if (ctx->datepickers[i].node == idx) return &ctx->datepickers[i];
    }
    return (const GuiDatePickerSlot *)0;
}

static GuiDatePickerSlot *ensure_dp_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiDatePickerSlot *s = find_dp_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DATEPICKER) {
        return (GuiDatePickerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++) {
        if (ctx->datepickers[i].node == EGUI_NULL_IDX) {
            dp_reset_slot(&ctx->datepickers[i]);
            ctx->datepickers[i].node = idx;
            return &ctx->datepickers[i];
        }
    }
    return (GuiDatePickerSlot *)0;
}

static bool dp_layout_geom(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_prev, GuiRect *out_next,
                           GuiRect *out_title, GuiRect *out_wk, GuiRect *out_grid)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_DATEPICKER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 3) inset = 3;

    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
    if (ix2 - ix1 < 70 || iy2 - iy1 < 80) return false;

    int16_t hdr_h = EGUI_DESKTOP ? 26 : 20;
    int16_t nav_w = EGUI_DESKTOP ? 26 : 20;
    int16_t wk_h = EGUI_DESKTOP ? 18 : 14;

    if (out_prev) *out_prev = (GuiRect) { ix1, iy1, (int16_t)(ix1 + nav_w - 1), (int16_t)(iy1 + hdr_h - 1) };
    if (out_next) *out_next = (GuiRect) { (int16_t)(ix2 - nav_w + 1), iy1, ix2, (int16_t)(iy1 + hdr_h - 1) };
    if (out_title) {
        *out_title = (GuiRect) { (int16_t)(ix1 + nav_w + 2), iy1,
                                 (int16_t)(ix2 - nav_w - 2), (int16_t)(iy1 + hdr_h - 1) };
    }
    int16_t wy1 = (int16_t)(iy1 + hdr_h + 2);
    if (out_wk) *out_wk = (GuiRect) { ix1, wy1, ix2, (int16_t)(wy1 + wk_h - 1) };
    int16_t gy1 = (int16_t)(wy1 + wk_h + 1);
    if (gy1 >= iy2) return false;
    if (out_grid) *out_grid = (GuiRect) { ix1, gy1, ix2, iy2 };
    return true;
}

static GuiRect dp_cell_rect(GuiRect grid, uint8_t row, uint8_t col)
{
    int32_t gw = (int32_t)grid.x2 - (int32_t)grid.x1 + 1;
    int32_t gh = (int32_t)grid.y2 - (int32_t)grid.y1 + 1;
    int16_t x1 = (int16_t)(grid.x1 + ((int32_t)col * gw) / 7);
    int16_t x2 = (int16_t)(grid.x1 + (((int32_t)col + 1) * gw) / 7 - 1);
    int16_t y1 = (int16_t)(grid.y1 + ((int32_t)row * gh) / 6);
    int16_t y2 = (int16_t)(grid.y1 + (((int32_t)row + 1) * gh) / 6 - 1);
    if (x2 < x1) x2 = x1;
    if (y2 < y1) y2 = y1;
    return (GuiRect) { x1, y1, x2, y2 };
}

static void dp_fmt_ym(int16_t year, uint8_t month, char *buf)
{
    int32_t y = year;
    if (y < 0) y = 0;
    buf[0] = (char)('0' + (y / 1000) % 10);
    buf[1] = (char)('0' + (y / 100) % 10);
    buf[2] = (char)('0' + (y / 10) % 10);
    buf[3] = (char)('0' + (y % 10));
    buf[4] = '-';
    buf[5] = (char)('0' + (month / 10u) % 10u);
    buf[6] = (char)('0' + (month % 10u));
    buf[7] = '\0';
}

static void dp_fmt_day(uint8_t day, char *buf)
{
    if (day >= 10u) {
        buf[0] = (char)('0' + (day / 10u));
        buf[1] = (char)('0' + (day % 10u));
        buf[2] = '\0';
    } else {
        buf[0] = (char)('0' + day);
        buf[1] = '\0';
    }
}

static void dp_step_view_month(GuiDatePickerSlot *s, int32_t delta)
{
    int32_t ym = (int32_t)s->view_year * 12 + (int32_t)(s->view_month - 1u) + delta;
    int32_t lo_ym = (int32_t)s->min_year * 12 + (int32_t)(s->min_month - 1u);
    int32_t hi_ym = (int32_t)s->max_year * 12 + (int32_t)(s->max_month - 1u);
    if (ym < lo_ym) ym = lo_ym;
    if (ym > hi_ym) ym = hi_ym;
    s->view_year = (int16_t)(ym / 12);
    s->view_month = (uint8_t)(ym % 12 + 1);
}

bool egui_datepicker_nav_rect(const GuiCtx *ctx, GuiIdx idx, bool next, GuiRect *out_rect)
{
    GuiRect prev_r, next_r;
    if (!dp_layout_geom(ctx, idx, &prev_r, &next_r, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0)) {
        return false;
    }
    if (out_rect) *out_rect = next ? next_r : prev_r;
    return true;
}

bool egui_datepicker_day_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t day, GuiRect *out_rect)
{
    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    int16_t vy = s ? s->view_year : 2025;
    uint8_t vm = s ? s->view_month : 1u;
    uint8_t dim = dp_days_in_month(vy, vm);
    if (day < 1u || day > dim) return false;

    GuiRect grid;
    if (!dp_layout_geom(ctx, idx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, &grid)) {
        return false;
    }
    uint8_t first_wd = dp_weekday(vy, vm, 1u);
    uint8_t cell = (uint8_t)(first_wd + day - 1u);
    if (cell >= 42u) return false;
    if (out_rect) *out_rect = dp_cell_rect(grid, (uint8_t)(cell / 7u), (uint8_t)(cell % 7u));
    return true;
}

void egui__datepicker_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDatePickerSlot *s = find_dp_slot(ctx, idx);
    if (!s) return;
    GuiRect prev_r, next_r, grid;
    int8_t nh = -1;
    if (dp_layout_geom(ctx, idx, &prev_r, &next_r, (GuiRect *)0, (GuiRect *)0, &grid)) {
        if (egui__pt_in_rect(prev_r, x, y)) nh = 100;
        else if (egui__pt_in_rect(next_r, x, y)) nh = 101;
        else if (egui__pt_in_rect(grid, x, y)) {
            uint8_t first_wd = dp_weekday(s->view_year, s->view_month, 1u);
            uint8_t dim = dp_days_in_month(s->view_year, s->view_month);
            for (uint8_t d = 1u; d <= dim; d++) {
                uint8_t cell = (uint8_t)(first_wd + d - 1u);
                GuiRect cr = dp_cell_rect(grid, (uint8_t)(cell / 7u), (uint8_t)(cell % 7u));
                if (egui__pt_in_rect(cr, x, y)) {
                    if (dp_in_bounds(s, s->view_year, s->view_month, d)) nh = (int8_t)cell;
                    break;
                }
            }
        }
    }
    if (s->hover_part != nh) {
        s->hover_part = nh;
        egui_invalidate_node(ctx, idx);
    }
}

void egui__datepicker_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiDatePickerSlot *s = find_dp_slot(ctx, idx);
    if (s && s->hover_part != -1) {
        s->hover_part = -1;
        egui_invalidate_node(ctx, idx);
    }
}

void egui__datepicker_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return;
    GuiRect prev_r, next_r, grid;
    if (!dp_layout_geom(ctx, idx, &prev_r, &next_r, (GuiRect *)0, (GuiRect *)0, &grid)) return;
    if (egui__pt_in_rect(prev_r, x, y)) {
        dp_step_view_month(s, -1);
        egui_invalidate_node(ctx, idx);
        return;
    }
    if (egui__pt_in_rect(next_r, x, y)) {
        dp_step_view_month(s, 1);
        egui_invalidate_node(ctx, idx);
        return;
    }
    if (egui__pt_in_rect(grid, x, y)) {
        uint8_t first_wd = dp_weekday(s->view_year, s->view_month, 1u);
        uint8_t dim = dp_days_in_month(s->view_year, s->view_month);
        for (uint8_t d = 1u; d <= dim; d++) {
            uint8_t cell = (uint8_t)(first_wd + d - 1u);
            GuiRect cr = dp_cell_rect(grid, (uint8_t)(cell / 7u), (uint8_t)(cell % 7u));
            if (egui__pt_in_rect(cr, x, y)) {
                if (!dp_in_bounds(s, s->view_year, s->view_month, d)) return;
                bool changed = (s->year != s->view_year || s->month != s->view_month || s->day != d);
                s->year = s->view_year;
                s->month = s->view_month;
                s->day = d;
                egui_invalidate_node(ctx, idx);
                if (changed && s->on_change) {
                    s->on_change(idx, s->year, s->month, s->day, ctx->user_data);
                }
                return;
            }
        }
    }
}

void egui__datepicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return;
    int16_t ny = s->year;
    uint8_t nm = s->month;
    uint8_t nd = s->day;

    if (key == EGUI_KEY_LEFT) dp_step_days(&ny, &nm, &nd, -1);
    else if (key == EGUI_KEY_RIGHT) dp_step_days(&ny, &nm, &nd, 1);
    else if (key == EGUI_KEY_UP) dp_step_days(&ny, &nm, &nd, -7);
    else if (key == EGUI_KEY_DOWN) dp_step_days(&ny, &nm, &nd, 7);
    else if (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN) {
        int32_t ym = (int32_t)ny * 12 + (int32_t)(nm - 1u) + ((key == EGUI_KEY_PAGE_DOWN) ? 1 : -1);
        ny = (int16_t)(ym / 12);
        nm = (uint8_t)(ym % 12 + 1);
        uint8_t dim = dp_days_in_month(ny, nm);
        if (nd > dim) nd = dim;
    } else {
        return;
    }

    dp_clamp(s, &ny, &nm, &nd);
    bool changed = (ny != s->year || nm != s->month || nd != s->day);
    s->year = ny;
    s->month = nm;
    s->day = nd;
    s->view_year = ny;
    s->view_month = nm;
    egui_invalidate_node(ctx, idx);
    if (changed && s->on_change) s->on_change(idx, s->year, s->month, s->day, ctx->user_data);
}

void egui__datepicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip,
                            const GuiNode *n, const CssComputed *st)
{
    static const char *const k_wk[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    GuiColor bg = st->has_bg ? st->bg_color : pk_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor bd = st->border_w ? st->border_color : pk_col(0xFFCBD5E1u, 0xBDF7u);
    if (n->state & ST_FOCUSED) bd = pk_col(0xFF2563EBu, 0x231Fu);

    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad,
                           st->border_w ? st->border_w : 1u, bd);

    GuiRect prev_r, next_r, title_r, wk_r, grid_r;
    if (!dp_layout_geom(ctx, idx, &prev_r, &next_r, &title_r, &wk_r, &grid_r)) return;

    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    int16_t vy = s ? s->view_year : 2025;
    uint8_t vm = s ? s->view_month : 1u;

    GuiColor fg = (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : pk_col(0xFF0F172Au, 0x0841u);
    GuiColor muted = pk_col(0xFF94A3B8u, 0x94B2u);
    GuiColor accent = pk_col(0xFF2563EBu, 0x231Fu);
    GuiColor nav_bg = pk_col(0xFFF1F5F9u, 0xEF7Du);
    GuiColor hi_bg = pk_col(0xFFE0EAFFu, 0xD6BFu);

    egui_draw_rrect(buf, stride, tile, clip, prev_r, 4u,
                    (s && s->hover_part == 100) ? hi_bg : nav_bg);
    egui_draw_rrect(buf, stride, tile, clip, next_r, 4u,
                    (s && s->hover_part == 101) ? hi_bg : nav_bg);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, prev_r, "<",
                           st->font_size, fg, TEXT_ALIGN_CENTER);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, next_r, ">",
                           st->font_size, fg, TEXT_ALIGN_CENTER);

    char ym_buf[8];
    dp_fmt_ym(vy, vm, ym_buf);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, title_r, ym_buf,
                           st->font_size, fg, TEXT_ALIGN_CENTER);

    int32_t wkw = (int32_t)wk_r.x2 - (int32_t)wk_r.x1 + 1;
    for (uint8_t c = 0u; c < 7u; c++) {
        GuiRect wr = { (int16_t)(wk_r.x1 + ((int32_t)c * wkw) / 7), wk_r.y1,
                       (int16_t)(wk_r.x1 + (((int32_t)c + 1) * wkw) / 7 - 1), wk_r.y2 };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, wr, k_wk[c],
                               st->font_size, muted, TEXT_ALIGN_CENTER);
    }

    uint8_t first_wd = dp_weekday(vy, vm, 1u);
    uint8_t dim = dp_days_in_month(vy, vm);
    for (uint8_t d = 1u; d <= dim; d++) {
        uint8_t cell = (uint8_t)(first_wd + d - 1u);
        GuiRect cr = dp_cell_rect(grid_r, (uint8_t)(cell / 7u), (uint8_t)(cell % 7u));
        GuiRect cclip;
        if (!egui__rect_intersect(cr, *clip, &cclip)) continue;
        bool in_b = s ? dp_in_bounds(s, vy, vm, d) : true;
        bool is_sel = s && (s->year == vy && s->month == vm && s->day == d);
        if (is_sel) {
            egui_draw_rrect(buf, stride, tile, &cclip, cr, 4u, accent);
        } else if (s && s->hover_part == (int8_t)cell && in_b) {
            egui_draw_rrect(buf, stride, tile, &cclip, cr, 4u, hi_bg);
        }
        char dbuf[4];
        dp_fmt_day(d, dbuf);
        GuiColor dc = is_sel ? EGUI_COLOR_WHITE : (in_b ? fg : muted);
        egui_paint_str_in_rect(ctx, buf, stride, tile, &cclip, cr, dbuf,
                               st->font_size, dc, TEXT_ALIGN_CENTER);
    }
}

bool egui_datepicker_configure(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month, uint8_t day)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return false;
    dp_clamp(s, &year, &month, &day);
    s->year = year;
    s->month = month;
    s->day = day;
    s->view_year = year;
    s->view_month = month;
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_datepicker_set_date(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month, uint8_t day)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return;
    dp_clamp(s, &year, &month, &day);
    s->year = year;
    s->month = month;
    s->day = day;
    s->view_year = year;
    s->view_month = month;
    egui_invalidate_node(ctx, idx);
}

bool egui_datepicker_get_date(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year,
                              uint8_t *out_month, uint8_t *out_day)
{
    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    if (!s) return false;
    if (out_year) *out_year = s->year;
    if (out_month) *out_month = s->month;
    if (out_day) *out_day = s->day;
    return true;
}

void egui_datepicker_set_view(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return;
    uint8_t d = 1u;
    dp_normalize(&year, &month, &d);
    s->view_year = year;
    s->view_month = month;
    egui_invalidate_node(ctx, idx);
}

bool egui_datepicker_get_view(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year,
                              uint8_t *out_month)
{
    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    if (!s) return false;
    if (out_year) *out_year = s->view_year;
    if (out_month) *out_month = s->view_month;
    return true;
}

void egui_datepicker_set_bounds(GuiCtx *ctx, GuiIdx idx, int16_t min_year, uint8_t min_month,
                                uint8_t min_day, int16_t max_year, uint8_t max_month,
                                uint8_t max_day)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return;
    dp_normalize(&min_year, &min_month, &min_day);
    dp_normalize(&max_year, &max_month, &max_day);
    if (dp_pack(max_year, max_month, max_day) < dp_pack(min_year, min_month, min_day)) {
        max_year = min_year;
        max_month = min_month;
        max_day = min_day;
    }
    s->min_year = min_year;
    s->min_month = min_month;
    s->min_day = min_day;
    s->max_year = max_year;
    s->max_month = max_month;
    s->max_day = max_day;
    dp_clamp(s, &s->year, &s->month, &s->day);
    egui_invalidate_node(ctx, idx);
}

void egui_datepicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_change)(GuiIdx node, int16_t year,
                                                     uint8_t month, uint8_t day, void *user))
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (s) s->on_change = on_change;
}

/* =============================================================== ColorPicker */

static void cp_hsv_to_rgb8(uint16_t hue, uint8_t sat, uint8_t val,
                           uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    uint16_t h = (uint16_t)(hue % 360u);
    if (sat == 0u) {
        *out_r = val;
        *out_g = val;
        *out_b = val;
        return;
    }
    uint32_t region = h / 60u;
    uint32_t rem = h - region * 60u;
    uint32_t f = (rem * 255u + 30u) / 60u;
    uint32_t p = ((uint32_t)val * (255u - sat) + 127u) / 255u;
    uint32_t q = ((uint32_t)val * (255u - ((uint32_t)sat * f + 127u) / 255u) + 127u) / 255u;
    uint32_t t = ((uint32_t)val * (255u - ((uint32_t)sat * (255u - f) + 127u) / 255u) + 127u) / 255u;
    uint32_t r = val, g = val, b = val;
    switch (region) {
    case 0u: r = val; g = t;   b = p;   break;
    case 1u: r = q;   g = val; b = p;   break;
    case 2u: r = p;   g = val; b = t;   break;
    case 3u: r = p;   g = q;   b = val; break;
    case 4u: r = t;   g = p;   b = val; break;
    default: r = val; g = p;   b = q;   break;
    }
    *out_r = (uint8_t)r;
    *out_g = (uint8_t)g;
    *out_b = (uint8_t)b;
}

static void cp_rgb8_to_hsv(uint8_t r, uint8_t g, uint8_t b,
                           uint16_t *out_h, uint8_t *out_s, uint8_t *out_v)
{
    uint8_t maxc = (r > g) ? (r > b ? r : b) : (g > b ? g : b);
    uint8_t minc = (r < g) ? (r < b ? r : b) : (g < b ? g : b);
    uint8_t delta = (uint8_t)(maxc - minc);
    *out_v = maxc;
    if (maxc == 0u || delta == 0u) {
        *out_s = 0u;
        *out_h = 0u;
        return;
    }
    *out_s = (uint8_t)(((uint32_t)delta * 255u + maxc / 2u) / maxc);
    int32_t hd = 0;
    if (maxc == r) hd = (60 * ((int32_t)g - (int32_t)b)) / (int32_t)delta;
    else if (maxc == g) hd = 120 + (60 * ((int32_t)b - (int32_t)r)) / (int32_t)delta;
    else hd = 240 + (60 * ((int32_t)r - (int32_t)g)) / (int32_t)delta;
    if (hd < 0) hd += 360;
    *out_h = (uint16_t)(hd % 360);
}

static GuiColor cp_pack_rgb8(uint8_t r, uint8_t g, uint8_t b)
{
#if EGUI_COLOR_DEPTH == 32
    return (GuiColor)(0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b);
#else
    return (GuiColor)((((uint32_t)r >> 3) << 11) | (((uint32_t)g >> 2) << 5) | ((uint32_t)b >> 3));
#endif
}

static void cp_unpack_rgb8(GuiColor c, uint8_t *r, uint8_t *g, uint8_t *b)
{
#if EGUI_COLOR_DEPTH == 32
    *r = (uint8_t)((c >> 16) & 0xFFu);
    *g = (uint8_t)((c >> 8) & 0xFFu);
    *b = (uint8_t)(c & 0xFFu);
#else
    uint32_t r5 = (c >> 11) & 0x1Fu;
    uint32_t g6 = (c >> 5) & 0x3Fu;
    uint32_t b5 = c & 0x1Fu;
    *r = (uint8_t)((r5 * 255u + 15u) / 31u);
    *g = (uint8_t)((g6 * 255u + 31u) / 63u);
    *b = (uint8_t)((b5 * 255u + 15u) / 31u);
#endif
}

static const GuiColor *cp_default_swatches(uint8_t *out_count)
{
#if EGUI_COLOR_DEPTH == 32
    static const GuiColor k_def[8] = {
        0xFFEF4444u, 0xFFF97316u, 0xFFEAB308u, 0xFF22C55Eu,
        0xFF06B6D4u, 0xFF2563EBu, 0xFF9333EAu, 0xFF0F172Au
    };
#else
    static const GuiColor k_def[8] = {
        0xEA28u, 0xFB82u, 0xED81u, 0x262Bu,
        0x05BAu, 0x231Fu, 0x919Du, 0x0841u
    };
#endif
    *out_count = 8u;
    return k_def;
}

static void cp_reset_slot(GuiColorPickerSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->hue = 220u;
    s->sat = 220u;
    s->val = 235u;
    s->flags = (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    s->drag_part = 0u;
    s->swatches = (const GuiColor *)0;
    s->swatch_count = 0u;
    s->on_change = (void (*)(GuiIdx, GuiColor, void *))0;
}

static GuiColorPickerSlot *find_cp_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) {
        return (GuiColorPickerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++) {
        if (ctx->colorpickers[i].node == idx) return &ctx->colorpickers[i];
    }
    return (GuiColorPickerSlot *)0;
}

static const GuiColorPickerSlot *find_cp_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) {
        return (const GuiColorPickerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++) {
        if (ctx->colorpickers[i].node == idx) return &ctx->colorpickers[i];
    }
    return (const GuiColorPickerSlot *)0;
}

static GuiColorPickerSlot *ensure_cp_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiColorPickerSlot *s = find_cp_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) {
        return (GuiColorPickerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++) {
        if (ctx->colorpickers[i].node == EGUI_NULL_IDX) {
            cp_reset_slot(&ctx->colorpickers[i]);
            ctx->colorpickers[i].node = idx;
            return &ctx->colorpickers[i];
        }
    }
    return (GuiColorPickerSlot *)0;
}

static GuiColor cp_slot_color(const GuiColorPickerSlot *s)
{
    uint8_t r = 0u, g = 0u, b = 0u;
    cp_hsv_to_rgb8(s ? s->hue : 220u, s ? s->sat : 220u, s ? s->val : 235u, &r, &g, &b);
    return cp_pack_rgb8(r, g, b);
}

static bool cp_swatch_strip_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_strip, uint8_t *out_cnt)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    uint8_t flags = s ? s->flags : (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    if ((flags & EGUI_COLORPICKER_SHOW_SWATCHES) == 0u) return false;
    uint8_t cnt = 0u;
    if (s && s->swatches && s->swatch_count > 0u) cnt = s->swatch_count;
    else cp_default_swatches(&cnt);
    if (cnt == 0u) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 4) inset = 4;
    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t iy2 = (int16_t)(n->y + n->h - 1 - inset);
    int16_t sw_h = EGUI_DESKTOP ? 18 : 14;
    int16_t sy1 = (int16_t)(iy2 - sw_h + 1);
    if (ix2 <= ix1 + 10 || sy1 <= n->y + inset + 20) return false;
    if (out_strip) *out_strip = (GuiRect) { ix1, sy1, ix2, iy2 };
    if (out_cnt) *out_cnt = cnt;
    return true;
}

bool egui_colorpicker_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sv,
                            GuiRect *out_hue, GuiRect *out_preview)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_COLORPICKER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    uint8_t flags = s ? s->flags : (uint8_t)(EGUI_COLORPICKER_SHOW_SWATCHES | EGUI_COLORPICKER_SHOW_PREVIEW);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 4) inset = 4;

    int16_t ix1 = (int16_t)(n->x + inset);
    int16_t iy1 = (int16_t)(n->y + inset);
    int16_t ix2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t bottom = (int16_t)(n->y + n->h - 1 - inset);

    GuiRect sw_strip;
    if (cp_swatch_strip_rect(ctx, idx, &sw_strip, (uint8_t *)0)) {
        bottom = (int16_t)(sw_strip.y1 - 5);
    }

    GuiRect prev_r = { 0, 0, -1, -1 };
    if ((flags & EGUI_COLORPICKER_SHOW_PREVIEW) != 0u) {
        int16_t ph = EGUI_DESKTOP ? 20 : 16;
        if (bottom - ph > iy1 + 24) {
            prev_r = (GuiRect) { ix1, (int16_t)(bottom - ph + 1), ix2, bottom };
            bottom = (int16_t)(prev_r.y1 - 5);
        }
    }

    int16_t hh = EGUI_DESKTOP ? 14 : 12;
    if (bottom - hh <= iy1 + 16 || ix2 - ix1 < 32) return false;
    GuiRect hue_r = { ix1, (int16_t)(bottom - hh + 1), ix2, bottom };
    GuiRect sv_r = { ix1, iy1, ix2, (int16_t)(hue_r.y1 - 5) };
    if (sv_r.y2 <= sv_r.y1 + 8) return false;

    if (out_sv) *out_sv = sv_r;
    if (out_hue) *out_hue = hue_r;
    if (out_preview) *out_preview = prev_r;
    return true;
}

bool egui_colorpicker_swatch_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t swatch_idx,
                                  GuiRect *out_rect)
{
    GuiRect strip;
    uint8_t cnt = 0u;
    if (!cp_swatch_strip_rect(ctx, idx, &strip, &cnt) || swatch_idx >= cnt) return false;
    int32_t w = (int32_t)strip.x2 - (int32_t)strip.x1 + 1;
    int32_t x1 = strip.x1 + ((int32_t)swatch_idx * w) / (int32_t)cnt;
    int32_t x2 = strip.x1 + (((int32_t)swatch_idx + 1) * w) / (int32_t)cnt - 2;
    if (x2 < x1) x2 = x1;
    if (out_rect) *out_rect = (GuiRect) { (int16_t)x1, strip.y1, (int16_t)x2, strip.y2 };
    return true;
}

static void cp_update_sv(GuiCtx *ctx, GuiIdx idx, GuiColorPickerSlot *s, GuiRect sv,
                         int16_t x, int16_t y)
{
    int32_t sw = (int32_t)sv.x2 - (int32_t)sv.x1;
    int32_t sh = (int32_t)sv.y2 - (int32_t)sv.y1;
    if (sw <= 0 || sh <= 0) return;
    int32_t rx = x - sv.x1;
    int32_t ry = y - sv.y1;
    if (rx < 0) rx = 0;
    if (rx > sw) rx = sw;
    if (ry < 0) ry = 0;
    if (ry > sh) ry = sh;
    uint8_t nsat = (uint8_t)((rx * 255 + sw / 2) / sw);
    uint8_t nval = (uint8_t)(((sh - ry) * 255 + sh / 2) / sh);
    if (nsat != s->sat || nval != s->val) {
        s->sat = nsat;
        s->val = nval;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
    }
}

static void cp_update_hue(GuiCtx *ctx, GuiIdx idx, GuiColorPickerSlot *s, GuiRect hue_r, int16_t x)
{
    int32_t hw = (int32_t)hue_r.x2 - (int32_t)hue_r.x1;
    if (hw <= 0) return;
    int32_t rx = x - hue_r.x1;
    if (rx < 0) rx = 0;
    if (rx > hw) rx = hw;
    uint16_t nh = (uint16_t)((rx * 359 + hw / 2) / hw);
    if (nh != s->hue) {
        s->hue = nh;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
    }
}

void egui__colorpicker_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    GuiRect sv, hue_r;
    if (egui_colorpicker_rects(ctx, idx, &sv, &hue_r, (GuiRect *)0)) {
        if (egui__pt_in_rect(sv, x, y)) {
            s->drag_part = 1u;
            cp_update_sv(ctx, idx, s, sv, x, y);
            return;
        }
        if (egui__pt_in_rect(hue_r, x, y)) {
            s->drag_part = 2u;
            cp_update_hue(ctx, idx, s, hue_r, x);
            return;
        }
    }

    uint8_t def_cnt = 0u;
    const GuiColor *sws = (s->swatches && s->swatch_count > 0u)
                              ? s->swatches
                              : cp_default_swatches(&def_cnt);
    uint8_t cnt = (s->swatches && s->swatch_count > 0u) ? s->swatch_count : def_cnt;
    for (uint8_t i = 0u; i < cnt; i++) {
        GuiRect sr;
        if (egui_colorpicker_swatch_rect(ctx, idx, i, &sr) && egui__pt_in_rect(sr, x, y)) {
            s->drag_part = 0u;
            uint8_t r = 0u, g = 0u, b = 0u;
            cp_unpack_rgb8(sws[i], &r, &g, &b);
            cp_rgb8_to_hsv(r, g, b, &s->hue, &s->sat, &s->val);
            egui_invalidate_node(ctx, idx);
            if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
            return;
        }
    }
}

void egui__colorpicker_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiColorPickerSlot *s = find_cp_slot(ctx, idx);
    if (!s || s->drag_part == 0u) return;
    GuiRect sv, hue_r;
    if (!egui_colorpicker_rects(ctx, idx, &sv, &hue_r, (GuiRect *)0)) return;
    if (s->drag_part == 1u) cp_update_sv(ctx, idx, s, sv, x, y);
    else if (s->drag_part == 2u) cp_update_hue(ctx, idx, s, hue_r, x);
}

void egui__colorpicker_touch_up(GuiCtx *ctx, GuiIdx idx)
{
    GuiColorPickerSlot *s = find_cp_slot(ctx, idx);
    if (s) s->drag_part = 0u;
}

void egui__colorpicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    uint16_t nh = s->hue;
    int32_t nsat = s->sat;
    int32_t nval = s->val;

    if (key == EGUI_KEY_LEFT) nh = (uint16_t)((nh + 360u - 15u) % 360u);
    else if (key == EGUI_KEY_RIGHT) nh = (uint16_t)((nh + 15u) % 360u);
    else if (key == EGUI_KEY_UP) nval += 16;
    else if (key == EGUI_KEY_DOWN) nval -= 16;
    else if (key == EGUI_KEY_PAGE_UP) nsat += 16;
    else if (key == EGUI_KEY_PAGE_DOWN) nsat -= 16;
    else return;

    if (nsat < 0) nsat = 0;
    if (nsat > 255) nsat = 255;
    if (nval < 0) nval = 0;
    if (nval > 255) nval = 255;
    if (nh != s->hue || (uint8_t)nsat != s->sat || (uint8_t)nval != s->val) {
        s->hue = nh;
        s->sat = (uint8_t)nsat;
        s->val = (uint8_t)nval;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, cp_slot_color(s), ctx->user_data);
    }
}

static void cp_fmt_hex(uint8_t r, uint8_t g, uint8_t b, char *buf)
{
    static const char k_hex[] = "0123456789ABCDEF";
    buf[0] = '#';
    buf[1] = k_hex[(r >> 4) & 0x0Fu];
    buf[2] = k_hex[r & 0x0Fu];
    buf[3] = k_hex[(g >> 4) & 0x0Fu];
    buf[4] = k_hex[g & 0x0Fu];
    buf[5] = k_hex[(b >> 4) & 0x0Fu];
    buf[6] = k_hex[b & 0x0Fu];
    buf[7] = '\0';
}

void egui__colorpicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             const GuiNode *n, const CssComputed *st)
{
    GuiColor bg = st->has_bg ? st->bg_color : pk_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor bd = st->border_w ? st->border_color : pk_col(0xFFCBD5E1u, 0xBDF7u);
    if (n->state & ST_FOCUSED) bd = pk_col(0xFF2563EBu, 0x231Fu);

    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad,
                           st->border_w ? st->border_w : 1u, bd);

    GuiRect sv, hue_r, prev_r;
    if (!egui_colorpicker_rects(ctx, idx, &sv, &hue_r, &prev_r)) return;
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    uint16_t hue = s ? s->hue : 220u;
    uint8_t sat = s ? s->sat : 220u;
    uint8_t val = s ? s->val : 235u;

    /* SV gradient square clipped directly to intersection with tile clip */
    GuiRect sv_clip;
    if (egui__rect_intersect(sv, *clip, &sv_clip)) {
        int32_t sw = (int32_t)sv.x2 - (int32_t)sv.x1;
        int32_t sh = (int32_t)sv.y2 - (int32_t)sv.y1;
        if (sw > 0 && sh > 0) {
            int16_t start_y = (int16_t)(sv.y1 + (((sv_clip.y1 - sv.y1) / 2) * 2));
            int16_t start_x = (int16_t)(sv.x1 + (((sv_clip.x1 - sv.x1) / 2) * 2));
            for (int16_t y = start_y; y <= sv_clip.y2; y = (int16_t)(y + 2)) {
                int32_t ry = y - sv.y1;
                if (ry > sh) ry = sh;
                uint8_t cv = (uint8_t)(((sh - ry) * 255 + sh / 2) / sh);
                for (int16_t x = start_x; x <= sv_clip.x2; x = (int16_t)(x + 2)) {
                    int32_t rx = x - sv.x1;
                    if (rx > sw) rx = sw;
                    uint8_t cs = (uint8_t)((rx * 255 + sw / 2) / sw);
                    uint8_t r = 0u, g = 0u, b = 0u;
                    cp_hsv_to_rgb8(hue, cs, cv, &r, &g, &b);
                    int16_t x2 = (x + 1 <= sv.x2) ? (int16_t)(x + 1) : sv.x2;
                    int16_t y2 = (y + 1 <= sv.y2) ? (int16_t)(y + 1) : sv.y2;
                    GuiRect cell = { x, y, x2, y2 };
                    egui_draw_rect(buf, stride, tile, &sv_clip, cell, cp_pack_rgb8(r, g, b));
                }
            }
            int16_t kx = (int16_t)(sv.x1 + ((int32_t)sat * sw + 127) / 255);
            int16_t ky = (int16_t)(sv.y1 + ((int32_t)(255u - val) * sh + 127) / 255);
            egui_draw_circle(buf, stride, tile, &sv_clip, kx, ky, 4, EGUI_COLOR_BLACK, false);
            egui_draw_circle(buf, stride, tile, &sv_clip, kx, ky, 3, EGUI_COLOR_WHITE, false);
        }
    }

    /* Rainbow hue strip */
    GuiRect hue_clip;
    if (egui__rect_intersect(hue_r, *clip, &hue_clip)) {
        int32_t hw = (int32_t)hue_r.x2 - (int32_t)hue_r.x1;
        if (hw > 0) {
            int16_t sx = (int16_t)(hue_r.x1 + (((hue_clip.x1 - hue_r.x1) / 2) * 2));
            for (int16_t x = sx; x <= hue_clip.x2; x = (int16_t)(x + 2)) {
                uint16_t h = (uint16_t)(((x - hue_r.x1) * 359 + hw / 2) / hw);
                uint8_t r = 0u, g = 0u, b = 0u;
                cp_hsv_to_rgb8(h, 255u, 255u, &r, &g, &b);
                int16_t x2 = (x + 1 <= hue_r.x2) ? (int16_t)(x + 1) : hue_r.x2;
                GuiRect strip = { x, hue_r.y1, x2, hue_r.y2 };
                egui_draw_rect(buf, stride, tile, &hue_clip, strip, cp_pack_rgb8(r, g, b));
            }
            int16_t hx = (int16_t)(hue_r.x1 + ((int32_t)hue * hw + 179) / 359);
            GuiRect mark = { (int16_t)(hx - 1), hue_r.y1, (int16_t)(hx + 1), hue_r.y2 };
            egui_draw_rect(buf, stride, tile, &hue_clip, mark, EGUI_COLOR_WHITE);
        }
    }

    /* Preview & #RRGGBB text */
    uint8_t pr = 0u, pg = 0u, pb = 0u;
    cp_hsv_to_rgb8(hue, sat, val, &pr, &pg, &pb);
    GuiColor sel_c = cp_pack_rgb8(pr, pg, pb);
    if (prev_r.x2 >= prev_r.x1) {
        int16_t sw_w = (int16_t)(prev_r.y2 - prev_r.y1 + 1);
        GuiRect pbox = { prev_r.x1, prev_r.y1, (int16_t)(prev_r.x1 + sw_w + 8), prev_r.y2 };
        egui_draw_rrect(buf, stride, tile, clip, pbox, 4u, sel_c);
        egui_draw_rrect_border(buf, stride, tile, clip, pbox, 4u, 1u, bd);
        char hex[8];
        cp_fmt_hex(pr, pg, pb, hex);
        GuiRect hbox = { (int16_t)(pbox.x2 + 6), prev_r.y1, prev_r.x2, prev_r.y2 };
        GuiColor fg = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : pk_col(0xFF0F172Au, 0x0841u);
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, hbox, hex,
                               st->font_size, fg, TEXT_ALIGN_LEFT);
    }

    /* Preset swatches */
    uint8_t def_cnt = 0u;
    const GuiColor *sws = (s && s->swatches && s->swatch_count > 0u)
                              ? s->swatches
                              : cp_default_swatches(&def_cnt);
    uint8_t cnt = (s && s->swatches && s->swatch_count > 0u) ? s->swatch_count : def_cnt;
    for (uint8_t i = 0u; i < cnt; i++) {
        GuiRect sr;
        if (!egui_colorpicker_swatch_rect(ctx, idx, i, &sr)) break;
        egui_draw_rrect(buf, stride, tile, clip, sr, 3u, sws[i]);
        if (sws[i] == sel_c) {
            egui_draw_rrect_border(buf, stride, tile, clip, sr, 3u, 2u, EGUI_COLOR_BLACK);
        }
    }
}

bool egui_colorpicker_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, uint8_t flags)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return false;
    s->flags = flags;
    uint8_t r = 0u, g = 0u, b = 0u;
    cp_unpack_rgb8(color, &r, &g, &b);
    cp_rgb8_to_hsv(r, g, b, &s->hue, &s->sat, &s->val);
    egui_invalidate_node(ctx, idx);
    return true;
}

void egui_colorpicker_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    uint8_t r = 0u, g = 0u, b = 0u;
    cp_unpack_rgb8(color, &r, &g, &b);
    cp_rgb8_to_hsv(r, g, b, &s->hue, &s->sat, &s->val);
    egui_invalidate_node(ctx, idx);
}

GuiColor egui_colorpicker_get_color(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    return cp_slot_color(s);
}

void egui_colorpicker_set_hsv(GuiCtx *ctx, GuiIdx idx, uint16_t hue, uint8_t sat, uint8_t val)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    s->hue = (uint16_t)(hue % 360u);
    s->sat = sat;
    s->val = val;
    egui_invalidate_node(ctx, idx);
}

bool egui_colorpicker_get_hsv(const GuiCtx *ctx, GuiIdx idx, uint16_t *out_hue,
                              uint8_t *out_sat, uint8_t *out_val)
{
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    if (!s) return false;
    if (out_hue) *out_hue = s->hue;
    if (out_sat) *out_sat = s->sat;
    if (out_val) *out_val = s->val;
    return true;
}

void egui_colorpicker_set_swatches(GuiCtx *ctx, GuiIdx idx, const GuiColor *swatches,
                                   uint8_t count)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s) return;
    s->swatches = swatches;
    s->swatch_count = swatches ? count : 0u;
    egui_invalidate_node(ctx, idx);
}

void egui_colorpicker_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (!s || s->flags == flags) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

uint8_t egui_colorpicker_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiColorPickerSlot *s = find_cp_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

void egui_colorpicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                    void (*on_change)(GuiIdx node, GuiColor color, void *user))
{
    GuiColorPickerSlot *s = ensure_cp_slot(ctx, idx);
    if (s) s->on_change = on_change;
}

/* =============================================================== Module Init */

void egui__pickers_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++) dp_reset_slot(&ctx->datepickers[i]);
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++) cp_reset_slot(&ctx->colorpickers[i]);
}

void egui__pickers_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++) {
        if (ctx->datepickers[i].node == idx) dp_reset_slot(&ctx->datepickers[i]);
    }
    for (uint16_t i = 0u; i < EGUI_MAX_COLORPICKERS; i++) {
        if (ctx->colorpickers[i].node == idx) cp_reset_slot(&ctx->colorpickers[i]);
    }
}
