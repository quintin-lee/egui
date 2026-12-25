/*
 * egui_chart.c - multi-series pure-integer chart widget (TAG_CHART).
 *
 * A chart node renders up to EGUI_CHART_MAX_SERIES (4) int16_t data
 * series as a line, bar, area or scatter plot. All coordinate math is
 * integer-only: values map to pixel Y with a single scaled multiply and
 * the data X positions are spread evenly across the plot width.
 *
 * Creation / configuration:
 *   - Create the node with egui_add_node(ctx, parent, TAG_CHART, mask).
 *   - egui_chart_configure(type, min_y, max_y, flags) sets the plot kind
 *     (GuiChartType: EGUI_CHART_LINE / BAR / AREA / SCATTER), the
 *     explicit Y range and the display flags
 *     (EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_AUTO_RANGE
 *      | EGUI_CHART_SHOW_POINTS).
 *   - egui_chart_set_series(i, values, count, color) installs a data
 *     pointer (values must outlive the chart; a 0 pointer disables the
 *     series, a 0 color picks the built-in palette color).
 *   - egui_chart_set_range() / set_grid() / set_flags() fine-tune the
 *     axes and grid after configuration.
 *
 * Render / interaction model:
 *   - egui__chart_paint() draws the box, optional grid + axes with
 *     min/max labels, the hover/selection vertical guide, then the data
 *     (bars grouped side-by-side, areas filled below the curve, lines
 *     2px with optional point markers; scatter draws points only).
 *   - egui__chart_hover() / clear_hover() track the hovered data bucket
 *     (an x position mapped onto the data index) and repaint on change.
 *   - egui__chart_click() picks the bucket under the pointer and fires
 *     on_select; egui__chart_key() moves the selection with
 *     LEFT/RIGHT/HOME/END and also fires on_select.
 *   - egui_chart_plot_rect() exposes the inner plot rectangle and the
 *     effective Y range (auto-ranged when EGUI_CHART_AUTO_RANGE is set),
 *     and egui_chart_point_pos() maps a (series, point) to screen
 *     coordinates for callouts/tooltips.
 */
#include "core/egui_internal.h"

#if EGUI_USE_CHART

/* ----- color helpers ----- */

/*
 * chart_default_series_col - built-in series palette: blue, green, orange
 * and purple; the index wraps by EGUI_CHART_MAX_SERIES.
 */
static GuiColor chart_default_series_col(uint8_t idx)
{
    static const GuiColor k_col[EGUI_CHART_MAX_SERIES] = {
        EGUI_COL(0x25, 0x63, 0xEB),
        EGUI_COL(0x16, 0xA3, 0x4A),
        EGUI_COL(0xEA, 0x58, 0x0C),
        EGUI_COL(0x93, 0x33, 0xEA)
    };
    return k_col[(uint8_t)(idx % EGUI_CHART_MAX_SERIES)];
}

/*
 * chart_area_fill - translucent fill color for area charts: in 32-bit
 * mode the alpha channel is set to 0x48 (~28%); in 16-bit mode there is
 * no alpha channel, so the series color is manually pre-blended ~28%
 * toward the widget background to fake translucency.
 */
static GuiColor chart_area_fill(GuiColor fg, GuiColor bg)
{
#if EGUI_COLOR_DEPTH == 32
    (void)bg;
    return (GuiColor)((fg & 0x00FFFFFFu) | 0x48000000u);
#else
    /* RGB565 alpha-like blend with background (alpha ~= 72 / 255) */
    uint32_t a = 72u;
    uint32_t inv = 255u - a;
    uint32_t r = ((((fg >> 11) & 0x1Fu) * a) + (((bg >> 11) & 0x1Fu) * inv) + 127u) / 255u;
    uint32_t g = ((((fg >> 5) & 0x3Fu) * a) + (((bg >> 5) & 0x3Fu) * inv) + 127u) / 255u;
    uint32_t b = (((fg & 0x1Fu) * a) + ((bg & 0x1Fu) * inv) + 127u) / 255u;
    return (GuiColor)((r << 11) | (g << 5) | b);
#endif
}

/*
 * chart_fmt_i16 - render `val` into `buf` as a decimal string, writing at
 * most cap bytes including the terminator. Digits are built backwards in
 * a 12-byte scratch buffer (fits int16_t plus sign) and copied out
 * reversed; no heap, no stdio.
 */
static void chart_fmt_i16(int16_t val, char *buf, uint16_t cap)
{
    if (!buf || cap == 0u) return;
    char rev[12];
    uint16_t rn = 0u;
    int32_t v = (int32_t)val;
    bool neg = (v < 0);
    uint32_t uv = neg ? (uint32_t)(-v) : (uint32_t)v;
    if (uv == 0u) {
        rev[rn++] = '0';
    } else {
        while (uv > 0u && rn < (uint16_t)sizeof(rev)) {
            rev[rn++] = (char)('0' + (uv % 10u));
            uv /= 10u;
        }
    }
    uint16_t pos = 0u;
    if (neg && pos + 1u < cap) buf[pos++] = '-';
    while (rn > 0u && pos + 1u < cap) {
        buf[pos++] = rev[--rn];
    }
    buf[pos] = '\0';
}

/* ----- slot lifecycle ----- */

/*
 * chart_reset_slot - reset a GuiChartSlot to defaults: a LINE chart with
 * grid + axes + auto-range on, a 4x4 grid, an explicit range of 0..100,
 * no selection, no hover, and four inactive series pre-colored from the
 * default palette.
 */
static void chart_str_append(char *dst, uint16_t cap, const char *src)
{
    if (!dst || cap == 0u || !src) return;
    uint16_t pos = 0u;
    while (pos < cap && dst[pos] != '\0') pos++;
    uint16_t i = 0u;
    while (pos + 1u < cap && src[i] != '\0') {
        dst[pos++] = src[i++];
    }
    dst[pos] = '\0';
}

/** Return true when legend rendering is enabled and at least one named series has data. */
static bool chart_has_legend(const GuiChartSlot *s)
{
    if (!s || (s->flags & EGUI_CHART_SHOW_LEGEND) == 0u) return false;
    for (uint8_t i = 0u; i < EGUI_CHART_MAX_SERIES; i++) {
        if (s->series[i].active && s->series[i].values && s->series[i].count > 0u &&
            s->series[i].name && s->series[i].name[0] != '\0') {
            return true;
        }
    }
    return false;
}

/** Return true when at least one X-axis category label array is attached. */
static bool chart_has_x_labels(const GuiChartSlot *s)
{
    return s && s->x_labels && s->x_label_count > 0u;
}

