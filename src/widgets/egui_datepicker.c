/*
 * egui_datepicker.c - pure-integer calendar datepicker (TAG_DATEPICKER).
 *
 * DatePicker layout (top to bottom inside the node's inset box):
 *   - a 26/20px header with "<" / ">" prev/next month buttons and a
 *     "YYYY-MM" title between them,
 *   - an 18/14px week-label strip ("Su".."Sa"),
 *   - the remaining space is a 7-column x up-to-6-row day grid.
 * A slot holds two dates: the selected (year/month/day) and the viewed
 * month (view_year/view_month), plus min/max bounds (default 1970-01-01 to
 * 2099-12-31) and an on_change callback fired only when the selected date
 * actually changes.
 */
#include "core/egui_internal.h"

#if EGUI_USE_PICKERS

/**
 * Gregorian leap-year test.
 * @param y Year.
 * @return true if y is a leap year (divisible by 4, except centuries that
 *         are not divisible by 400).
 */
static bool dp_is_leap(int16_t y)
{
    int32_t yy = (int32_t)y;
    return (yy % 4 == 0) && ((yy % 100 != 0) || (yy % 400 == 0));
}

/**
 * Number of days in a month.
 * @param y Year (for the February leap check).
 * @param m Month, 1..12; out-of-range values yield 30 as a safe default.
 * @return Days in month: 28/29 for February, 30/31 otherwise.
 */
static uint8_t dp_days_in_month(int16_t y, uint8_t m)
{
    static const uint8_t k_dim[12] = {31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u};
    if (m < 1u || m > 12u) return 30u;
    uint8_t d = k_dim[m - 1u];
    if (m == 2u && dp_is_leap(y)) d++;
    return d;
}

/**
 * Tomohiko Sakamoto's weekday formula (pure integer, no calendar tables).
 * @param y Year, @param m Month 1..12, @param d Day 1..31.
 * @return 0=Sunday .. 6=Saturday for (y,m,d). Jan/Feb are treated as months
 *         13/14 of the previous year via k_t[] offsets.
 */
static uint8_t dp_weekday(int16_t y, uint8_t m, uint8_t d)
{
    static const uint8_t k_t[12] = {0u, 3u, 2u, 5u, 0u, 3u, 5u, 1u, 4u, 6u, 2u, 4u};
    int32_t yy = (int32_t)y;
    /* Sakamoto: January/February belong to the previous calendar year. */
    if (m < 3u) yy -= 1;
    uint8_t mi = (m >= 1u && m <= 12u) ? (uint8_t)(m - 1u) : 0u;
    /* k_t holds per-month day-offsets mod 7 for a non-leap year. */
    int32_t w = (yy + yy / 4 - yy / 100 + yy / 400 + (int32_t)k_t[mi] + (int32_t)d) % 7;
    if (w < 0) w += 7;
    return (uint8_t)w;
}

/*
 * Pack (y,m,d) into a single sortable integer.
 * The month term uses base 32 (> 12) and the day term base 32 (> 31), so
 * lexicographic comparison of the packed values equals chronological
 * ordering; the int32_t cast of a negative year keeps the ordering sane
 * for 1900..2200.
 */
static int32_t dp_pack(int16_t y, uint8_t m, uint8_t d)
{
    return (int32_t)y * 512 + (int32_t)m * 32 + (int32_t)d;
}

/**
 * Clamp a date into the supported calendar range.
 * Years are restricted to 1900..2200, months to 1..12, and days to the
 * actual day count of the (possibly corrected) month, including leap
 * February.
 */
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

/**
 * Test whether (y,m,d) lies inside the slot's inclusive min..max bounds,
 * using packed-integer comparison.
 */
static bool dp_in_bounds(const GuiDatePickerSlot *s, int16_t y, uint8_t m, uint8_t d)
{
    int32_t cur = dp_pack(y, m, d);
    int32_t lo = dp_pack(s->min_year, s->min_month, s->min_day);
    int32_t hi = dp_pack(s->max_year, s->max_month, s->max_day);
    return cur >= lo && cur <= hi;
}

/**
 * Normalize and then clamp a date into the slot's min/max bounds.
 * Dates below the minimum snap to (min_year,min_month,min_day) and dates
 * above the maximum snap to the max tuple.
 */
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

/**
 * Add `delta` days (positive or negative) to a date, rolling over month
 * and year boundaries.
 */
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

/**
 * Reset a datepicker slot to its defaults.
 */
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

