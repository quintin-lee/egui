/*
 * egui_layout.c - single-axis, integer-only flexbox.
 *
 * Rules kept deliberately small (flex-wrap, flex-grow and multi-pass shrink are
 * out of scope, see the spec):
 *   - a parent decides each child's final size exactly once (child_size), and
 *     both the measuring and the placing pass use that same value;
 *   - `px` is taken as is, `%` multiplies against the parent's content box with
 *     an int32 intermediate, `auto` is the child's intrinsic content size
 *     (egui_measure), except on the cross axis under `align-items: stretch`;
 *   - `position: absolute` children leave the flow and sit at left/top inside
 *     the parent's box, painted after (on top of) their in-flow siblings.
 */
#include "core/egui_internal.h"

/* ------------------------------------------------------ overlay / helpers */

/**
 * True if `tag` belongs to an out-of-flow overlay component that the host
 * framework (not the flexbox) owns: modal dialogs, popovers, drawers. These
 * are skipped by every layout pass and hidden when the owning state is not
 * active.
 *
 * @param tag  Node tag constant.
 * @return     true for TAG_MODAL, TAG_POPOVER, TAG_DRAWER.
 */
static inline bool is_overlay_tag(uint8_t tag)
{
    return tag == TAG_MODAL || tag == TAG_POPOVER || tag == TAG_DRAWER;
}

/**
 * True if node `idx` is the currently open overlay of one of the three
 * overlay kinds (modal, popover, drawer). Used to decide whether an
 * overlay child participates in layout or must be hidden.
 *
 * @param ctx  Context holding the modal/popover/drawer state.
 * @param idx  Candidate overlay node.
 * @return     true iff that node owns the corresponding open overlay.
 */
static bool overlay_is_active(const GuiCtx *ctx, GuiIdx idx)
{
    return egui__modal_contains(ctx, idx)
#if EGUI_USE_POPOVER_DRAWER
           || (egui_popover_is_open(ctx) && ctx->popover.node == idx) ||
           (egui_drawer_is_open(ctx) && ctx->drawer.node == idx)
#endif
        ;
}

/**
 * Clamp `v` into the int16_t range [-32768, 32767].
 *
 * @param v  Any int32_t value (often a sum of many int16_t pieces).
 * @return   The clamped value.
 */
static int16_t clamp16(int32_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

/**
 * Compute `pct` percent of `base` with an int32 intermediate to avoid
 * 16-bit overflow, then clamp to int16_t.
 *
 * @param base  Reference size in px; negative values are treated as 0.
 * @param pct   Percentage in the range typically 0..100; negative values
 *              yield a negative result that the caller handles.
 * @return      base * pct / 100, clamped to int16_t range.
 */
static int16_t pct_of(int16_t base, int16_t pct)
{
    if (base < 0) base = 0;
    return clamp16((int32_t)base * (int32_t)pct / 100);
}

/**
 * True if a node with computed style `st` participates in the flexbox flow.
 * display:none and position:absolute both remove a node from the flow.
 *
 * @param st  Computed style of the node under test.
 * @return    true if in flow.
 */
static bool in_flow(const CssComputed *st)
{
    return st->display != 1 && st->position != POS_ABSOLUTE;
}

/**
 * True if the NUL-terminated string `s` contains at least one newline.
 * A NULL pointer is treated as "no newline" (no text at all).
 *
 * @param s  Text to inspect; may be NULL.
 * @return   true if any '\n' byte is present.
 */
static bool text_has_nl(const char *s)
{
    if (!s) return false;
    for (const char *p = s; *p; p++) {
        if (*p == '\n') return true;
    }
    return false;
}

/* ------------------------------------------------------------ measuring */

/**
 * Measure the final border-box size of node `idx` in px.
 *
 * Resolves the computed style of the node, computes the available content
 * width (from `known_w` if supplied, or from the style's own `px` width),
 * then measures text content, applies per-tag minimums, and sums
 * in-flow children along the main axis. The result includes padding
 * and border (border-box model).
 *
 * @param ctx      Context; provides node table, font metrics, and the
 *                 style resolver.
 * @param idx     Node index to measure.
 * @param known_w  Width the parent will give this node (px), or -1 for
 *                 "the parent does not constrain us". -1 is typical for
 *                 the top-level measure call; positive values flow from
 *                 a parent that has decided its own size.
 * @param w        Out: measured border-box width in px (clamped int16_t).
 * @param h        Out: measured border-box height in px (clamped int16_t).
 *
 * Side effects: none (pure measurement).
 *
 * Note: the function recurses for children, so the stack depth equals the
 * node tree depth. Children with a `px` width override the measured value;
 * percentage children count 0 during measurement because the parent's own
 * size is not yet known.
 */
typedef bool (*LayoutMeasureFn)(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                                int16_t avail_w, int32_t *cw, int32_t *ch);

typedef struct {
    int16_t min_w;
    int16_t min_h;
    LayoutMeasureFn fn;
} LayoutTagSpec;

/**
 * Intrinsic size callback for single-line text input controls.
 * Enforces minimum editable width (`120` desktop / `96` MCU) and font line height.
 */
static bool measure_input(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                          int32_t *cw, int32_t *ch)
{
    (void)idx;
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int32_t min_w = EGUI_DESKTOP ? 120 : 96;
    if (*ch < lh) *ch = lh;
    if (*cw < min_w) *cw = min_w;
    return false;
}

/**
 * Intrinsic size callback for checkbox and radio buttons.
 * Prepends square/circle indicator width plus 8px label gap to measured label text.
 */
static bool measure_check_radio(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                                int16_t avail_w, int32_t *cw, int32_t *ch)
{
    (void)idx;
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t ind = (lh >= 16) ? 18 : 14;
    *cw = ind + (*cw > 0 ? 8 + *cw : 0);
    if (*ch < ind) *ch = ind;
    return false;
}

/**
 * Intrinsic size callback for toggle switches (`38x20` desktop / `28x16` MCU track + label).
 */
static bool measure_switch(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                           int32_t *cw, int32_t *ch)
{
    (void)idx;
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t sw = (lh >= 16) ? 38 : 28;
    int16_t sh = (lh >= 16) ? 20 : 16;
    *cw = sw + (*cw > 0 ? 8 + *cw : 0);
    if (*ch < sh) *ch = sh;
    return false;
}

/**
 * Intrinsic size callback for select dropdowns (`TAG_SELECT`).
 * Measures the selected option label, reserves 24px for the chevron indicator, and clamps
 * to a minimum width of 72px before chevron.
 */
static bool measure_select(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                           int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    for (uint16_t i = 0; i < EGUI_MAX_SELECTS; i++) {
        if (ctx->selects[i].node == idx && ctx->selects[i].options &&
            ctx->selects[i].selected < ctx->selects[i].count) {
            int16_t ow = 0, oh = 0;
            egui_measure_text(ctx, ctx->selects[i].options[ctx->selects[i].selected], st->font_size,
                              &ow, &oh);
            if (ow > *cw) *cw = ow;
            if (oh > *ch) *ch = oh;
            break;
        }
    }
    if (*cw < 72) *cw = 72;
    *cw += 24;
    if (*ch < lh) *ch = lh;
    return false;
}

/**
 * Intrinsic size callback for bitmap images (`TAG_IMAGE`), reporting native image dimensions.
 */
static bool measure_image(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                          int32_t *cw, int32_t *ch)
{
    (void)st;
    (void)avail_w;
    const GuiImage *img = egui_image_get(ctx, idx);
    if (img) {
        *cw = (int32_t)img->w;
        *ch = (int32_t)img->h;
    }
    return false;
}

#if EGUI_USE_TABS
/**
 * Intrinsic size callback for horizontal or vertical tab bars (`TAG_TABS`),
 * summing tab labels plus per-tab padding and optional close-button widths.
 */
static bool measure_tabs(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                         int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t pad_tab = EGUI_DESKTOP ? 24 : 14;
    uint8_t tflags = egui_tabs_get_flags(ctx, idx);
    bool is_vert = (tflags & EGUI_TABS_VERTICAL) != 0u;
    int16_t close_w = (tflags & EGUI_TABS_CLOSABLE) ? (EGUI_DESKTOP ? 18 : 14) : 0;
    int32_t sum_w = 0, max_w = 0, sum_h = 0;
    for (uint16_t i = 0; i < EGUI_MAX_TABS; i++) {
        if (ctx->tabs[i].node == idx) {
            for (uint16_t t = 0; t < ctx->tabs[i].count; t++) {
                int16_t tw = 0, th = 0;
                if (ctx->tabs[i].labels && ctx->tabs[i].labels[t]) {
                    egui_measure_text(ctx, ctx->tabs[i].labels[t], st->font_size, &tw, &th);
                }
                int32_t w_item = (int32_t)tw + pad_tab + close_w;
                sum_w += w_item;
                if (w_item > max_w) max_w = w_item;
                int16_t ih = (int16_t)(lh + 12);
                int16_t min_ih = EGUI_LAYOUT_CTRL_MIN_H;
                if (ih < min_ih) ih = min_ih;
                sum_h += ih;
                if (th > *ch) *ch = th;
            }
            break;
        }
    }
    if (is_vert) {
        int32_t min_w = EGUI_DESKTOP ? 100 : 80;
        int32_t min_h = EGUI_DESKTOP ? 96 : 68;
        *cw = (max_w > min_w) ? max_w : min_w;
        *ch = (sum_h > min_h) ? sum_h : min_h;
    } else {
        int32_t min_w = EGUI_DESKTOP ? 160 : 120;
        *cw = (sum_w > min_w) ? sum_w : min_w;
        int32_t want_h = (int32_t)lh + (EGUI_DESKTOP ? 14 : 10);
        int32_t min_h = EGUI_DESKTOP ? 34 : 24;
        if (want_h < min_h) want_h = min_h;
        if (*ch < want_h) *ch = want_h;
    }
    return false;
}
#endif

/**
 * Intrinsic size callback for numeric spinboxes (`TAG_SPINBOX`).
 */
static bool measure_spinbox(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                            int32_t *cw, int32_t *ch)
{
    (void)idx;
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int32_t min_w = EGUI_DESKTOP ? 116 : 96;
    int32_t min_h = EGUI_DESKTOP ? 30 : 24;
    if (*cw < min_w) *cw = min_w;
    if (*ch < (int32_t)lh + 10) *ch = (int32_t)lh + 10;
    if (*ch < min_h) *ch = min_h;
    return false;
}

#if EGUI_USE_MENU
/**
 * Intrinsic size callback for horizontal menu bars (`TAG_MENUBAR`), totaling top-level menu labels.
 */
static bool measure_menubar(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                            int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int32_t sum_w = 0;
    for (uint16_t i = 0; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) {
            for (uint16_t m = 0; m < ctx->menubars[i].count; m++) {
                int16_t tw = 0, th = 0;
                if (ctx->menubars[i].menus && ctx->menubars[i].menus[m].label) {
                    egui_measure_text(ctx, ctx->menubars[i].menus[m].label, st->font_size, &tw,
                                      &th);
                }
                sum_w += (int32_t)tw + (EGUI_DESKTOP ? 20 : 14);
                if (th > *ch) *ch = th;
            }
            break;
        }
    }
    int32_t min_w = EGUI_DESKTOP ? 160 : 120;
    *cw = (sum_w > min_w) ? sum_w : min_w;
    int32_t want_h = (int32_t)lh + (EGUI_DESKTOP ? 10 : 8);
    int32_t min_h = EGUI_LAYOUT_CTRL_MIN_H;
    if (want_h < min_h) want_h = min_h;
    if (*ch < want_h) *ch = want_h;
    return false;
}
#endif