/** Reset a chart slot to its default line-chart configuration and empty series list. */
static void chart_reset_slot(GuiChartSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->type = (uint8_t)EGUI_CHART_LINE;
    s->flags = (uint8_t)(EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_AUTO_RANGE);
    s->grid_h = 4u;
    s->grid_v = 4u;
    s->min_y = 0;
    s->max_y = 100;
    s->selected_idx = -1;
    s->hover_idx = -1;
    for (uint8_t i = 0u; i < EGUI_CHART_MAX_SERIES; i++) {
        s->series[i].values = (const int16_t *)0;
        s->series[i].count = 0u;
        s->series[i].color = chart_default_series_col(i);
        s->series[i].active = 0u;
        s->series[i].name = (const char *)0;
    }
    s->x_labels = (const char *const *)0;
    s->x_label_count = 0u;
    s->on_select = (void (*)(GuiIdx, uint16_t, void *))0;
}

EGUI_DECLARE_SLOT(chart_slot, GuiChartSlot, charts, TAG_CHART, EGUI_MAX_CHARTS, chart_reset_slot)

/*
 * egui__chart_init - initialize every chart slot in `ctx` to its empty
 * default. Called once at context creation.
 */
void egui__chart_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_CHARTS; i++) chart_reset_slot(&ctx->charts[i]);
}

/*
 * egui__chart_free - release the chart slot bound to node `idx` when
 * that node is destroyed.
 */
void egui__chart_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_CHARTS; i++) {
        if (ctx->charts[i].node == idx) chart_reset_slot(&ctx->charts[i]);
    }
}

/* ----- data / range helpers ----- */

/*
 * chart_max_count - the maximum sample count across all active series;
 * this defines the shared X axis length of the chart.
 */
static uint16_t chart_max_count(const GuiChartSlot *s)
{
    if (!s) return 0u;
    uint16_t mc = 0u;
    for (uint8_t i = 0u; i < EGUI_CHART_MAX_SERIES; i++) {
        if (s->series[i].active && s->series[i].values && s->series[i].count > mc) {
            mc = s->series[i].count;
        }
    }
    return mc;
}

/*
 * chart_active_series - enumerate the active series (non-NULL data with
 * at least one sample). Fills `out_map` with the series indices in
 * order and returns the count; out_map may be NULL when only the count
 * is needed.
 */
static uint8_t chart_active_series(const GuiChartSlot *s, uint8_t out_map[EGUI_CHART_MAX_SERIES])
{
    uint8_t n = 0u;
    if (!s) return 0u;
    for (uint8_t i = 0u; i < EGUI_CHART_MAX_SERIES; i++) {
        if (s->series[i].active && s->series[i].values && s->series[i].count > 0u) {
            if (out_map) out_map[n] = i;
            n++;
        }
    }
    return n;
}

/*
 * chart_effective_range - the Y range actually used for scaling.
 *
 * When EGUI_CHART_AUTO_RANGE is set (or the stored range is inverted),
 * the range is the data min/max over all active series, with two
 * rules for BAR/AREA charts: the zero line is kept in range (a
 * positive-only dataset starts at 0; a negative-only one ends at 0), and
 * a degenerate single value expands to a 1-unit band. Otherwise the
 * stored min_y/max_y are used.
 */
static void chart_effective_range(const GuiChartSlot *s, int16_t *out_min, int16_t *out_max)
{
    int16_t lo = 0;
    int16_t hi = 100;
    if (!s) {
        *out_min = lo;
        *out_max = hi;
        return;
    }
    if ((s->flags & EGUI_CHART_AUTO_RANGE) != 0u || s->max_y <= s->min_y) {
        bool any = false;
        int16_t amin = 32767;
        int16_t amax = -32768;
        for (uint8_t si = 0u; si < EGUI_CHART_MAX_SERIES; si++) {
            if (!s->series[si].active || !s->series[si].values) continue;
            for (uint16_t j = 0u; j < s->series[si].count; j++) {
                int16_t v = s->series[si].values[j];
                if (!any) {
                    amin = v;
                    amax = v;
                    any = true;
                } else {
                    if (v < amin) amin = v;
                    if (v > amax) amax = v;
                }
            }
        }
        if (any) {
            /* Bar/area charts keep the zero line visible when possible */
            if (s->type == (uint8_t)EGUI_CHART_BAR || s->type == (uint8_t)EGUI_CHART_AREA) {
                if (amin > 0) amin = 0;
                if (amax < 0) amax = 0;
            }
            if (amin == amax) {
                /* Single value: expand to a 1-unit band around it */
                lo = (amin > -32768) ? (int16_t)(amin - 1) : amin;
                hi = (amax < 32767) ? (int16_t)(amax + 1) : amax;
                if (lo == hi) {
                    lo = 0;
                    hi = 100;
                }
            } else {
                lo = amin;
                hi = amax;
            }
        }
    } else {
        lo = s->min_y;
        hi = s->max_y;
    }
    *out_min = lo;
    *out_max = hi;
}

/*
 * chart_val_to_y - map a data value to a pixel Y inside the plot.
 *
 * `val` is clamped to [eff_min, eff_max]; the plot Y axis is inverted
 * (larger values are higher on screen). A degenerate range or a
 * zero-height plot collapses to the bottom edge (plot.y2).
 */
static int16_t chart_val_to_y(GuiRect plot, int16_t eff_min, int16_t eff_max, int16_t val)
{
    int32_t v = val;
    if (v < eff_min) v = eff_min;
    if (v > eff_max) v = eff_max;
    int32_t rng = (int32_t)eff_max - (int32_t)eff_min;
    int32_t ph = (int32_t)plot.y2 - (int32_t)plot.y1;
    if (rng <= 0 || ph <= 0) return plot.y2;
    int32_t dy = ((v - (int32_t)eff_min) * ph + rng / 2) / rng;
    return (int16_t)(plot.y2 - dy);
}

/*
 * chart_pt_x - X pixel of sample `pt_idx` for line/area/scatter charts.
 *
 * Samples are spread evenly across the plot width: index 0 sits at
 * plot.x1, the last index at plot.x2; a single-sample series is
 * centered.
 */
static int16_t chart_pt_x(GuiRect plot, uint16_t max_count, uint16_t pt_idx)
{
    int32_t pw = (int32_t)plot.x2 - (int32_t)plot.x1;
    if (max_count <= 1u || pw <= 0) return (int16_t)(plot.x1 + pw / 2);
    return (int16_t)(plot.x1 + ((int32_t)pt_idx * pw) / (int32_t)(max_count - 1u));
}

/*
 * chart_bar_rect - the rectangle of one bar's group slot.
 *
 * Bar groups: the plot is split into `max_count` equal cells
 * (one per X bucket); each cell holds `active_cnt` series side by side
 * with a 1px inter-bar gap when there is room. `active_pos` selects the
 * slot of this series within the group. The rect spans from `val_y`
 * (top or bottom of the bar body, depending on sign) to `base_y` (the
 * zero line). `out_cx` reports the bar's center X for selection
 * markers.
 */