EGUI_DECLARE_SLOT(dp_slot, GuiDatePickerSlot, datepickers, TAG_DATEPICKER, EGUI_MAX_DATEPICKERS,
                  dp_reset_slot)

/*
 * Compute the widget sub-rects for one datepicker render.
 */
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

    int16_t hdr_h = EGUI_LAYOUT_ROW_H;
    int16_t nav_w = EGUI_LAYOUT_ROW_H;
    int16_t wk_h = EGUI_DESKTOP ? 18 : 14;

    if (out_prev)
        *out_prev = (GuiRect){ix1, iy1, (int16_t)(ix1 + nav_w - 1), (int16_t)(iy1 + hdr_h - 1)};
    if (out_next)
        *out_next = (GuiRect){(int16_t)(ix2 - nav_w + 1), iy1, ix2, (int16_t)(iy1 + hdr_h - 1)};
    if (out_title) {
        *out_title = (GuiRect){(int16_t)(ix1 + nav_w + 2), iy1, (int16_t)(ix2 - nav_w - 2),
                               (int16_t)(iy1 + hdr_h - 1)};
    }
    int16_t wy1 = (int16_t)(iy1 + hdr_h + 2);
    if (out_wk) *out_wk = (GuiRect){ix1, wy1, ix2, (int16_t)(wy1 + wk_h - 1)};
    int16_t gy1 = (int16_t)(wy1 + wk_h + 1);
    if (gy1 >= iy2) return false;
    if (out_grid) *out_grid = (GuiRect){ix1, gy1, ix2, iy2};
    return true;
}

/** Compute cell rectangle at `(row, col)` inside the 6x7 calendar day grid. */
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
    return (GuiRect){x1, y1, x2, y2};
}

/** Format `(year, month)` as `"YYYY-MM"` into 8-byte `buf` without `snprintf`. */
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

/** Format day-of-month `1..31` as `"D"` or `"DD"` into 4-byte `buf`. */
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

/** Advance or rewind the viewed calendar month by `delta`, clamped to `[min_ym, max_ym]`. */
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

/** Compute screen rectangle for the previous (`next == false`) or next (`next == true`) month
 * button. */
bool egui_datepicker_nav_rect(const GuiCtx *ctx, GuiIdx idx, bool next, GuiRect *out_rect)
{
    GuiRect prev_r, next_r;
    if (!dp_layout_geom(ctx, idx, &prev_r, &next_r, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0)) {
        return false;
    }
    if (out_rect) *out_rect = next ? next_r : prev_r;
    return true;
}

/** Compute screen rectangle for day cell `day` (`1..days_in_month`) in the displayed month. */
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

/** Track hovered prev/next navigation button (`100`/`101`) or selectable day grid cell (`0..41`).
 */