#if EGUI_USE_ACCORDION
/**
 * Intrinsic size callback for `TAG_ACCORDION`; delegates to widget measure and returns true
 * so flex children are not re-measured via the generic container pass.
 */
static bool measure_accordion(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                              int32_t *cw, int32_t *ch)
{
    egui__accordion_measure(ctx, idx, st, avail_w, cw, ch);
    return true;
}
#endif

#if EGUI_USE_TEXTAREA
/**
 * Intrinsic size callback for multi-line `TAG_TEXTAREA`, enforcing default minimum dimensions
 * when content is smaller or unbound.
 */
static bool measure_textarea(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                             int32_t *cw, int32_t *ch)
{
    if (egui__textarea_measure(ctx, idx, st, avail_w, cw, ch)) return true;
    int32_t min_w = EGUI_DESKTOP ? 220 : 140;
    int32_t min_h = EGUI_DESKTOP ? 100 : 64;
    if (*cw < min_w) *cw = min_w;
    if (*ch < min_h) *ch = min_h;
    return false;
}
#endif

#if EGUI_USE_PAGEVIEW
/**
 * Intrinsic size callback for `TAG_PAGEVIEW` carousel container (handled widget-internally).
 */
static bool measure_pageview(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                             int32_t *cw, int32_t *ch)
{
    egui__pageview_measure(ctx, idx, st, avail_w, cw, ch);
    return true;
}
#endif

#if EGUI_USE_ROLLER
/**
 * Intrinsic size callback for wheel-style `TAG_ROLLER` picker.
 */
static bool measure_roller(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                           int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int32_t rw = 0, rh = 0;
    egui__roller_measure(ctx, idx, st, &rw, &rh);
    if (*cw < rw) *cw = rw;
    if (*ch < rh) *ch = rh;
    return false;
}
#endif

#if EGUI_USE_NAV
/** Intrinsic size callback for `TAG_SEGMENTED` pill control. */
static bool measure_segmented(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                              int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int32_t sw = 0, sh = 0;
    egui__segmented_measure(ctx, idx, st, &sw, &sh);
    if (*cw < sw) *cw = sw;
    if (*ch < sh) *ch = sh;
    return false;
}

/** Intrinsic size callback for `TAG_CHIP` tag/pill badge. */
static bool measure_chip(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                         int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int32_t sw = 0, sh = 0;
    egui__chip_measure(ctx, idx, st, &sw, &sh);
    if (*cw < sw) *cw = sw;
    if (*ch < sh) *ch = sh;
    return false;
}

/** Intrinsic size callback for `TAG_BREADCRUMB` path trail. */
static bool measure_breadcrumb(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                               int16_t avail_w, int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int32_t sw = 0, sh = 0;
    egui__breadcrumb_measure(ctx, idx, st, &sw, &sh);
    if (*cw < sw) *cw = sw;
    if (*ch < sh) *ch = sh;
    return false;
}

/** Intrinsic size callback for `TAG_PAGINATION` bar. */
static bool measure_pagination(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                               int16_t avail_w, int32_t *cw, int32_t *ch)
{
    (void)avail_w;
    int32_t sw = 0, sh = 0;
    egui__pagination_measure(ctx, idx, st, &sw, &sh);
    if (*cw < sw) *cw = sw;
    if (*ch < sh) *ch = sh;
    return false;
}
#endif

#if EGUI_USE_RICHTEXT
/** Intrinsic size callback for styled `TAG_RICHTEXT` wrapping within `avail_w`. */
static bool measure_richtext(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                             int32_t *cw, int32_t *ch)
{
    int32_t rw = 0, rh = 0;
    egui__richtext_measure(ctx, idx, st, avail_w, &rw, &rh);
    if (*cw < rw) *cw = rw;
    if (*ch < rh) *ch = rh;
    return false;
}
#endif

#if EGUI_USE_CUSTOM_WIDGETS
/** Intrinsic size callback delegating `TAG_CUSTOM` measurement to user ops->measure. */
static bool measure_custom(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t avail_w,
                           int32_t *cw, int32_t *ch)
{
    egui__custom_measure(ctx, idx, st, avail_w, cw, ch);
    return false;
}
#endif