static void chart_bar_rect(GuiRect plot, uint16_t max_count, uint16_t pt_idx,
                           uint8_t active_pos, uint8_t active_cnt,
                           int16_t val_y, int16_t base_y,
                           GuiRect *out_r, int16_t *out_cx)
{
    int32_t plot_w = (int32_t)plot.x2 - (int32_t)plot.x1 + 1;
    if (max_count == 0u || active_cnt == 0u || plot_w <= 0) {
        if (out_cx) *out_cx = plot.x1;
        if (out_r) *out_r = (GuiRect) { plot.x1, base_y, plot.x1, base_y };
        return;
    }
    /* The X bucket for this sample */
    int32_t gx1 = (int32_t)plot.x1 + ((int32_t)pt_idx * plot_w) / (int32_t)max_count;
    int32_t gx2 = (int32_t)plot.x1 + (((int32_t)pt_idx + 1) * plot_w) / (int32_t)max_count - 1;
    if (gx2 < gx1) gx2 = gx1;
    int32_t gw = gx2 - gx1 + 1;
    /* 1..2px padding inside the bucket when it is wide enough */
    int32_t pad = (gw >= 10) ? 2 : (gw >= 5 ? 1 : 0);
    int32_t ux1 = gx1 + pad;
    int32_t ux2 = gx2 - pad;
    if (ux2 < ux1) {
        ux1 = gx1;
        ux2 = gx2;
    }
    int32_t uw = ux2 - ux1 + 1;
    int32_t gap = (uw >= (int32_t)active_cnt * 4) ? 1 : 0;
    int32_t bx1 = ux1 + ((int32_t)active_pos * uw) / (int32_t)active_cnt;
    int32_t bx2 = ux1 + (((int32_t)active_pos + 1) * uw) / (int32_t)active_cnt - 1 - gap;
    if (bx2 < bx1) bx2 = bx1;

    int16_t y1 = (val_y < base_y) ? val_y : base_y;
    int16_t y2 = (val_y > base_y) ? val_y : base_y;
    if (out_cx) *out_cx = (int16_t)((bx1 + bx2) / 2);
    if (out_r) *out_r = (GuiRect) { (int16_t)bx1, y1, (int16_t)bx2, y2 };
}

/*
 * chart_bucket_at_x - map an X pixel inside the plot to a data bucket
 * index.
 *
 * BAR charts use whole-cell buckets (the plot width is divided by the
 * sample count); LINE/AREA/SCATTER use even spacing between the
 * endpoints and round to the nearest sample. The pixel is clamped to
 * the plot first; returns 0 when there is no data.
 */
static int32_t chart_bucket_at_x(const GuiChartSlot *s, GuiRect plot, int16_t x)
{
    uint16_t mc = chart_max_count(s);
    if (mc == 0u) return -1;
    if (mc == 1u) return 0;
    if (x < plot.x1) x = plot.x1;
    if (x > plot.x2) x = plot.x2;
    int32_t idx = 0;
    if (s->type == (uint8_t)EGUI_CHART_BAR) {
        int32_t pw = (int32_t)plot.x2 - (int32_t)plot.x1 + 1;
        if (pw <= 0) return 0;
        idx = ((int32_t)x - (int32_t)plot.x1) * (int32_t)mc / pw;
    } else {
        int32_t span = (int32_t)plot.x2 - (int32_t)plot.x1;
        if (span <= 0) return 0;
        idx = (((int32_t)x - (int32_t)plot.x1) * (int32_t)(mc - 1u) + span / 2) / span;
    }
    if (idx < 0) idx = 0;
    if (idx >= (int32_t)mc) idx = (int32_t)mc - 1;
    return idx;
}

/* ----- plot geometry ----- */

/*
 * egui_chart_plot_rect - inner plot rectangle and effective Y range.
 *
 * The plot is the content box inset by a left margin of 32px (desktop) /
 * 26px when the axes are shown (4px otherwise), 6px everywhere else and
 * a top/bottom 6px strip. Returns false for a dead/unlaid-out node or
 * a plot that is too small (less than 5px in either dimension).
 */
bool egui_chart_plot_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_plot,
                          int16_t *out_eff_min, int16_t *out_eff_max)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_CHART) return false;
    const GuiNode *n = &ctx->nodes[idx];
    const GuiChartSlot *s = find_chart_slot_c(ctx, idx);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);

    int16_t inset = (int16_t)(st.pad + st.border_w);
    if (inset < 1) inset = 1;
    bool show_axes = s ? ((s->flags & EGUI_CHART_SHOW_AXES) != 0u) : true;
    int16_t lh = egui_font_line_height(ctx, st.font_size);
    if (lh <= 0) lh = 12;
    int16_t left_m = show_axes ? (EGUI_DESKTOP ? 32 : 26) : 4;
    int16_t top_m = chart_has_legend(s) ? (int16_t)(6 + lh + 4) : 6;
    int16_t bot_m = (show_axes && chart_has_x_labels(s)) ? (int16_t)(6 + lh + 2) : 6;
    int16_t x1 = (int16_t)(n->x + inset + left_m);
    int16_t y1 = (int16_t)(n->y + inset + top_m);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - inset - 6);
    int16_t y2 = (int16_t)(n->y + n->h - 1 - inset - bot_m);
    if (x2 <= x1 + 4 || y2 <= y1 + 4) return false;

    if (out_plot) *out_plot = (GuiRect) { x1, y1, x2, y2 };
    int16_t emin = 0, emax = 100;
    chart_effective_range(s, &emin, &emax);
    if (out_eff_min) *out_eff_min = emin;
    if (out_eff_max) *out_eff_max = emax;
    return true;
}

/*
 * egui_chart_point_pos - screen position of a single data point.
 *
 * For BAR charts the X is the center of that series' slot within the
 * bucket (the zero line is computed from the effective range so
 * negative bars point down); other chart types use the even sample
 * spacing. `out_y` is the value-mapped Y. Returns false when the series
 * index or point index is out of range or the plot cannot be resolved.
 */
