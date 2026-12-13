/*
 * egui_accordion.c - collapsible section container (TAG_ACCORDION).
 *
 * An accordion is a vertical stack of titled sections; each section has a
 * clickable header row and an optional child panel (a GuiIdx) that is shown
 * or hidden according to the slot's `open_mask` (one bit per section).
 *
 * Creation / configuration:
 *   - Create the node with egui_add_node(ctx, parent, TAG_ACCORDION, mask).
 *   - Attach titles and panels with egui_accordion_set_sections():
 *       titles  - array of UTF-8 strings, one per section (may be NULL)
 *       panels  - array of child GuiIdx, one per section (may be NULL)
 *       count   - section count, clamped to EGUI_ACCORDION_MAX_SECTIONS (16)
 *   - Behaviors:
 *       egui_accordion_set_flags()       - EGUI_ACCORDION_MULTI allows more
 *                                          than one section open at a time;
 *                                          without it the open section
 *                                          exclusives the rest (single-open).
 *       egui_accordion_set_expanded()/is_expanded()/toggle() - programmatic
 *                                          state control.
 *       egui_accordion_set_header_height() - fixed header row height in px
 *                                          (0 = auto: font line height + 12,
 *                                          minimum 28 desktop / 22 embedded).
 *       egui_accordion_set_on_toggle()  - fired after a real state change.
 *
 * Render / interaction model:
 *   - egui__accordion_measure()  : width = max(title width + 32, open panel
 *                                      width, 180/120 default); height = sum
 *                                      of all headers + open panel heights +
 *                                      inter-section gaps.
 *   - egui__accordion_layout()   : walks the sections top-down, records each
 *                                      header's Y offset in header_off_y[],
 *                                      lays out expanded panels in place,
 *                                      hides the rest; any non-panel child
 *                                      (except an open modal) is hidden.
 *   - Hit-testing: egui__accordion_hit_header() converts (x, y) to a section
 *                                      index via egui_accordion_header_rect()
 *                                      + egui__pt_in_rect().
 *   - Mouse: header click toggles that section; hover tracks for highlight.
 *   - Keyboard: UP/DOWN moves the active header, HOME/END jump, ENTER/SPACE
 *                                      toggles the active section.
 *   - egui__accordion_paint() draws the box, per-section header rows,
 *                                      chevron indicator, title text and a
 *                                      focus ring on the active header.
 */
#include "core/egui_internal.h"

/* ----- slot lookup ----- */

/*
 * find_acc_slot - locate the accordion slot bound to node `idx`.
 *
 * Returns the slot if the node is alive, tagged TAG_ACCORDION and registered
 * in ctx->accordions[]; NULL otherwise. O(EGUI_MAX_ACCORDIONS) scan.
 */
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

/*
 * find_acc_slot_c - const variant of find_acc_slot() for read-only paths
 * (measure / paint / hit-test) that take a const GuiCtx.
 */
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

/*
 * ensure_acc_slot - find or lazily create the slot for node `idx`.
 *
 * If no slot is bound to `idx` yet, one of the free EGUI_NULL_IDX entries in
 * ctx->accordions[] is claimed and reset to defaults (zero sections, no
 * callbacks, header height auto, no hover/active). Returns NULL if the node
 * is not a live TAG_ACCORDION or the slot pool is exhausted.
 */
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

/* ----- geometry helpers ----- */

/*
 * acc_header_height - effective header row height in px for this accordion.
 *
 * Uses the user-set value when `as->header_height > 0`; otherwise the font
 * line height plus 12px of vertical padding, floored at 28px on desktop and
 * 22px on embedded targets.
 */
static int16_t acc_header_height(const GuiCtx *ctx, const GuiAccordionSlot *as, uint8_t font_size)
{
    if (as && as->header_height > 0) return as->header_height;
    int16_t lh = egui_font_line_height(ctx, font_size);
    int16_t hh = (int16_t)(lh + 12);
    int16_t min_hh = EGUI_DESKTOP ? 28 : 22;
    return (hh < min_hh) ? min_hh : hh;
}