/* O(1) intrinsic-size spec table indexed by GuiTag. */
static const LayoutTagSpec k_layout_specs[TAG_CUSTOM + 1u] = {
    [TAG_INPUT] = {0, 0, measure_input},
    [TAG_CHECKBOX] = {0, 0, measure_check_radio},
    [TAG_RADIO] = {0, 0, measure_check_radio},
    [TAG_SWITCH] = {0, 0, measure_switch},
    [TAG_PROGRESS] = {120, 10, (LayoutMeasureFn)0},
    [TAG_SLIDER] = {140, 22, (LayoutMeasureFn)0},
    [TAG_SELECT] = {0, 0, measure_select},
    [TAG_DIVIDER] = {1, 1, (LayoutMeasureFn)0},
    [TAG_IMAGE] = {0, 0, measure_image},
#if EGUI_USE_TABS
    [TAG_TABS] = {0, 0, measure_tabs},
#endif
    [TAG_SPINBOX] = {0, 0, measure_spinbox},
    [TAG_CANVAS] = {120, 80, (LayoutMeasureFn)0},
    [TAG_SPINNER] = {EGUI_DESKTOP ? 28 : 24, EGUI_DESKTOP ? 28 : 24, (LayoutMeasureFn)0},
    [TAG_LIST] = {EGUI_DESKTOP ? 240 : 160, EGUI_DESKTOP ? 160 : 100, (LayoutMeasureFn)0},
#if EGUI_USE_MENU
    [TAG_MENUBAR] = {0, 0, measure_menubar},
#endif
    [TAG_SPLITTER] = {EGUI_DESKTOP ? 200 : 140, EGUI_DESKTOP ? 120 : 80, (LayoutMeasureFn)0},
#if EGUI_USE_ACCORDION
    [TAG_ACCORDION] = {0, 0, measure_accordion},
#endif
    [TAG_TREE] = {EGUI_DESKTOP ? 220 : 150, EGUI_DESKTOP ? 160 : 100, (LayoutMeasureFn)0},
#if EGUI_USE_TEXTAREA
    [TAG_TEXTAREA] = {0, 0, measure_textarea},
#endif
    [TAG_KEYBOARD] = {EGUI_DESKTOP ? 320 : 220, EGUI_DESKTOP ? 160 : 108, (LayoutMeasureFn)0},
#if EGUI_USE_ROLLER
    [TAG_ROLLER] = {0, 0, measure_roller},
#endif
#if EGUI_USE_PAGEVIEW
    [TAG_PAGEVIEW] = {0, 0, measure_pageview},
#endif
    [TAG_ARC] = {EGUI_DESKTOP ? 88 : 68, EGUI_DESKTOP ? 88 : 68, (LayoutMeasureFn)0},
    [TAG_LED] = {EGUI_DESKTOP ? 18 : 14, EGUI_DESKTOP ? 18 : 14, (LayoutMeasureFn)0},
    [TAG_CHART] = {EGUI_DESKTOP ? 260 : 180, EGUI_DESKTOP ? 160 : 110, (LayoutMeasureFn)0},
    [TAG_GAUGE] = {EGUI_DESKTOP ? 140 : 100, EGUI_DESKTOP ? 140 : 100, (LayoutMeasureFn)0},
    [TAG_COMBOBOX] = {EGUI_DESKTOP ? 180 : 130, EGUI_DESKTOP ? 32 : 26, (LayoutMeasureFn)0},
    [TAG_DATEPICKER] = {EGUI_DESKTOP ? 238 : 182, EGUI_DESKTOP ? 210 : 156, (LayoutMeasureFn)0},
    [TAG_COLORPICKER] = {EGUI_DESKTOP ? 200 : 150, EGUI_DESKTOP ? 190 : 146, (LayoutMeasureFn)0},
#if EGUI_USE_NAV
    [TAG_SEGMENTED] = {0, 0, measure_segmented},
    [TAG_CHIP] = {0, 0, measure_chip},
    [TAG_BREADCRUMB] = {0, 0, measure_breadcrumb},
    [TAG_PAGINATION] = {0, 0, measure_pagination},
#endif
    [TAG_GRIDVIEW] = {EGUI_DESKTOP ? 260 : 180, EGUI_DESKTOP ? 180 : 120, (LayoutMeasureFn)0},
#if EGUI_USE_RICHTEXT
    [TAG_RICHTEXT] = {0, 0, measure_richtext},
#endif
    [TAG_DOCVIEW] = {EGUI_DESKTOP ? 320 : 180, EGUI_DESKTOP ? 200 : 120, (LayoutMeasureFn)0},
#if EGUI_USE_CUSTOM_WIDGETS
    [TAG_CUSTOM] = {0, 0, measure_custom},
#endif
};

EGUI_STATIC_ASSERT(TAG_CUSTOM + 1u == TAG_COUNT, "TAG_CUSTOM must remain the last tag or update "
                                                 "k_layout_specs");
EGUI_STATIC_ASSERT(sizeof(k_layout_specs) / sizeof(k_layout_specs[0]) == TAG_COUNT, "k_layout_"
                                                                                    "specs size "
                                                                                    "must match "
                                                                                    "TAG_COUNT");

/**
 * Measure total border-box `(w, h)` of node `idx` under an optional `known_w` width constraint.
 * Combines text/icon measurement, tag-specific `k_layout_specs` intrinsic sizing, and recursive
 * flex container child measurement (in-flow row/column/wrap), then applies CSS `UNIT_PX` /
 * `min-width` / `max-width` bounds.
 * @param ctx      Context owning nodes and fonts.
 * @param idx      Target node index.
 * @param known_w  Known outer box width in pixels if constrained by parent, or `-1` if free.
 * @param w, h     Outputs receiving computed pixel width and height.
 */
static void measure_with_width(const GuiCtx *ctx, GuiIdx idx, int16_t known_w, int16_t *w,
                               int16_t *h)
{
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);

    /* frame_x / frame_y = total padding + border on both sides of content box */
    int32_t frame_x = 2 * ((int32_t)st.pad_x + st.border_w);
    int32_t frame_y = 2 * ((int32_t)st.pad + st.border_w);
    /* avail_w is the content width available to text/children, or -1.
     * known_w >= 0: parent gave us an explicit width.
     * UNIT_PX: the style pins the width.
     * Otherwise -1: no constraint, text measures naturally. */
    int16_t avail_w = -1;
    if (known_w >= 0) {
        int32_t aw = (int32_t)known_w - frame_x;
        avail_w = (aw > 0) ? clamp16(aw) : 0;
    } else if (st.w_unit == UNIT_PX) {
        int32_t aw = (int32_t)st.w - frame_x;
        avail_w = (aw > 0) ? clamp16(aw) : 0;
    } else if (st.w_unit == UNIT_AUTO && st.max_w_unit == UNIT_PX && st.max_w > 0) {
        int32_t aw = (int32_t)st.max_w - frame_x;
        avail_w = (aw > 0) ? clamp16(aw) : 0;
    }

    int32_t cw = 0, ch = 0;
    if (n->text) {
        int16_t tw = 0, th = 0;
        if (st.white_space == WHITE_SPACE_NORMAL || text_has_nl(n->text)) {
            int16_t wrap_w = (avail_w > 0) ? avail_w : 32767;
            egui_measure_text_wrapped(ctx, n->text, st.font_size, wrap_w, &tw, &th);
        } else {
            egui_measure_text(ctx, n->text, st.font_size, &tw, &th);
        }
        cw = tw;
        ch = th;
    }
#if EGUI_DESKTOP
    if (n->icon != EGUI_ICON_NONE) {
        cw += (cw > 0) ? 18 : 16;
        if (ch < 16) ch = 16;
    }