bool egui_chart_point_pos(const GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                          uint16_t point_idx, int16_t *out_x, int16_t *out_y)
{
    const GuiChartSlot *s = find_chart_slot_c(ctx, idx);
    if (!s || series_idx >= EGUI_CHART_MAX_SERIES) return false;
    const GuiChartSeries *ser = &s->series[series_idx];
    if (!ser->active || !ser->values || point_idx >= ser->count) return false;

    GuiRect plot;
    int16_t emin = 0, emax = 100;
    if (!egui_chart_plot_rect(ctx, idx, &plot, &emin, &emax)) return false;
    uint16_t mc = chart_max_count(s);
    int16_t py = chart_val_to_y(plot, emin, emax, ser->values[point_idx]);
    int16_t px_out = 0;

    if (s->type == (uint8_t)EGUI_CHART_BAR) {
        /* Locate this series' slot among the active ones in the group */
        uint8_t map[EGUI_CHART_MAX_SERIES];
        uint8_t ac = chart_active_series(s, map);
        uint8_t apos = 0u;
        for (uint8_t k = 0u; k < ac; k++) {
            if (map[k] == series_idx) {
                apos = k;
                break;
            }
        }
        int16_t zero_val = (emin > 0) ? emin : (emax < 0 ? emax : 0);
        int16_t base_y = chart_val_to_y(plot, emin, emax, zero_val);
        chart_bar_rect(plot, mc, point_idx, apos, ac, py, base_y, (GuiRect *)0, &px_out);
    } else {
        px_out = chart_pt_x(plot, mc, point_idx);
    }
    if (out_x) *out_x = px_out;
    if (out_y) *out_y = py;
    return true;
}

/* ----- hover / selection ----- */

/*
 * egui__chart_hover - update the hovered data bucket from a pointer
 * position. The hover box is the plot rectangle grown by 4px on the X
 * axis; points outside it clear the hover. Invalidates the node only
 * when the bucket actually changes. `y` is only used for the range
 * check, not for bucket math.
 */
void egui__chart_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)y;
    GuiChartSlot *s = find_chart_slot(ctx, idx);
    if (!s) return;
    GuiRect plot;
    int16_t emin = 0, emax = 100;
    int32_t nxt = -1;
    if (egui_chart_plot_rect(ctx, idx, &plot, &emin, &emax) &&
        x >= plot.x1 - 4 && x <= plot.x2 + 4 &&
        y >= plot.y1 && y <= plot.y2) {
        nxt = chart_bucket_at_x(s, plot, x);
    }
    if (s->hover_idx != nxt) {
        s->hover_idx = nxt;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * egui__chart_clear_hover - drop the hovered bucket; repaints when one
 * was set.
 */
void egui__chart_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiChartSlot *s = find_chart_slot(ctx, idx);
    if (s && s->hover_idx != -1) {
        s->hover_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * egui__chart_click - pick the data bucket under the pointer.
 *
 * Clicks must land inside the plot grown by 4px on Y; the picked bucket
 * becomes the selection (redrawn) and fires on_select with the index.
 * Note on_select fires even when the selection did not change.
 */
void egui__chart_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiChartSlot *s = find_chart_slot(ctx, idx);
    if (!s) return;
    GuiRect plot;
    int16_t emin = 0, emax = 100;
    if (!egui_chart_plot_rect(ctx, idx, &plot, &emin, &emax)) return;
    if (y < plot.y1 - 4 || y > plot.y2 + 4) return;
    int32_t pick = chart_bucket_at_x(s, plot, x);
    if (pick < 0) return;
    if (s->selected_idx != pick) {
        s->selected_idx = pick;
        egui_invalidate_node(ctx, idx);
    }
    if (s->on_select) s->on_select(idx, (uint16_t)pick, ctx->user_data);
}

/*
 * egui__chart_key - keyboard selection.
 *
 *   LEFT : previous bucket (0 stays 0)
 *   RIGHT: next bucket (clamped to the last bucket; jumps to 0 from no
 *          selection)
 *   HOME : first bucket
 *   END  : last bucket
 *
 * On a real change the node is invalidated and on_select fires.
 */
void egui__chart_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiChartSlot *s = find_chart_slot(ctx, idx);
    if (!s) return;
    uint16_t mc = chart_max_count(s);
    if (mc == 0u) return;
    int32_t cur = s->selected_idx;
    int32_t nxt;
    if (key == EGUI_KEY_LEFT) {
        nxt = (cur <= 0) ? 0 : cur - 1;
    } else if (key == EGUI_KEY_RIGHT) {
        nxt = (cur < 0) ? 0 : (cur + 1 < (int32_t)mc ? cur + 1 : (int32_t)mc - 1);
    } else if (key == EGUI_KEY_HOME) {
        nxt = 0;
    } else if (key == EGUI_KEY_END) {
        nxt = (int32_t)mc - 1;
    } else {
        return;
    }
    if (nxt != s->selected_idx) {
        s->selected_idx = nxt;
        egui_invalidate_node(ctx, idx);
        if (s->on_select) s->on_select(idx, (uint16_t)nxt, ctx->user_data);
    }
}

/* ----- paint ----- */

/*
 * egui__chart_paint - render the whole chart.
 *
 * 1. Box: background (white when unset) + border (slate grey, blue when
 *    focused).
 * 2. Plot geometry and effective range; nothing is drawn when the plot
 *    cannot be resolved.
 * 3. Grid lines (interior only) when EGUI_CHART_SHOW_GRID is set.
 * 4. Axes (left/bottom) plus right-aligned min/max labels in the left
 *    margin when EGUI_CHART_SHOW_AXES is set.
 * 5. Hover guide (light) and selection guide (dark) as full-height
 *    vertical lines at the bucket X.
 * 6. Data, by type:
 *      BAR    : grouped side-by-side bars from the zero line; the
 *               selected bucket's bar tips get a white-ringed marker.
 *      AREA   : translucent fill from each curve down to the zero line,
 *               built as per-pixel vertical columns (linear
 *               interpolation between samples; the last column is
 *               skipped so the fill does not run past the final
 *               sample's X).
 *      LINE   : 2px polylines; point markers are drawn for SCATTER
 *               always, when EGUI_CHART_SHOW_POINTS is set, or for a
 *               single-sample series.
 *      The selected point gets a colored ring + white center marker on
 *      any type.
 */
static int16_t chart_bucket_x(const GuiChartSlot *s, GuiRect plot, uint16_t mc, uint16_t bidx)
{
    if (s && s->type == (uint8_t)EGUI_CHART_BAR && mc > 0u) {
        int32_t pw = (int32_t)plot.x2 - (int32_t)plot.x1 + 1;
        return (int16_t)(plot.x1 + ((int32_t)bidx * pw + pw / 2) / (int32_t)mc);
    }
    return chart_pt_x(plot, mc, bidx);
}