void egui__datepicker_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDatePickerSlot *s = find_dp_slot(ctx, idx);
    if (!s) return;
    GuiRect prev_r, next_r, grid;
    int8_t nh = -1;
    if (dp_layout_geom(ctx, idx, &prev_r, &next_r, (GuiRect *)0, (GuiRect *)0, &grid)) {
        if (egui__pt_in_rect(prev_r, x, y))
            nh = 100;
        else if (egui__pt_in_rect(next_r, x, y))
            nh = 101;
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

/** Clear calendar hover highlight when pointer exits `TAG_DATEPICKER`. */
void egui__datepicker_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiDatePickerSlot *s = find_dp_slot(ctx, idx);
    if (s && s->hover_part != -1) {
        s->hover_part = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/** Handle click on prev/next month buttons or in-bounds calendar day cell. */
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
                bool changed =
                    (s->year != s->view_year || s->month != s->view_month || s->day != d);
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

/** Step selected date via Left/Right (+/-1 day), Up/Down (+/-7 days), or PageUp/Down (+/-1 month).
 */
void egui__datepicker_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (!s) return;
    int16_t ny = s->year;
    uint8_t nm = s->month;
    uint8_t nd = s->day;

    if (key == EGUI_KEY_LEFT)
        dp_step_days(&ny, &nm, &nd, -1);
    else if (key == EGUI_KEY_RIGHT)
        dp_step_days(&ny, &nm, &nd, 1);
    else if (key == EGUI_KEY_UP)
        dp_step_days(&ny, &nm, &nd, -7);
    else if (key == EGUI_KEY_DOWN)
        dp_step_days(&ny, &nm, &nd, 7);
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

/** Paint calendar header (`YYYY-MM` + `<` / `>` buttons), weekday labels, and 6x7 day grid. */
void egui__datepicker_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                            const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                            const CssComputed *st)
{
    static const char *const k_wk[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = st->border_w ? st->border_color : EGUI_COL(0xCB, 0xD5, 0xE1);
    if (n->state & ST_FOCUSED) bd = EGUI_COL(0x25, 0x63, 0xEB);

    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad, st->border_w ? st->border_w : 1u, bd);

    GuiRect prev_r, next_r, title_r, wk_r, grid_r;
    if (!dp_layout_geom(ctx, idx, &prev_r, &next_r, &title_r, &wk_r, &grid_r)) return;

    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    int16_t vy = s ? s->view_year : 2025;
    uint8_t vm = s ? s->view_month : 1u;

    GuiColor fg =
        (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor muted = EGUI_COL(0x94, 0xA3, 0xB8);
    GuiColor accent = EGUI_COL(0x25, 0x63, 0xEB);
    GuiColor nav_bg = EGUI_COL(0xF1, 0xF5, 0xF9);
    GuiColor hi_bg = EGUI_COL(0xE0, 0xEA, 0xFF);

    egui_draw_rrect(buf, stride, tile, clip, prev_r, 4u,
                    (s && s->hover_part == 100) ? hi_bg : nav_bg);
    egui_draw_rrect(buf, stride, tile, clip, next_r, 4u,
                    (s && s->hover_part == 101) ? hi_bg : nav_bg);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, prev_r, "<", st->font_size, fg,
                           TEXT_ALIGN_CENTER);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, next_r, ">", st->font_size, fg,
                           TEXT_ALIGN_CENTER);

    char ym_buf[8];
    dp_fmt_ym(vy, vm, ym_buf);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, title_r, ym_buf, st->font_size, fg,
                           TEXT_ALIGN_CENTER);

    int32_t wkw = (int32_t)wk_r.x2 - (int32_t)wk_r.x1 + 1;
    for (uint8_t c = 0u; c < 7u; c++) {
        GuiRect wr = {(int16_t)(wk_r.x1 + ((int32_t)c * wkw) / 7), wk_r.y1,
                      (int16_t)(wk_r.x1 + (((int32_t)c + 1) * wkw) / 7 - 1), wk_r.y2};
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, wr, k_wk[c], st->font_size, muted,
                               TEXT_ALIGN_CENTER);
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
        egui_paint_str_in_rect(ctx, buf, stride, tile, &cclip, cr, dbuf, st->font_size, dc,
                               TEXT_ALIGN_CENTER);
    }
}

/** Configure initial selected date (normalized/clamped to bounds) and synchronize view month. */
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

/** Update selected date (clamped to min/max bounds) and switch displayed calendar month to it. */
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

/** Read currently selected `(year, month, day)`; returns false if `idx` has no bound slot. */
bool egui_datepicker_get_date(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year, uint8_t *out_month,
                              uint8_t *out_day)
{
    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    if (!s) return false;
    if (out_year) *out_year = s->year;
    if (out_month) *out_month = s->month;
    if (out_day) *out_day = s->day;
    return true;
}

/** Switch visible calendar month without altering the selected date. */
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

/** Read currently displayed `(view_year, view_month)`. */
bool egui_datepicker_get_view(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year, uint8_t *out_month)
{
    const GuiDatePickerSlot *s = find_dp_slot_c(ctx, idx);
    if (!s) return false;
    if (out_year) *out_year = s->view_year;
    if (out_month) *out_month = s->view_month;
    return true;
}

/** Restrict selectable date range to `[min_*, max_*]` and re-clamp the current selection. */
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

/** Register callback invoked when user clicks or keyboard-navigates to a different date. */
void egui_datepicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_change)(GuiIdx node, int16_t year, uint8_t month,
                                                     uint8_t day, void *user))
{
    GuiDatePickerSlot *s = ensure_dp_slot(ctx, idx);
    if (s) s->on_change = on_change;
}

/** Initialize all datepicker slots during context setup. */
void egui__datepicker_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++)
        dp_reset_slot(&ctx->datepickers[i]);
}

/** Release datepicker slot owned by destroyed node `idx`. */
void egui__datepicker_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_DATEPICKERS; i++) {
        if (ctx->datepickers[i].node == idx) dp_reset_slot(&ctx->datepickers[i]);
    }
}

#else
typedef int egui_disabled_tu_datepicker_t;
#endif /* EGUI_USE_PICKERS */