#endif
    /* Per-tag minimums and intrinsic measurement via O(1) spec table. */
    if (n->tag <= TAG_CUSTOM) {
        const LayoutTagSpec *spec = &k_layout_specs[n->tag];
        if (spec->fn && spec->fn(ctx, idx, &st, avail_w, &cw, &ch)) {
            int32_t out_w = cw + frame_x;
            if (st.max_w_unit == UNIT_PX && st.max_w >= 0 && out_w > st.max_w) out_w = st.max_w;
            if (st.min_w_unit == UNIT_PX && st.min_w >= 0 && out_w < st.min_w) out_w = st.min_w;
            *w = clamp16(out_w);
            *h = clamp16(ch + frame_y);
            return;
        }
        if (cw < spec->min_w) cw = spec->min_w;
        if (ch < spec->min_h) ch = spec->min_h;
    }

    /* in-flow children: sum along the main axis, max across it. Percentages
     * have no base while the parent itself is being measured, so they count 0.
     *
     * For wrapped rows (do_wrap), children are grouped into lines; each line
     * contributes its max main-axis extent to `max_main` and its cross extent
     * plus the inter-line gap to `total_cross`. The final width is the widest
     * line, the final height is the sum of all lines. */
    bool is_row = (st.flex_dir == FLEX_ROW);
    bool do_wrap = (st.flex_wrap == FLEX_WRAP && is_row && avail_w > 0);
    int32_t main = 0, cross = 0;
    int32_t line_main = 0, line_cross = 0, max_main = 0, total_cross = 0;
    int cnt = 0, line_cnt = 0;
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        const GuiNode *cn = &ctx->nodes[c];
        if (is_overlay_tag(cn->tag)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, cn, &cst);
        if (!in_flow(&cst)) continue;
        int16_t mw = 0, mh = 0;
        if (cn->reserved & EGUI_SIZE_PINNED) {
            /* the application has pinned this node's size; use it verbatim */
            mw = cn->w;
            mh = cn->h;
        } else {
            int16_t c_known_w = -1;
            if (cst.w_unit == UNIT_PX)
                c_known_w = cst.w;
            else if (cst.w_unit == UNIT_PCT && avail_w >= 0)
                c_known_w = pct_of(avail_w, cst.w);
            else if (cst.w_unit == UNIT_AUTO && !is_row && st.align == ALIGN_STRETCH &&
                     avail_w >= 0) {
                /* stretch in a column: the child's width is the available
                 * content width minus its horizontal margins */
                int32_t sw_c = (int32_t)avail_w - cst.margin_x * 2;
                c_known_w = (sw_c > 0) ? clamp16(sw_c) : 0;
            }
            /* only recurse if the child's size is not fully pinned in px */
            if (cst.w_unit != UNIT_PX || cst.h_unit != UNIT_PX) {
                measure_with_width(ctx, c, c_known_w, &mw, &mh);
            }
            /* px dimensions override the measured value; pct resolves against
             * avail_w when wrapping a row so line breaks match final layout. */
            if (cst.w_unit == UNIT_PX) {
                mw = cst.w;
            } else if (cst.w_unit == UNIT_PCT) {
                if (do_wrap && avail_w >= 0) {
                    int16_t pw = pct_of(avail_w, cst.w);
                    if (cst.max_w > 0) {
                        int16_t max_cw =
                            (cst.max_w_unit == UNIT_PCT) ? pct_of(avail_w, cst.max_w) : cst.max_w;
                        if (max_cw >= 0 && pw > max_cw) pw = max_cw;
                    }
                    if (cst.min_w > 0) {
                        int16_t min_cw =
                            (cst.min_w_unit == UNIT_PCT) ? pct_of(avail_w, cst.min_w) : cst.min_w;
                        if (min_cw > 0 && pw < min_cw) pw = min_cw;
                    }
                    mw = pw;
                } else {
                    mw = 0;
                }
            }
            if (cst.h_unit == UNIT_PX)
                mh = cst.h;
            else if (cst.h_unit == UNIT_PCT)
                mh = 0;
        }
        /* cm/cc: main/cross extent including the child's axis margins */
        int32_t cm = is_row ? ((int32_t)mw + cst.margin_x * 2) : ((int32_t)mh + cst.margin * 2);
        int32_t cc = is_row ? ((int32_t)mh + cst.margin * 2) : ((int32_t)mw + cst.margin_x * 2);
        if (do_wrap) {
            /* start a new line if this child would exceed the available width */
            if (line_cnt > 0 && line_main + st.gap + cm > avail_w) {
                total_cross += line_cross + st.gap;
                if (line_main > max_main) max_main = line_main;
                line_main = 0;
                line_cross = 0;
                line_cnt = 0;
            }
            if (line_cnt > 0) line_main += st.gap;
            line_main += cm;
            if (cc > line_cross) line_cross = cc;
            line_cnt++;
        } else {
            main += cm;
            if (cc > cross) cross = cc;
            cnt++;
        }
    }
    int32_t kids_w = 0, kids_h = 0;
    if (do_wrap) {
        /* flush the last line's contribution */
        if (line_cnt > 0) {
            total_cross += line_cross;
            if (line_main > max_main) max_main = line_main;
        }
        kids_w = max_main;
        kids_h = total_cross;
    } else {
        if (cnt > 1) main += (int32_t)st.gap * (cnt - 1);
        kids_w = is_row ? main : cross;
        kids_h = is_row ? cross : main;
    }
    /* children can be larger than the node's own text content */
    if (kids_w > cw) cw = kids_w;
    if (kids_h > ch) ch = kids_h;

    /* add the frame (padding + border on both sides) to get border-box size */
    int16_t out_w = clamp16(cw + frame_x);
    if (st.max_w > 0 && st.max_w_unit == UNIT_PX && out_w > st.max_w) out_w = st.max_w;
    if (st.min_w > 0 && st.min_w_unit == UNIT_PX && out_w < st.min_w) out_w = st.min_w;
    *w = out_w;
    *h = clamp16(ch + frame_y);
}

/**
 * Internal entry point for measuring a node with a known parent-given width.
 *
 * @param ctx      Context.
 * @param idx     Node index.
 * @param known_w  Parent-constrained width in px, or -1 for unconstrained.
 * @param w        Out: border-box width.
 * @param h        Out: border-box height.
 *
 * Thin wrapper around the static `measure_with_width` so the component
 * subsystems can call it through the internal API.
 */
void egui__measure_with_width(const GuiCtx *ctx, GuiIdx idx, int16_t known_w, int16_t *w,
                              int16_t *h)
{
    measure_with_width(ctx, idx, known_w, w, h);
}

/**
 * Measure a node with no parent width constraint (the intrinsic content
 * size). Equivalent to `egui__measure_with_width(ctx, idx, -1, ...)`.
 *
 * @param ctx  Context.
 * @param idx  Node index.
 * @param w    Out: border-box width.
 * @param h    Out: border-box height.
 */
void egui_measure(const GuiCtx *ctx, GuiIdx idx, int16_t *w, int16_t *h)
{
    if (w) *w = 0;
    if (h) *h = 0;
    if (!ctx || !egui__node_alive(ctx, idx)) return;
    int16_t mw = 0, mh = 0;
    measure_with_width(ctx, idx, -1, &mw, &mh);
    if (w) *w = mw;
    if (h) *h = mh;
}

/**
 * Decide the final border-box size of child `c` inside a parent whose
 * content box is inner_w x inner_h.
 *
 * This is the single source of truth for child sizing: both the measuring
 * pass (when a parent recurses into children) and the placing pass call
 * this, so a child is sized exactly once with the same inputs.
 *
 * Sizing rules (in priority order):
 *   1. EGUI_SIZE_PINNED: the application owns the size; return cn->w/h.
 *   2. UNIT_PX: the style pins the dimension; use the px value.
 *   3. UNIT_PCT: percentage of the parent's content box via `pct_of`.
 *   4. UNIT_AUTO + ALIGN_STRETCH on the cross axis: fill the parent's
 *      content axis minus the child's margins.
 *   5. UNIT_AUTO: the intrinsic measured size (`measure_with_width`).
 *
 * @param ctx      Context.
 * @param c        Child node index.
 * @param cst      Pre-resolved computed style of the child.
 * @param inner_w  Parent content-box width (px, already excludes pad/border).
 * @param inner_h  Parent content-box height.
 * @param is_row   true for a row-direction parent (main axis = horizontal).
 * @param align    Parent's align-items value (ALIGN_START or ALIGN_STRETCH).
 * @param cw       Out: final child border-box width.
 * @param ch       Out: final child border-box height.
 *
 * Side effects: none. Output is clamped to a minimum of 0 on both axes.
 */