/*
 * acc_sync_panels - push the current open_mask into child panel visibility.
 *
 * For each section i with a live panel, egui_set_visible() is called with the
 * state of bit i of open_mask. Sections without a panel (NULL / dead node)
 * are skipped.
 */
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

/* ----- lifecycle ----- */

/*
 * egui__accordion_init - initialize all accordion slots in `ctx` to their
 * empty defaults. Called once when the GuiCtx is created.
 */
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

/*
 * egui__accordion_free - release the slot bound to node `idx` when that node
 * is destroyed. Any other slots in the pool are left untouched.
 */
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

/* ----- measure / layout ----- */

/*
 * egui__accordion_measure - intrinsic size of the accordion for layout.
 *
 * Writes the preferred pixel width/height into *out_w / *out_h.
 *  - Width: max(default 180 desktop / 120 embedded, widest title + 32,
 *    widest visible open panel measured at `avail_w`).
 *  - Height: one header per section, plus each open panel's measured
 *    height, plus st->gap between adjacent sections.
 *
 * Collapsed sections contribute only their header height. Panels with
 * EGUI_SIZE_PINNED reuse their stored w/h instead of re-measuring; a panel
 * styled with display:none or POS_ABSOLUTE is not measured.
 */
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

/*
 * egui__accordion_layout - place sections and panels inside the node.
 *
 * Walks sections top-down at `inner_w`/`inner_h` (the content box after
 * insets):
 *  - records each header's Y offset into as->header_off_y[i] so hit-test
 *    and paint can reconstruct row geometry;
 *  - lays out an expanded panel at the running cursor (clamps widths to the
 *    content box, honors EGUI_SIZE_PINNED and UNIT_PX/UNIT_PCT sizes);
 *  - hides any section that is not an expanded panel, but keeps an
 *    open modal child and leaves POS_ABSOLUTE children untouched.
 *
 * On desktop builds the resulting content size is stashed in n->content_w/h
 * and the node is treated as non-scrollable (scroll_x/y zeroed).
 */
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

    /* Hide any direct child that is neither an expanded panel nor an open
     * modal; POS_ABSOLUTE children manage their own visibility. */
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

/* ----- hit test / hover ----- */

/*
 * egui__accordion_hit_header - map a local (x, y) point to a section index.
 *
 * Returns the index of the section whose header row contains the point, or
 * -1 if the point is outside every header. Uses egui_accordion_header_rect()
 * for each section's row and egui__pt_in_rect() for the containment test.
 */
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

/*
 * egui__accordion_hover - update the hovered header from a pointer position.
 * Invalidates the node only when the hovered section actually changes.
 */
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

/*
 * egui__accordion_clear_hover - drop the hovered header (pointer left the
 * node). No invalidation is needed here: clearing hover only affects the
 * paint of the next frame, which the pointer-movement path triggers.
 */
void egui__accordion_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiAccordionSlot *as = find_acc_slot(ctx, idx);
    if (as && as->hover_idx != -1) as->hover_idx = -1;
}

/*
 * egui__accordion_is_header_hovered - true when any section header is
 * currently hovered (used to decide whether to repaint on pointer events).
 */
bool egui__accordion_is_header_hovered(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    return as && as->hover_idx >= 0;
}

/* ----- input ----- */

/*
 * egui__accordion_click - handle a click at (x, y): toggle the section
 * whose header contains the point and mark it active for keyboard focus.
 */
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

/*
 * egui__accordion_key - keyboard navigation over the section headers.
 *
 *   UP/DOWN      : move the active header (as->active_idx), clamped to the
 *                  section range; repaints only when the index changes.
 *   HOME / END   : jump to first / last header.
 *   ENTER/SPACE  : toggle the active section via egui_accordion_toggle().
 *
 * An out-of-range active_idx (e.g. after the model shrank) is re-anchored
 * to 0 before handling the key.
 */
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

/* ----- paint ----- */