/** Paint color-swatch and series-name legend items across the top strip above the plot. */
static void chart_paint_legend(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip,
                               const GuiNode *n, const CssComputed *st,
                               const GuiChartSlot *s, GuiRect plot, GuiColor label_c)
{
    if (!chart_has_legend(s)) return;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    if (inset < 1) inset = 1;
    int16_t ly1 = (int16_t)(n->y + inset + 2);
    int16_t ly2 = (int16_t)(plot.y1 - 2);
    if (ly2 <= ly1 + 2) return;
    int16_t lx_max = (int16_t)(n->x + n->w - 1 - inset - 4);
    int16_t cur_x = plot.x1;
    int16_t mid_y = (int16_t)((ly1 + ly2) / 2);

    for (uint8_t i = 0u; i < EGUI_CHART_MAX_SERIES; i++) {
        const GuiChartSeries *ser = &s->series[i];
        if (!ser->active || !ser->values || ser->count == 0u ||
            !ser->name || ser->name[0] == '\0') {
            continue;
        }
        int16_t tw = 0, th = 0;
        egui_measure_text(ctx, ser->name, st->font_size, &tw, &th);
        if (cur_x + 12 >= lx_max) break;
        GuiRect sw = { cur_x, (int16_t)(mid_y - 3), (int16_t)(cur_x + 7), (int16_t)(mid_y + 4) };
        if (sw.y1 < ly1) sw.y1 = ly1;
        if (sw.y2 > ly2) sw.y2 = ly2;
        egui_draw_rrect(buf, stride, tile, clip, sw, 2u, ser->color);
        int16_t tx1 = (int16_t)(cur_x + 11);
        int16_t tx2 = (int16_t)(tx1 + tw);
        if (tx2 > lx_max) tx2 = lx_max;
        if (tx1 < tx2) {
            GuiRect tr = { tx1, ly1, tx2, ly2 };
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tr, ser->name,
                                   st->font_size, label_c, TEXT_ALIGN_LEFT);
        }
        cur_x = (int16_t)(tx1 + tw + 10);
    }
}

/** Paint non-overlapping X-axis category labels below the plot area. */
static void chart_paint_x_labels(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip,
                                 const GuiNode *n, const CssComputed *st,
                                 const GuiChartSlot *s, GuiRect plot, uint16_t mc,
                                 GuiColor label_c)
{
    if (!s || (s->flags & EGUI_CHART_SHOW_AXES) == 0u || !chart_has_x_labels(s) || mc == 0u) return;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    if (inset < 1) inset = 1;
    int16_t ty1 = (int16_t)(plot.y2 + 2);
    int16_t ty2 = (int16_t)(n->y + n->h - 1 - inset);
    if (ty2 <= ty1 + 2) return;

    int16_t min_x = (int16_t)(n->x + inset + 2);
    int16_t max_x = (int16_t)(n->x + n->w - 1 - inset - 2);
    uint16_t lcnt = (mc < s->x_label_count) ? mc : s->x_label_count;
    int16_t prev_end_x = -30000;

    for (uint16_t j = 0u; j < lcnt; j++) {
        const char *lbl = s->x_labels[j];
        if (!lbl || lbl[0] == '\0') continue;
        int16_t tw = 0, th = 0;
        egui_measure_text(ctx, lbl, st->font_size, &tw, &th);
        if (tw <= 0) continue;
        int16_t cx = chart_bucket_x(s, plot, mc, j);
        int16_t lx = (int16_t)(cx - tw / 2);
        if (lx < min_x) lx = min_x;
        if (lx + tw > max_x) lx = (int16_t)(max_x - tw);
        if (lx < min_x || lx < prev_end_x + 4) continue;
        GuiRect tr = { lx, ty1, (int16_t)(lx + tw), ty2 };
        egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tr, lbl,
                               st->font_size, label_c, TEXT_ALIGN_LEFT);
        prev_end_x = (int16_t)(lx + tw);
    }
}

/** Paint the floating hover tooltip card listing series values for the hovered bucket. */
static void chart_paint_tooltip(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip,
                                const GuiNode *n, const CssComputed *st,
                                const GuiChartSlot *s, GuiRect plot, uint16_t mc)
{
    if (!s || (s->flags & EGUI_CHART_SHOW_TOOLTIP) == 0u ||
        s->hover_idx < 0 || (uint32_t)s->hover_idx >= mc) {
        return;
    }
    uint16_t hi = (uint16_t)s->hover_idx;
    char hdr[32];
    hdr[0] = '\0';
    if (s->x_labels && hi < s->x_label_count && s->x_labels[hi] && s->x_labels[hi][0] != '\0') {
        chart_str_append(hdr, (uint16_t)sizeof(hdr), s->x_labels[hi]);
    } else {
        char num[12];
        chart_str_append(hdr, (uint16_t)sizeof(hdr), "#");
        chart_fmt_i16((int16_t)hi, num, (uint16_t)sizeof(num));
        chart_str_append(hdr, (uint16_t)sizeof(hdr), num);
    }

    uint8_t map[EGUI_CHART_MAX_SERIES];
    uint8_t ac = chart_active_series(s, map);
    if (ac == 0u) return;

    int16_t lh = egui_font_line_height(ctx, st->font_size);
    if (lh <= 0) lh = 12;
    int16_t hw = 0, hh = 0;
    egui_measure_text(ctx, hdr, st->font_size, &hw, &hh);
    int16_t max_w = hw;

    char rows[EGUI_CHART_MAX_SERIES][36];
    for (uint8_t k = 0u; k < ac; k++) {
        const GuiChartSeries *ser = &s->series[map[k]];
        rows[k][0] = '\0';
        if (ser->name && ser->name[0] != '\0') {
            chart_str_append(rows[k], (uint16_t)sizeof(rows[k]), ser->name);
            chart_str_append(rows[k], (uint16_t)sizeof(rows[k]), ": ");
        }
        if (hi < ser->count) {
            char vbuf[12];
            chart_fmt_i16(ser->values[hi], vbuf, (uint16_t)sizeof(vbuf));
            chart_str_append(rows[k], (uint16_t)sizeof(rows[k]), vbuf);
        } else {
            chart_str_append(rows[k], (uint16_t)sizeof(rows[k]), "-");
        }
        int16_t rw = 0, rh = 0;
        egui_measure_text(ctx, rows[k], st->font_size, &rw, &rh);
        int16_t row_w = (int16_t)(rw + 10);
        if (row_w > max_w) max_w = row_w;
    }

    int16_t pad_x = 6;
    int16_t pad_y = 4;
    int16_t row_h = (int16_t)(lh + 2);
    int16_t tip_w = (int16_t)(max_w + pad_x * 2);
    int16_t tip_h = (int16_t)(pad_y * 2 + row_h * (1 + (int16_t)ac));

    int16_t hx = chart_bucket_x(s, plot, mc, hi);
    int16_t lim_x1 = (int16_t)(n->x + 2);
    int16_t lim_y1 = (int16_t)(n->y + 2);
    int16_t lim_x2 = (int16_t)(n->x + n->w - 3);
    int16_t lim_y2 = (int16_t)(n->y + n->h - 3);
    if (tip_w > lim_x2 - lim_x1 + 1 || tip_h > lim_y2 - lim_y1 + 1) return;

    int16_t tx1 = (int16_t)(hx + 8);
    if (tx1 + tip_w - 1 > lim_x2) tx1 = (int16_t)(hx - tip_w - 8);
    if (tx1 < lim_x1) tx1 = lim_x1;
    if (tx1 + tip_w - 1 > lim_x2) tx1 = (int16_t)(lim_x2 - tip_w + 1);
    int16_t ty1 = (int16_t)(plot.y1 + 4);
    if (ty1 + tip_h - 1 > lim_y2) ty1 = (int16_t)(lim_y2 - tip_h + 1);
    if (ty1 < lim_y1) ty1 = lim_y1;

    GuiRect box = { tx1, ty1, (int16_t)(tx1 + tip_w - 1), (int16_t)(ty1 + tip_h - 1) };
    GuiRect bclip;
    if (!egui__rect_intersect(box, *clip, &bclip)) return;
    GuiColor tip_bg = EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor tip_bd = EGUI_COL(0x33, 0x41, 0x55);
    GuiColor hdr_fg = EGUI_COL(0xCB, 0xD5, 0xE1);
    egui_draw_rrect(buf, stride, tile, &bclip, box, 4u, tip_bg);
    egui_draw_rrect_border(buf, stride, tile, &bclip, box, 4u, 1u, tip_bd);

    int16_t ry = (int16_t)(ty1 + pad_y);
    GuiRect htr = { (int16_t)(tx1 + pad_x), ry, (int16_t)(box.x2 - pad_x), (int16_t)(ry + lh) };
    egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, htr, hdr,
                           st->font_size, hdr_fg, TEXT_ALIGN_LEFT);
    ry = (int16_t)(ry + row_h);

    for (uint8_t k = 0u; k < ac; k++) {
        const GuiChartSeries *ser = &s->series[map[k]];
        int16_t sy = (int16_t)(ry + lh / 2);
        GuiRect sw = { (int16_t)(tx1 + pad_x), (int16_t)(sy - 3),
                       (int16_t)(tx1 + pad_x + 5), (int16_t)(sy + 2) };
        egui_draw_rrect(buf, stride, tile, &bclip, sw, 1u, ser->color);
        GuiRect rtr = { (int16_t)(tx1 + pad_x + 9), ry,
                        (int16_t)(box.x2 - pad_x), (int16_t)(ry + lh) };
        egui_paint_str_in_rect(ctx, buf, stride, tile, &bclip, rtr, rows[k],
                               st->font_size, EGUI_COLOR_WHITE, TEXT_ALIGN_LEFT);
        ry = (int16_t)(ry + row_h);
    }
}