static void child_size(const GuiCtx *ctx, GuiIdx c, const CssComputed *cst, int16_t inner_w,
                       int16_t inner_h, bool is_row, uint8_t align, int16_t *cw, int16_t *ch)
{
    const GuiNode *cn = &ctx->nodes[c];
    if (cn->reserved & EGUI_SIZE_PINNED) { /* the app owns this size */
        *cw = cn->w;
        *ch = cn->h;
        return;
    }
    /* known_cw: the width to feed `measure_with_width` when the child's
     * size is not fully pinned. Percentages resolve against the parent's
     * content box; stretch fills the remaining cross space. */
    int16_t max_cw = -1, min_cw = 0;
    if (cst->max_w > 0) {
        max_cw = (cst->max_w_unit == UNIT_PCT) ? pct_of(inner_w, cst->max_w) : cst->max_w;
        if (max_cw < 0) max_cw = 0;
    }
    if (cst->min_w > 0) {
        min_cw = (cst->min_w_unit == UNIT_PCT) ? pct_of(inner_w, cst->min_w) : cst->min_w;
        if (min_cw < 0) min_cw = 0;
    }

    int16_t known_cw = -1;
    if (cst->w_unit == UNIT_PX)
        known_cw = cst->w;
    else if (cst->w_unit == UNIT_PCT)
        known_cw = pct_of(inner_w, cst->w);
    else if (!is_row && align == ALIGN_STRETCH) {
        int32_t sw_c = (int32_t)inner_w - cst->margin_x * 2;
        known_cw = (sw_c > 0) ? clamp16(sw_c) : 0;
    }
    if (known_cw >= 0) {
        if (max_cw >= 0 && known_cw > max_cw) known_cw = max_cw;
        if (known_cw < min_cw) known_cw = min_cw;
    } else if (cst->w_unit == UNIT_AUTO && max_cw >= 0) {
        known_cw = max_cw;
    }

    /* only measure if at least one axis is still auto-sized */
    int16_t mw = 0, mh = 0;
    if (cst->w_unit == UNIT_AUTO || cst->h_unit == UNIT_AUTO) {
        measure_with_width(ctx, c, known_cw, &mw, &mh);
    }

    /* resolve each axis independently; a negative result (e.g. a huge
     * percentage of a small box) is clamped to 0 below */
    if (cst->w_unit == UNIT_PX)
        *cw = cst->w;
    else if (cst->w_unit == UNIT_PCT)
        *cw = pct_of(inner_w, cst->w);
    else
        *cw = (!is_row && align == ALIGN_STRETCH) ? (int16_t)(inner_w - cst->margin_x * 2) : mw;
    if (max_cw >= 0 && *cw > max_cw) *cw = max_cw;
    if (*cw < min_cw) *cw = min_cw;
    if (cst->h_unit == UNIT_PX)
        *ch = cst->h;
    else if (cst->h_unit == UNIT_PCT)
        *ch = pct_of(inner_h, cst->h);
    else
        *ch = (is_row && align == ALIGN_STRETCH) ? (int16_t)(inner_h - cst->margin * 2) : mh;

    if (*cw < 0) *cw = 0;
    if (*ch < 0) *ch = 0;
}

/* ------------------------------------------------------------- placement */

/**
 * Zero the size of a subtree so its descendants are not painted.
 *
 * Pinned nodes keep their application-owned size; every other node in the
 * subtree gets w = h = 0. Recurses depth-first; stack depth = tree depth.
 *
 * @param ctx  Context owning the node table.
 * @param idx  Root of the subtree to hide.
 *
 * Side effects: writes n->w / n->h for every non-pinned node under idx.
 */
static void hide_subtree(GuiCtx *ctx, GuiIdx idx)
{
    GuiNode *n = &ctx->nodes[idx];
    if (!(n->reserved & EGUI_SIZE_PINNED)) {
        n->w = 0;
        n->h = 0;
    }
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        hide_subtree(ctx, c);
    }
}

/* forward decl for wrap helper */
static void layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h);

/**
 * Internal API: hide the subtree rooted at `idx` (see `hide_subtree`).
 *
 * @param ctx  Context.
 * @param idx  Subtree root.
 */
void egui__hide_subtree(GuiCtx *ctx, GuiIdx idx)
{
    hide_subtree(ctx, idx);
}

/**
 * Internal API: place node `idx` at (x, y) with final size w x h and
 * lay out its children, re-entering the internal `layout_node`.
 *
 * @param ctx  Context.
 * @param idx  Node index.
 * @param x    Target top-left corner.
 * @param y    Target top-left corner.
 * @param w    Final border-box width (px).
 * @param h    Final border-box height (px).
 *
 * Side effects: writes the position/size of idx and all descendants.
 */
void egui__layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h)
{
    layout_node(ctx, idx, x, y, w, h);
}

/**
 * Scan one line of a wrapped flex row starting at `start`.
 *
 * Walks siblings from `start`, sizing each with `child_size` (passing
 * ALIGN_START because line extents are computed before justify/align are
 * applied). A child that would exceed `main_avail` when the inter-child
 * gap is added ends the line; the caller continues from the returned index.
 * Grow weights are accumulated for the free-space distribution pass.
 *
 * @param ctx        Context.
 * @param start      First candidate child (line head).
 * @param inner_w    Parent content-box width; the base for percentage sizes.
 * @param inner_h    Parent content-box height.
 * @param is_row     true for a horizontal main axis.
 * @param gap        Parent's flex gap in px, added between children.
 * @param main_avail Available main-axis extent of this line (px).
 * @param out_main   Out: total main-axis extent of the line, gaps included.
 * @param out_cross  Out: largest cross-axis extent of any child in the line.
 * @param out_total_grow Out: sum of flex_grow weights of unpinned children.
 * @param out_last_grow  Out: index of the last grow child, or EGUI_NULL_IDX.
 * @param out_cnt    Out: number of children on the line.
 * @return            Index of the first child NOT on the line, or EGUI_NULL_IDX
 *                    if all remaining siblings fit.
 *
 * Side effects: none.
 */
static GuiIdx scan_wrap_line(const GuiCtx *ctx, GuiIdx start, int16_t inner_w, int16_t inner_h,
                             bool is_row, uint8_t gap, int16_t main_avail, int32_t *out_main,
                             int32_t *out_cross, int32_t *out_total_grow, GuiIdx *out_last_grow,
                             int16_t *out_cnt)
{
    int32_t line_main = 0, line_cross = 0, total_grow = 0;
    GuiIdx last_grow = EGUI_NULL_IDX;
    int16_t cnt = 0;
    GuiIdx c = start;
    for (; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (!in_flow(&cst)) continue;
        int16_t cw = 0, ch = 0;
        child_size(ctx, c, &cst, inner_w, inner_h, is_row, ALIGN_START, &cw, &ch);
        int32_t cm = is_row ? ((int32_t)cw + cst.margin_x * 2) : ((int32_t)ch + cst.margin * 2);
        int32_t cc = is_row ? ((int32_t)ch + cst.margin * 2) : ((int32_t)cw + cst.margin_x * 2);
        /* line break: the next child would not fit on this line */
        if (cnt > 0 && line_main + gap + cm > main_avail) break;
        if (cnt > 0) line_main += gap;
        line_main += cm;
        if (cc > line_cross) line_cross = cc;
        if (cst.flex_grow > 0 && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
            total_grow += cst.flex_grow;
            last_grow = c;
        }
        cnt++;
    }
    *out_main = line_main;
    *out_cross = line_cross;
    *out_total_grow = total_grow;
    *out_last_grow = last_grow;
    *out_cnt = cnt;
    return c;
}

/**
 * Lay out the in-flow children of a wrapped flex container (`idx`).
 *
 * Three sub-passes:
 *   1. Hide overlay children that are not active, and any child with
 *      display:none.
 *   2. (Desktop profile) Pre-scan every line to compute the total
 *      content extent, update n->content_w/h, and clamp the scroll
 *      offsets for overflow:scroll/auto.
 *   3. Walk the lines again, distributing free space (justify + flex-grow),
 *      applying cross-axis alignment (stretch/center/end), and placing each
 *      child with `layout_node`.
 *
 * @param ctx      Context.
 * @param idx      The container node.
 * @param st       Pre-resolved computed style of the container.
 * @param inset    Padding + border width on one side (px).
 * @param inner_w  Content-box width.
 * @param inner_h  Content-box height.
 *
 * Side effects: writes positions/sizes of descendants, hides subtrees,
 * and (desktop) updates n->content_w/h and n->scroll_x/y.
 */
static void layout_wrapped_children(GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int16_t inset_x,
                                    int16_t inset_y, int16_t inner_w, int16_t inner_h)
{
    GuiNode *n = &ctx->nodes[idx];
    bool is_row = (st->flex_dir == FLEX_ROW);
    int16_t main_avail = is_row ? inner_w : inner_h;

    /* pass 1: prune inactive overlays and display:none children */
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) {
            if (!overlay_is_active(ctx, c)) hide_subtree(ctx, c);
            continue;
        }
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1) hide_subtree(ctx, c);
    }