/*
 * egui__accordion_paint - draw the accordion box and all section headers.
 *
 * Steps:
 *  1. Rounded-rect background + border from the resolved CSS state `st`.
 *  2. Per section: header row fill (hover > expanded > idle color, disabled
 *     nodes fall back to the idle palette), a 1px separator line at the row
 *     bottom, a focus ring when this node has keyboard focus and the row is
 *     the active header, a chevron indicator (down-pointing when expanded,
 *     right-pointing otherwise), and the section title left-aligned with a
 *     24px chevron gutter.
 *
 * Colors come from the EGUI_COLOR_DEPTH 32-bit ARGB / 16-bit RGB565
 * pairs; `st->text_color` overrides the default foreground when set.
 */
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

        /* 1px separator between the header row and the section below it */
        GuiRect sep = { hr.x1, hr.y2, hr.x2, hr.y2 };
        egui_draw_rect(buf, stride, tile, &hclip, sep, line_c);

        /* Focus ring on the active header when the accordion is focused */
        if (focused && as->active_idx == (int16_t)i) {
            GuiRect fr = hr;
            if (fr.x2 - fr.x1 >= 4 && fr.y2 - fr.y1 >= 4) {
                egui_draw_rrect_border(buf, stride, tile, &hclip, fr, 2, 2, focus_c);
            }
        }

        /* Chevron: down-pointing (V shape) when expanded, right-pointing
         * (> shape) when collapsed; centered in the 12px gutter. */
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

/* ----- public API ----- */

/*
 * egui_accordion_set_sections - attach the section model to this accordion.
 *
 * `titles` and `panels` must outlive this call (pointer arrays, not
 * copied). `count` is clamped to EGUI_ACCORDION_MAX_SECTIONS. After the
 * call the first section is open (open_mask = 1), section 0 is active, and
 * panel visibility is synced; the node is re-laid out immediately when it
 * already has a size. Returns false on a dead/wrong-tag node or slot
 * exhaustion.
 */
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

/*
 * egui_accordion_set_flags - set behavior flags (currently
 * EGUI_ACCORDION_MULTI).
 *
 * When switching away from MULTI with several sections open, only the
 * first open bit is kept so the single-open invariant holds immediately.
 * Always repaints the node.
 */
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

/*
 * egui_accordion_get_flags - read back the current flags; 0 if this node
 * has no accordion slot yet.
 */
uint8_t egui_accordion_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    return as ? as->flags : 0u;
}

/*
 * egui_accordion_set_expanded - open or close section `index`.
 *
 * With EGUI_ACCORDION_MULTI the bits of open_mask are independent; without
 * it opening a section clears all others (exclusive open). Closing a
 * section that is not open, or opening one that is already the sole open
 * section, is a no-op. On a real change: panel visibility is synced, the
 * node is re-laid out, and on_toggle() fires with ctx->user_data.
 */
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

/*
 * egui_accordion_is_expanded - true when section `index` is currently open;
 * false for an unknown section index.
 */
bool egui_accordion_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    const GuiAccordionSlot *as = find_acc_slot_c(ctx, idx);
    if (!as || index >= as->count) return false;
    return (as->open_mask & (uint16_t)(1u << index)) != 0u;
}

/*
 * egui_accordion_toggle - flip the open state of section `index`.
 */
void egui_accordion_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    bool cur = egui_accordion_is_expanded(ctx, idx, index);
    egui_accordion_set_expanded(ctx, idx, index, !cur);
}

/*
 * egui_accordion_set_header_height - override the auto header row height in
 * px (0 restores auto-sizing). Triggers re-layout and repaint.
 */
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

/*
 * egui_accordion_set_on_toggle - install the state-change callback, invoked
 * after any real expand/collapse with (node, index, expanded, user).
 * A NULL pointer clears the callback.
 */
void egui_accordion_set_on_toggle(GuiCtx *ctx, GuiIdx idx,
                                  void (*on_toggle)(GuiIdx node, uint16_t index,
                                                    bool expanded, void *user))
{
    GuiAccordionSlot *as = ensure_acc_slot(ctx, idx);
    if (!as) return;
    as->on_toggle = on_toggle;
}

/*
 * egui_accordion_header_rect - screen-space rect of section `index`'s
 * header row.
 *
 * The row starts at the node's content-box origin plus the recorded
 * header_off_y[index] and extends `ih` wide; its bottom is clamped to the
 * content box. Returns false for an unknown index, an un-laid-out or
 * hidden node, or a zero/negative content box.
 */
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