/** Internal node paint hook for TAG_CHART (frame, grid/axes, series, legend, tooltip). */
void egui__chart_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                       const GuiRect *tile, const GuiRect *clip,
                       const GuiNode *n, const CssComputed *st)
{
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = st->border_w ? st->border_color : EGUI_COL(0xCB, 0xD5, 0xE1);
    if (n->state & ST_FOCUSED) bd = EGUI_COL(0x25, 0x63, 0xEB);

    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad,
                           st->border_w ? st->border_w : 1u, bd);

    GuiRect plot;
    int16_t emin = 0, emax = 100;
    if (!egui_chart_plot_rect(ctx, idx, &plot, &emin, &emax)) return;

    const GuiChartSlot *s = find_chart_slot_c(ctx, idx);
    uint8_t flags = s ? s->flags : (uint8_t)(EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES);
    uint8_t grid_h = s ? s->grid_h : 4u;
    uint8_t grid_v = s ? s->grid_v : 4u;
    GuiColor grid_c = EGUI_COL(0xE2, 0xE8, 0xF0);
    GuiColor axis_c = EGUI_COL(0x64, 0x74, 0x8B);
    GuiColor label_c = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : EGUI_COL(0x47, 0x55, 0x69);

    /* Grid: interior horizontal and vertical lines only */
    GuiRect pclip;
    if (egui__rect_intersect(plot, *clip, &pclip)) {
        if ((flags & EGUI_CHART_SHOW_GRID) != 0u) {
            for (uint8_t r = 1u; r < grid_h; r++) {
                int16_t gy = (int16_t)(plot.y1 + ((int32_t)r * (plot.y2 - plot.y1)) / grid_h);
                egui_draw_line(buf, stride, tile, &pclip, plot.x1, gy, plot.x2, gy, 1u, grid_c);
            }
            for (uint8_t c = 1u; c < grid_v; c++) {
                int16_t gx = (int16_t)(plot.x1 + ((int32_t)c * (plot.x2 - plot.x1)) / grid_v);
                egui_draw_line(buf, stride, tile, &pclip, gx, plot.y1, gx, plot.y2, 1u, grid_c);
            }
        }
    }

    /* Axes + right-aligned min/max labels in the left margin */
    if ((flags & EGUI_CHART_SHOW_AXES) != 0u) {
        egui_draw_line(buf, stride, tile, clip, plot.x1, plot.y1, plot.x1, plot.y2, 1u, axis_c);
        egui_draw_line(buf, stride, tile, clip, plot.x1, plot.y2, plot.x2, plot.y2, 1u, axis_c);
        int16_t inset = (int16_t)(st->pad + st->border_w);
        if (inset < 1) inset = 1;
        int16_t lx1 = (int16_t)(n->x + inset + 2);
        int16_t lx2 = (int16_t)(plot.x1 - 3);
        int16_t lh = egui_font_line_height(ctx, st->font_size);
        if (lx2 > lx1 + 4) {
            char buf_txt[16];
            chart_fmt_i16(emax, buf_txt, (uint16_t)sizeof(buf_txt));
            GuiRect tmax = { lx1, plot.y1, lx2, (int16_t)(plot.y1 + lh) };
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tmax, buf_txt,
                                   st->font_size, label_c, TEXT_ALIGN_RIGHT);
            chart_fmt_i16(emin, buf_txt, (uint16_t)sizeof(buf_txt));
            GuiRect tmin = { lx1, (int16_t)(plot.y2 - lh), lx2, plot.y2 };
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, tmin, buf_txt,
                                   st->font_size, label_c, TEXT_ALIGN_RIGHT);
        }
    }

    if (!s) return;
    chart_paint_legend(ctx, buf, stride, tile, clip, n, st, s, plot, label_c);
    uint16_t mc = chart_max_count(s);
    if (mc == 0u) return;
    chart_paint_x_labels(ctx, buf, stride, tile, clip, n, st, s, plot, mc, label_c);
    if (!egui__rect_intersect(plot, *clip, &pclip)) return;

    /* Hover guide: full-height line at the hovered bucket X */
    if (s->hover_idx >= 0 && (uint32_t)s->hover_idx < mc) {
        int16_t hx = 0;
        if (s->type == (uint8_t)EGUI_CHART_BAR) {
            int32_t pw = (int32_t)plot.x2 - (int32_t)plot.x1 + 1;
            hx = (int16_t)(plot.x1 + (s->hover_idx * pw + pw / 2) / (int32_t)mc);
        } else {
            hx = chart_pt_x(plot, mc, (uint16_t)s->hover_idx);
        }
        egui_draw_line(buf, stride, tile, &pclip, hx, plot.y1, hx, plot.y2, 1u,
                       EGUI_COL(0x94, 0xA3, 0xB8));
    }
    /* Selection guide: darker line at the selected bucket X */
    if (s->selected_idx >= 0 && (uint32_t)s->selected_idx < mc) {
        int16_t sx = 0;
        if (s->type == (uint8_t)EGUI_CHART_BAR) {
            int32_t pw = (int32_t)plot.x2 - (int32_t)plot.x1 + 1;
            sx = (int16_t)(plot.x1 + (s->selected_idx * pw + pw / 2) / (int32_t)mc);
        } else {
            sx = chart_pt_x(plot, mc, (uint16_t)s->selected_idx);
        }
        egui_draw_line(buf, stride, tile, &pclip, sx, plot.y1, sx, plot.y2, 1u,
                       EGUI_COL(0x33, 0x41, 0x55));
    }

    /* Zero line: where bars/areas start. The effective range may be
     * fully positive or fully negative - in that case the range bound
     * plays the role of the zero reference. */
    int16_t zero_val = (emin > 0) ? emin : (emax < 0 ? emax : 0);
    int16_t base_y = chart_val_to_y(plot, emin, emax, zero_val);

    if (s->type == (uint8_t)EGUI_CHART_BAR) {
        uint8_t map[EGUI_CHART_MAX_SERIES];
        uint8_t ac = chart_active_series(s, map);
        for (uint8_t k = 0u; k < ac; k++) {
            const GuiChartSeries *ser = &s->series[map[k]];
            for (uint16_t j = 0u; j < ser->count; j++) {
                int16_t vy = chart_val_to_y(plot, emin, emax, ser->values[j]);
                GuiRect br;
                int16_t cx = 0;
                chart_bar_rect(plot, mc, j, k, ac, vy, base_y, &br, &cx);
                egui_draw_rect(buf, stride, tile, &pclip, br, ser->color);
                /* Selected bucket: marker ring at the bar tip */
                if (s->selected_idx == (int32_t)j) {
                    egui_draw_circle(buf, stride, tile, &pclip, cx, vy, 3, EGUI_COLOR_WHITE, true);
                    egui_draw_circle(buf, stride, tile, &pclip, cx, vy, 3, ser->color, false);
                }
            }
        }
    } else {
        if (s->type == (uint8_t)EGUI_CHART_AREA) {
            for (uint8_t si = 0u; si < EGUI_CHART_MAX_SERIES; si++) {
                const GuiChartSeries *ser = &s->series[si];
                if (!ser->active || !ser->values || ser->count == 0u) continue;
                GuiColor fill_c = chart_area_fill(ser->color, bg);
                if (ser->count == 1u) {
                    /* Single sample: just a vertical column */
                    int16_t x0 = chart_pt_x(plot, mc, 0u);
                    int16_t y0 = chart_val_to_y(plot, emin, emax, ser->values[0]);
                    GuiRect col_r = { x0, (y0 < base_y ? y0 : base_y), x0, (y0 > base_y ? y0 : base_y) };
                    egui_draw_rect(buf, stride, tile, &pclip, col_r, fill_c);
                } else {
                    for (uint16_t j = 0u; j + 1u < ser->count; j++) {
                        int16_t x0 = chart_pt_x(plot, mc, j);
                        int16_t x1 = chart_pt_x(plot, mc, (uint16_t)(j + 1u));
                        int16_t y0 = chart_val_to_y(plot, emin, emax, ser->values[j]);
                        int16_t y1 = chart_val_to_y(plot, emin, emax, ser->values[j + 1u]);
                        int16_t span = (int16_t)(x1 - x0);
                        /* Stop one pixel short of the next sample's column so
                         * adjacent segments do not double-paint that pixel */
                        int16_t end_x = x1;
                        if (j + 2u < ser->count) end_x = (int16_t)(x1 - 1);
                        if (end_x < x0) end_x = x0;
                        /* Per-pixel column fill: linear interpolation of the
                         * segment Y, clamped between the value and the
                         * zero line */
                        for (int16_t xx = x0; xx <= end_x; xx++) {
                            int16_t yy = y0;
                            if (span > 0) {
                                yy = (int16_t)(y0 + ((int32_t)(y1 - y0) * (xx - x0)) / span);
                            }
                            int16_t ry1 = (yy < base_y) ? yy : base_y;
                            int16_t ry2 = (yy > base_y) ? yy : base_y;
                            GuiRect col_r = { xx, ry1, xx, ry2 };
                            egui_draw_rect(buf, stride, tile, &pclip, col_r, fill_c);
                        }
                    }
                }
            }
        }

        /* Lines and point markers (skipped for BAR) */
        for (uint8_t si = 0u; si < EGUI_CHART_MAX_SERIES; si++) {
            const GuiChartSeries *ser = &s->series[si];
            if (!ser->active || !ser->values || ser->count == 0u) continue;
            if (s->type != (uint8_t)EGUI_CHART_SCATTER) {
                for (uint16_t j = 0u; j + 1u < ser->count; j++) {
                    int16_t x0 = chart_pt_x(plot, mc, j);
                    int16_t y0 = chart_val_to_y(plot, emin, emax, ser->values[j]);
                    int16_t x1 = chart_pt_x(plot, mc, (uint16_t)(j + 1u));
                    int16_t y1 = chart_val_to_y(plot, emin, emax, ser->values[j + 1u]);
                    egui_draw_line(buf, stride, tile, &pclip, x0, y0, x1, y1, 2u, ser->color);
                }
            }
            bool draw_pts = (s->type == (uint8_t)EGUI_CHART_SCATTER) ||
                            ((flags & EGUI_CHART_SHOW_POINTS) != 0u) ||
                            (ser->count == 1u);
            int16_t pr = (s->type == (uint8_t)EGUI_CHART_SCATTER) ? 3 : 2;
            for (uint16_t j = 0u; j < ser->count; j++) {
                int16_t px_pt = chart_pt_x(plot, mc, j);
                int16_t py_pt = chart_val_to_y(plot, emin, emax, ser->values[j]);
                if (draw_pts) {
                    egui_draw_circle(buf, stride, tile, &pclip, px_pt, py_pt, pr, ser->color, true);
                }
                if (s->selected_idx == (int32_t)j) {
                    egui_draw_circle(buf, stride, tile, &pclip, px_pt, py_pt, 4, ser->color, false);
                    egui_draw_circle(buf, stride, tile, &pclip, px_pt, py_pt, 2, EGUI_COLOR_WHITE, true);
                }
            }
        }
    }
    chart_paint_tooltip(ctx, buf, stride, tile, clip, n, st, s, plot, mc);
}