#if EGUI_DESKTOP
    /* pass 2 (desktop only): measure the total wrapped content extent so
     * the scroll clamp can be updated before any child is placed */
    int32_t max_line_main = 0, total_cross_used = 0;
    int16_t line_idx = 0;
    GuiIdx scan_start = n->first_child;
    while (scan_start != EGUI_NULL_IDX) {
        int32_t lm = 0, lc = 0, tg = 0;
        GuiIdx lg = EGUI_NULL_IDX;
        int16_t cnt = 0;
        GuiIdx line_end = scan_wrap_line(ctx, scan_start, inner_w, inner_h, is_row, st->gap,
                                         main_avail, &lm, &lc, &tg, &lg, &cnt);
        if (cnt == 0) break;
        if (lm > max_line_main) max_line_main = lm;
        if (line_idx > 0) total_cross_used += st->gap;
        total_cross_used += lc;
        line_idx++;
        scan_start = line_end;
    }

    n->content_w = clamp16(is_row ? max_line_main : total_cross_used);
    n->content_h = clamp16(is_row ? total_cross_used : max_line_main);
    /* clamp any existing scroll offset into the valid range; non-scroll
     * containers always sit at the origin */
    if (st->overflow == OVERFLOW_SCROLL || st->overflow == OVERFLOW_AUTO) {
        int16_t max_sx = (n->content_w > inner_w) ? (int16_t)(n->content_w - inner_w) : 0;
        int16_t max_sy = (n->content_h > inner_h) ? (int16_t)(n->content_h - inner_h) : 0;
        if (n->scroll_x < 0) n->scroll_x = 0;
        if (n->scroll_x > max_sx) n->scroll_x = max_sx;
        if (n->scroll_y < 0) n->scroll_y = 0;
        if (n->scroll_y > max_sy) n->scroll_y = max_sy;
    } else {
        n->scroll_x = 0;
        n->scroll_y = 0;
    }
#endif

    /* pass 3: place each line. cross_cursor walks down the cross axis as
     * lines are laid out; lc is the current line's cross extent. */
    int32_t cross_cursor = is_row ? ((int32_t)n->y + inset_y) : ((int32_t)n->x + inset_x);
    GuiIdx line_start = n->first_child;
    while (line_start != EGUI_NULL_IDX) {
        int32_t lm = 0, lc = 0, total_grow = 0;
        GuiIdx last_grow = EGUI_NULL_IDX;
        int16_t cnt = 0;
        GuiIdx line_end = scan_wrap_line(ctx, line_start, inner_w, inner_h, is_row, st->gap,
                                         main_avail, &lm, &lc, &total_grow, &last_grow, &cnt);
        if (cnt == 0) break;

        /* distribute the leftover main space: flex-grow takes priority,
         * the remainder feeds the justify-content rule */
        int32_t free_space = main_avail - lm;
        if (free_space < 0) free_space = 0;
        int32_t grow_space = 0, grow_used = 0;
        if (free_space > 0 && total_grow > 0) {
            grow_space = free_space;
            free_space = 0;
        }
        int32_t cursor = is_row ? ((int32_t)n->x + inset_x) : ((int32_t)n->y + inset_y);
        int32_t step_gap = st->gap;
        /* space-between spreads the free space evenly between children */
        if (st->justify == ALIGN_CENTER)
            cursor += free_space / 2;
        else if (st->justify == ALIGN_END)
            cursor += free_space;
        else if (st->justify == ALIGN_BETWEEN && cnt > 1) {
            step_gap += free_space / (cnt - 1);
        }

        for (GuiIdx c = line_start; c != line_end; c = ctx->nodes[c].next_sibling) {
            if (is_overlay_tag(ctx->nodes[c].tag)) continue;
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (!in_flow(&cst)) continue;
            int16_t cw = 0, ch = 0;
            child_size(ctx, c, &cst, inner_w, inner_h, is_row, ALIGN_START, &cw, &ch);
            /* flex-grow: the last grow child absorbs the leftover space so
             * integer division does not lose pixels */
            if (grow_space > 0 && cst.flex_grow > 0 &&
                !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                int32_t extra = (c == last_grow)
                                    ? (grow_space - grow_used)
                                    : (grow_space * (int32_t)cst.flex_grow / total_grow);
                grow_used += extra;
                if (is_row)
                    cw = clamp16((int32_t)cw + extra);
                else
                    ch = clamp16((int32_t)ch + extra);
            }
            /* align-items: stretch fills the line's cross extent (margins
             * deducted) for auto-sized cross dimensions */
            if (st->align == ALIGN_STRETCH && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                if (is_row && cst.h_unit == UNIT_AUTO) {
                    int32_t sh = lc - cst.margin * 2;
                    ch = (sh > 0) ? clamp16(sh) : 0;
                } else if (!is_row && cst.w_unit == UNIT_AUTO) {
                    int32_t sw = lc - cst.margin_x * 2;
                    cw = (sw > 0) ? clamp16(sw) : 0;
                }
            }
            /* cross-axis alignment within the line: slack = lc - this
             * child's cross size; center/end shift down the cross axis */
            int32_t m_main = is_row ? cst.margin_x : cst.margin;
            int32_t m_cross = is_row ? cst.margin : cst.margin_x;
            int32_t cross_size = (is_row ? ch : cw) + m_cross * 2;
            int32_t cross_pos = cross_cursor;
            int32_t slack = lc - cross_size;
            if (st->align == ALIGN_CENTER && slack > 0)
                cross_pos += slack / 2;
            else if (st->align == ALIGN_END && slack > 0)
                cross_pos += slack;
            cross_pos += m_cross;

            cursor += m_main;
            int32_t cx = is_row ? cursor : cross_pos;
            int32_t cy = is_row ? cross_pos : cursor;
#if EGUI_DESKTOP
            /* scrolled containers shift the placed coordinates so the
             * scroll offset is accounted for at paint time */
            cx -= n->scroll_x;
            cy -= n->scroll_y;
#endif
            layout_node(ctx, c, clamp16(cx), clamp16(cy), cw, ch);
            cursor += (is_row ? cw : ch) + m_main + step_gap;
        }
        /* advance to the next line below the current one */
        cross_cursor += lc + st->gap;
        line_start = line_end;
    }
}

/**
 * Recursively place node `idx` at (x, y) with final size w x h, then lay
 * out its children.
 *
 * The node's own computed style is resolved first. Special containers
 * (splitter, accordion, pageview) delegate to their own layout routine;
 * wrapped containers use `layout_wrapped_children`; everything else falls
 * through to the standard two-pass flexbox: pass 1 sizes every in-flow
 * child once (and, on the desktop profile, derives the scroll clamps);
 * pass 2 distributes free space (justify + flex-grow) and cross-axis
 * alignment, then places children left-to-right / top-to-bottom.
 * Finally, position:absolute children are placed against the parent's
 * full border box using their left/top offsets; they always paint on top
 * of the in-flow siblings.
 *
 * @param ctx  Context.
 * @param idx  Node index.
 * @param x    Top-left corner of the node's border box.
 * @param y    Top-left corner of the node's border box.
 * @param w    Final border-box width (negative values are clamped to 0).
 * @param h    Final border-box height.
 *
 * Side effects: writes n->x/y/w/h for idx and all descendants; hides
 * inactive overlay subtrees and display:none subtrees; updates
 * content_w/h and scroll_x/y on desktop.
 */
static void layout_node(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, int16_t w, int16_t h)
{
    GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);

    /* negative inputs can only come from pathological percentage math;
     * clamping keeps the paint path safe */
    n->x = x;
    n->y = y;
    n->w = w < 0 ? 0 : w;
    n->h = h < 0 ? 0 : h;
#if EGUI_USE_DOCVIEW
    if (n->tag == TAG_DOCVIEW) egui__docview_on_layout(ctx, idx);
#endif

    /* inset is the padding+border width on ONE side; the content box is
     * the border box minus the inset on all four sides */
    int16_t inset_x = (int16_t)(st.pad_x + st.border_w);
    int16_t inset_y = (int16_t)(st.pad + st.border_w);
    int16_t inner_w = (int16_t)(n->w - inset_x * 2);
    int16_t inner_h = (int16_t)(n->h - inset_y * 2);
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;
    bool is_row = (st.flex_dir == FLEX_ROW);