/* ----- public API ----- */

/*
 * egui_chart_configure - set the plot type, explicit Y range and display
 * flags in one call. `min_y`/`max_y` are only used when
 * EGUI_CHART_AUTO_RANGE is not set (or when they are valid, i.e.
 * max > min). Returns false when the slot cannot be obtained.
 */
bool egui_chart_configure(GuiCtx *ctx, GuiIdx idx, GuiChartType type,
                          int16_t min_y, int16_t max_y, uint8_t flags)
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return false;
    s->type = (uint8_t)type;
    s->min_y = min_y;
    s->max_y = max_y;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * egui_chart_set_series - install/replace the data of series
 * `series_idx` (0 .. EGUI_CHART_MAX_SERIES-1).
 *
 * `values` must outlive the chart; pass NULL to deactivate the series.
 * A 0 color selects the built-in palette color for that slot. When the
 * data set shrinks, the selection and hover are clamped into range
 * (selection to the last bucket, hover cleared).
 */
bool egui_chart_set_series(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                           const int16_t *values, uint16_t count, GuiColor color)
{
    if (series_idx >= EGUI_CHART_MAX_SERIES) return false;
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return false;
    s->series[series_idx].values = values;
    s->series[series_idx].count = values ? count : 0u;
    s->series[series_idx].color = color ? color : chart_default_series_col(series_idx);
    s->series[series_idx].active = (values != (const int16_t *)0 && count > 0u) ? 1u : 0u;
    uint16_t mc = chart_max_count(s);
    if (s->selected_idx >= (int32_t)mc) s->selected_idx = (mc > 0u) ? (int32_t)mc - 1 : -1;
    if (s->hover_idx >= (int32_t)mc) s->hover_idx = -1;
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * egui_chart_clear_series - deactivate one series and clamp the
 * selection when the data set shrank to nothing.
 */
void egui_chart_clear_series(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx)
{
    GuiChartSlot *s = find_chart_slot(ctx, idx);
    if (!s || series_idx >= EGUI_CHART_MAX_SERIES) return;
    s->series[series_idx].values = (const int16_t *)0;
    s->series[series_idx].count = 0u;
    s->series[series_idx].active = 0u;
    s->series[series_idx].name = (const char *)0;
    uint16_t mc = chart_max_count(s);
    if (s->hover_idx >= (int32_t)mc) s->hover_idx = -1;
    if (mc == 0u) {
        s->selected_idx = -1;
        s->hover_idx = -1;
    } else if (s->selected_idx >= (int32_t)mc) {
        s->selected_idx = (int32_t)mc - 1;
    }
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_chart_set_type - switch the plot type (LINE/BAR/AREA/SCATTER);
 * no-op when already that type.
 */
void egui_chart_set_type(GuiCtx *ctx, GuiIdx idx, GuiChartType type)
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return;
    if (s->type != (uint8_t)type) {
        s->type = (uint8_t)type;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * egui_chart_get_type - read the current plot type (default LINE when
 * the slot is unbound).
 */
GuiChartType egui_chart_get_type(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiChartSlot *s = find_chart_slot_c(ctx, idx);
    return s ? (GuiChartType)s->type : EGUI_CHART_LINE;
}

/*
 * egui_chart_set_range - override the explicit Y range; ignored by the
 * scaler when EGUI_CHART_AUTO_RANGE is set (or the range is inverted).
 */
void egui_chart_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_y, int16_t max_y)
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return;
    s->min_y = min_y;
    s->max_y = max_y;
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_chart_set_grid - set the grid resolution (number of horizontal
 * and vertical bands); 0 is coerced to 1.
 */
void egui_chart_set_grid(GuiCtx *ctx, GuiIdx idx, uint8_t grid_h, uint8_t grid_v)
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return;
    s->grid_h = (grid_h == 0u) ? 1u : grid_h;
    s->grid_v = (grid_v == 0u) ? 1u : grid_v;
    egui_invalidate_node(ctx, idx);
}

/*
 * egui_chart_set_flags / egui_chart_get_flags - read/write the display
 * flag byte (EGUI_CHART_SHOW_GRID, SHOW_POINTS, SHOW_AXES,
 * AUTO_RANGE). get_flags returns 0 when the slot is unbound.
 */
void egui_chart_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return;
    if (s->flags != flags) {
        s->flags = flags;
        egui_invalidate_node(ctx, idx);
    }
}

/** Return the active EGUI_CHART_* feature bitmask for a chart node, or 0 if unbound. */
uint8_t egui_chart_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiChartSlot *s = find_chart_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

/*
 * egui_chart_set_selected - set the selected data bucket. -1 clears it;
 * out-of-range values are clamped (or cleared when the chart has no
 * data).
 */
void egui_chart_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t point_idx)
{
    GuiChartSlot *s = find_chart_slot(ctx, idx);
    if (!s) return;
    uint16_t mc = chart_max_count(s);
    int32_t nv = point_idx;
    if (nv < 0 || mc == 0u) nv = -1;
    else if (nv >= (int32_t)mc) nv = (int32_t)mc - 1;
    if (s->selected_idx != nv) {
        s->selected_idx = nv;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * egui_chart_get_selected - read the selected data bucket (-1 when none
 * or when the slot is unbound).
 */
int32_t egui_chart_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiChartSlot *s = find_chart_slot_c(ctx, idx);
    return s ? s->selected_idx : -1;
}

/*
 * egui_chart_set_on_select - install the selection callback
 * (node, bucket_index, user); NULL clears it.
 */
void egui_chart_set_on_select(GuiCtx *ctx, GuiIdx idx,
                              void (*on_select)(GuiIdx node, uint16_t point_idx, void *user))
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (s) s->on_select = on_select;
}

/** Assign a legend label to series slot @p series_idx (NULL clears the label). */
void egui_chart_set_series_name(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx, const char *name)
{
    if (series_idx >= EGUI_CHART_MAX_SERIES) return;
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return;
    s->series[series_idx].name = name;
    egui_invalidate_node(ctx, idx);
}

/** Borrow an external array of @p count category labels for the chart X axis. */
void egui_chart_set_x_labels(GuiCtx *ctx, GuiIdx idx, const char *const *labels, uint16_t count)
{
    GuiChartSlot *s = ensure_chart_slot(ctx, idx);
    if (!s) return;
    s->x_labels = labels;
    s->x_label_count = labels ? count : 0u;
    egui_invalidate_node(ctx, idx);
}

#else
typedef int egui_disabled_tu_chart_t;
#endif /* EGUI_USE_CHART */