#if EGUI_USE_SPLITTER
    if (n->tag == TAG_SPLITTER) {
        /* the two panes are placed at the rects the splitter widget owns;
         * any extra in-flow children are hidden (a splitter has exactly
         * two panes) */
        GuiRect ra, rs, rb;
        bool ok = egui__splitter_compute_rects(ctx, idx, &ra, &rs, &rb);
        (void)rs;
        GuiIdx panes[2] = {EGUI_NULL_IDX, EGUI_NULL_IDX};
        uint8_t pcnt = 0u;
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            if (is_overlay_tag(ctx->nodes[c].tag)) {
                if (!overlay_is_active(ctx, c)) hide_subtree(ctx, c);
                continue;
            }
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display == 1) {
                hide_subtree(ctx, c);
                continue;
            }
            if (cst.position == POS_ABSOLUTE) continue;
            if (pcnt < 2u && ok)
                panes[pcnt++] = c;
            else
                hide_subtree(ctx, c);
        }
        if (ok) {
            if (panes[0] != EGUI_NULL_IDX) {
                int16_t pw = (ra.x2 >= ra.x1) ? (int16_t)(ra.x2 - ra.x1 + 1) : 0;
                int16_t ph = (ra.y2 >= ra.y1) ? (int16_t)(ra.y2 - ra.y1 + 1) : 0;
                layout_node(ctx, panes[0], ra.x1, ra.y1, pw, ph);
            }
            if (panes[1] != EGUI_NULL_IDX) {
                int16_t pw = (rb.x2 >= rb.x1) ? (int16_t)(rb.x2 - rb.x1 + 1) : 0;
                int16_t ph = (rb.y2 >= rb.y1) ? (int16_t)(rb.y2 - rb.y1 + 1) : 0;
                layout_node(ctx, panes[1], rb.x1, rb.y1, pw, ph);
            }
        }
#if EGUI_DESKTOP
        n->content_w = inner_w;
        n->content_h = inner_h;
        n->scroll_x = 0;
        n->scroll_y = 0;
#endif
    } else
#endif
#if EGUI_USE_ACCORDION
        if (n->tag == TAG_ACCORDION) {
        egui__accordion_layout(ctx, idx, &st, inset_x, inset_y, inner_w, inner_h);
    } else
#endif
#if EGUI_USE_PAGEVIEW
        if (n->tag == TAG_PAGEVIEW) {
        egui__pageview_layout(ctx, idx, &st, inset_x, inset_y, inner_w, inner_h);
    } else
#endif
        if (st.flex_wrap == FLEX_WRAP) {
        layout_wrapped_children(ctx, idx, &st, inset_x, inset_y, inner_w, inner_h);
    } else {

        /* pass 1: size every in-flow child once, sum the main axis.
         * Inactive overlays are hidden here; absolute children are deferred
         * to the out-of-flow pass below. */
        int32_t total_main = 0;
        int32_t max_cross = 0;
        int32_t total_grow = 0;
        GuiIdx last_grow = EGUI_NULL_IDX;
        int16_t child_cnt = 0;
        for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
            if (is_overlay_tag(ctx->nodes[c].tag)) {
                if (!overlay_is_active(ctx, c)) hide_subtree(ctx, c);
                continue;
            }
            CssComputed cst;
            egui_resolve_style(ctx, &ctx->nodes[c], &cst);
            if (cst.display == 1) {
                hide_subtree(ctx, c);
                continue;
            }
            if (cst.position == POS_ABSOLUTE) continue;
            int16_t cw, ch;
            child_size(ctx, c, &cst, inner_w, inner_h, is_row, st.align, &cw, &ch);
            total_main +=
                is_row ? ((int32_t)cw + cst.margin_x * 2) : ((int32_t)ch + cst.margin * 2);
            int32_t c_cross =
                is_row ? ((int32_t)ch + cst.margin * 2) : ((int32_t)cw + cst.margin_x * 2);
            if (c_cross > max_cross) max_cross = c_cross;
            if (cst.flex_grow > 0 && !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                total_grow += cst.flex_grow;
                last_grow = c;
            }
            child_cnt++;
        }

#if EGUI_DESKTOP
        /* desktop profile: derive the scrollable content extent and clamp the
         * user's scroll offsets into the valid range before placement */
        int32_t main_content = total_main + (child_cnt > 1 ? (int32_t)st.gap * (child_cnt - 1) : 0);
        n->content_w = clamp16(is_row ? main_content : max_cross);
        n->content_h = clamp16(is_row ? max_cross : main_content);
        if (st.overflow == OVERFLOW_SCROLL || st.overflow == OVERFLOW_AUTO) {
            int16_t max_sx = (n->content_w > inner_w) ? (int16_t)(n->content_w - inner_w) : 0;
            int16_t max_sy = (n->content_h > inner_h) ? (int16_t)(n->content_h - inner_h) : 0;
            if (n->scroll_x < 0) n->scroll_x = 0;
            if (n->scroll_x > max_sx) n->scroll_x = max_sx;
            if (n->scroll_y < 0) n->scroll_y = 0;
            if (n->scroll_y > max_sy) n->scroll_y = max_sy;
        } else {
            n->scroll_x = 0;
            n->scroll_y = 0;
        }
#endif

        if (child_cnt > 0) {
            /* leftover main-axis space after children and gaps; negative values
             * (content overflow) count as 0 free space */
            int16_t main_avail = is_row ? inner_w : inner_h;
            int32_t free_space = main_avail - total_main - (int32_t)st.gap * (child_cnt - 1);
            if (free_space < 0) free_space = 0;
            int32_t grow_space = 0;
            int32_t grow_used = 0;
            /* flex-grow has priority: when weights exist, the entire free
             * space becomes grow space and nothing is left for justify */
            if (free_space > 0 && total_grow > 0) {
                grow_space = free_space;
                free_space = 0;
            }

            /* cursor starts at the content origin, offset by the justify
             * rule; space-between instead folds the free space into the
             * effective gap between children */
            int32_t cursor = is_row ? ((int32_t)n->x + inset_x) : ((int32_t)n->y + inset_y);
            int32_t step_gap = st.gap;
            if (st.justify == ALIGN_CENTER)
                cursor += free_space / 2;
            else if (st.justify == ALIGN_END)
                cursor += free_space;
            else if (st.justify == ALIGN_BETWEEN && child_cnt > 1) {
                step_gap += free_space / (child_cnt - 1);
            }

            /* pass 2: place. A child larger than the cross axis starts at the
             * content origin and overflows instead of being centred backwards.
             * The last grow child absorbs division residue so the pixels add
             * up exactly. */
            int32_t cross_avail = is_row ? inner_h : inner_w;
            for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
                if (is_overlay_tag(ctx->nodes[c].tag)) continue;
                CssComputed cst;
                egui_resolve_style(ctx, &ctx->nodes[c], &cst);
                if (!in_flow(&cst)) continue;
                int16_t cw, ch;
                child_size(ctx, c, &cst, inner_w, inner_h, is_row, st.align, &cw, &ch);
                if (grow_space > 0 && cst.flex_grow > 0 &&
                    !(ctx->nodes[c].reserved & EGUI_SIZE_PINNED)) {
                    int32_t extra = (c == last_grow)
                                        ? (grow_space - grow_used)
                                        : (grow_space * (int32_t)cst.flex_grow / total_grow);
                    grow_used += extra;
                    if (is_row)
                        cw = clamp16((int32_t)cw + extra);
                    else
                        ch = clamp16((int32_t)ch + extra);
                }

                /* cross-axis placement: slack is only positive when the child
                 * is smaller than the cross axis; overflow goes forward */
                int32_t m_main = is_row ? cst.margin_x : cst.margin;
                int32_t m_cross = is_row ? cst.margin : cst.margin_x;
                int32_t cross_size = (is_row ? ch : cw) + m_cross * 2;
                int32_t cross_pos = is_row ? ((int32_t)n->y + inset_y) : ((int32_t)n->x + inset_x);
                int32_t slack = cross_avail - cross_size;
                if (st.align == ALIGN_CENTER && slack > 0)
                    cross_pos += slack / 2;
                else if (st.align == ALIGN_END && slack > 0)
                    cross_pos += slack;
                cross_pos += m_cross;

                cursor += m_main;
                int32_t cx = is_row ? cursor : cross_pos;
                int32_t cy = is_row ? cross_pos : cursor;
#if EGUI_DESKTOP
                /* apply the scroll offset so children scroll with the container */
                cx -= n->scroll_x;
                cy -= n->scroll_y;
#endif
                layout_node(ctx, c, clamp16(cx), clamp16(cy), cw, ch);
                cursor += (is_row ? cw : ch) + m_main + step_gap;
            }
        }
    } /* end FLEX_NOWRAP */

    /* out-of-flow children: sized against the parent's box, offset by left/top.
     * `false` as is_row means "the absolute box has no flex direction of its
     * own", so no stretch applies and only explicit px/pct sizes matter.
     * Placed after the in-flow children, they paint on top. */
    for (GuiIdx c = n->first_child; c != EGUI_NULL_IDX; c = ctx->nodes[c].next_sibling) {
        if (is_overlay_tag(ctx->nodes[c].tag)) continue;
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[c], &cst);
        if (cst.display == 1 || cst.position != POS_ABSOLUTE) continue;
        int16_t cw, ch;
        child_size(ctx, c, &cst, n->w, n->h, false, ALIGN_START, &cw, &ch);
        layout_node(ctx, c, (int16_t)(n->x + cst.left), (int16_t)(n->y + cst.top), cw, ch);
    }
}

/**
 * Root layout entry point: run the whole tree and reconcile overlay
 * / focus / select state.
 *
 * Steps:
 *   1. Clear ctx->relayout.
 *   2. Compute the root's border-box size: pinned size wins, then px /
 *      percentage style, otherwise the full screen.
 *   3. Place (or hide) the root subtree with `layout_node`.
 *   4. If a modal is open, size and center it on the screen, then call
 *      the shared overlay layout pass (`egui__overlays_layout`).
 *   5. Clear every node's dirty flag.
 *   6. If the currently focused node was freed, shrunk to zero, or
 *      disabled, drop the focus. Same rule for an open select.
 *
 * @param ctx  Context; must have a valid node table and HAL screen size.
 *
 * Side effects: writes positions/sizes of all nodes, resets scroll,
 * clears the dirty flags, may clear ctx->focused_node and
 * ctx->open_select.
 */
void egui_layout(GuiCtx *ctx)
{
    ctx->relayout = false;
    if (ctx->root == EGUI_NULL_IDX) return;
    GuiNode *r = &ctx->nodes[ctx->root];
    CssComputed st;
    egui_resolve_style(ctx, r, &st);
    int16_t sw = ctx->hal.screen_w, sh = ctx->hal.screen_h;
    /* default: fill the screen; a pinned or styled root shrinks it */
    int16_t w = sw, h = sh;
    if (r->reserved & EGUI_SIZE_PINNED) {
        w = r->w;
        h = r->h;
    } else {
        if (st.w_unit == UNIT_PX)
            w = st.w;
        else if (st.w_unit == UNIT_PCT)
            w = pct_of(sw, st.w);
        if (st.h_unit == UNIT_PX)
            h = st.h;
        else if (st.h_unit == UNIT_PCT)
            h = pct_of(sh, st.h);
    }
    if (st.display == 1)
        hide_subtree(ctx, ctx->root);
    else
        layout_node(ctx, ctx->root, 0, 0, w, h);

    for (uint8_t mi = 0u; mi < ctx->modal_depth && mi < (uint8_t)EGUI_MODAL_MAX_DEPTH; mi++) {
        GuiIdx m = ctx->modal_stack[mi].node;
        if (!egui__node_alive(ctx, m) || ctx->nodes[m].tag != TAG_MODAL) continue;
        const GuiNode *mn = &ctx->nodes[m];
        CssComputed mst;
        egui_resolve_style(ctx, mn, &mst);
        if (mst.display == 1) {
            hide_subtree(ctx, m);
        } else {
            int16_t mw = 0, mh = 0, mmw = 0, mmh = 0;
            if (mn->reserved & EGUI_SIZE_PINNED) {
                mw = mn->w;
                mh = mn->h;
            } else {
                if (mst.w_unit == UNIT_PX)
                    mw = mst.w;
                else if (mst.w_unit == UNIT_PCT)
                    mw = pct_of(sw, mst.w);
                else {
                    measure_with_width(ctx, m, -1, &mmw, &mmh);
                    mw = mmw;
                    if (mw < 220 && sw >= 260) mw = 220;
                }
                if (sw > 16 && mw > sw - 16) mw = (int16_t)(sw - 16);
                if (mw < 0) mw = 0;

                if (mst.h_unit == UNIT_PX)
                    mh = mst.h;
                else if (mst.h_unit == UNIT_PCT)
                    mh = pct_of(sh, mst.h);
                else {
                    measure_with_width(ctx, m, mw, &mmw, &mmh);
                    mh = mmh;
                }
                if (sh > 16 && mh > sh - 16) mh = (int16_t)(sh - 16);
                if (mh < 0) mh = 0;
            }
            int16_t mx = (int16_t)((sw - mw) / 2);
            int16_t my = (int16_t)((sh - mh) / 2);
            if (mx < 0) mx = 0;
            if (my < 0) my = 0;
            layout_node(ctx, m, mx, my, mw, mh);
        }
    }
#if EGUI_USE_POPOVER_DRAWER
    /* popovers and drawers share one pass via the overlay subsystem */
    egui__overlays_layout(ctx);
#endif

    /* the layout pass consumed every pending dirty mark */
    for (GuiIdx i = 0; i < ctx->node_count; i++)
        ctx->nodes[i].dirty = 0;
    /* drop focus from nodes that no longer exist, vanished, or are
     * disabled (e.g. an input the app just freed) */
    if (ctx->focused_node != EGUI_NULL_IDX) {
        GuiIdx f = ctx->focused_node;
        const GuiNode *fn = &ctx->nodes[f];
        if (!egui__node_alive(ctx, f) || fn->w <= 0 || fn->h <= 0 || (fn->state & ST_DISABLED) ||
            egui__ancestor_hidden_in_overlay(ctx, f)) {
            egui__set_focus(ctx, EGUI_NULL_IDX);
        }
    }
    if (ctx->hovered_node != EGUI_NULL_IDX) {
        GuiIdx hv = ctx->hovered_node;
        if (!egui__node_alive(ctx, hv) || ctx->nodes[hv].w <= 0 || ctx->nodes[hv].h <= 0 ||
            egui__ancestor_hidden_in_overlay(ctx, hv)) {
            egui__clear_hover(ctx);
        }
    }
    if (ctx->tooltip_node != EGUI_NULL_IDX) {
        GuiIdx t = ctx->tooltip_node;
        if (!egui__node_alive(ctx, t) || ctx->nodes[t].w <= 0 || ctx->nodes[t].h <= 0 ||
            egui__ancestor_hidden_in_overlay(ctx, t)) {
            egui__hide_active_tooltip(ctx);
        }
    }
    /* an open select whose node was freed / shrunk / disabled / hidden is
     * dismissed, including its hover highlight */
    if (ctx->open_select != EGUI_NULL_IDX) {
        GuiIdx os = ctx->open_select;
        const GuiNode *sn = &ctx->nodes[os];
        if (os >= ctx->node_count || (sn->reserved & EGUI_NODE_FREE) || sn->w <= 0 || sn->h <= 0 ||
            (sn->state & ST_DISABLED) || egui__ancestor_hidden_in_overlay(ctx, os)) {
            ctx->open_select = EGUI_NULL_IDX;
            ctx->select_hover_item = -1;
        }
    }
#if EGUI_USE_COMBOBOX
    if (ctx->open_combo != EGUI_NULL_IDX) {
        GuiIdx oc = ctx->open_combo;
        const GuiNode *cn = &ctx->nodes[oc];
        if (oc >= ctx->node_count || (cn->reserved & EGUI_NODE_FREE) || cn->w <= 0 || cn->h <= 0 ||
            (cn->state & ST_DISABLED) || egui__ancestor_hidden_in_overlay(ctx, oc)) {
            egui_combobox_close(ctx);
        }
    }
#endif
}

/**
 * Re-run placement under node `idx`, keeping its current position and
 * box. Used when a single node's content changed (text edit, value
 * update) and only its subtree needs re-measuring and re-placing.
 *
 * @param ctx  Context.
 * @param idx  Subtree root; nodes without a positive size fall back to
 *             the full screen so top-level or root re-layouts work.
 *
 * Side effects: writes positions/sizes of idx and all descendants.
 */
void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    if ((n->reserved & EGUI_NODE_HIDDEN) || st.display == 1) {
        hide_subtree(ctx, idx);
        return;
    }
    int16_t aw = n->w > 0 ? n->w : ctx->hal.screen_w;
    int16_t ah = n->h > 0 ? n->h : ctx->hal.screen_h;
    layout_node(ctx, idx, n->x, n->y, aw, ah);
}
