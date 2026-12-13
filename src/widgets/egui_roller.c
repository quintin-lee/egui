/*
 * egui_roller.c - touch/wheel scrollable picker wheel widget (TAG_ROLLER).
 *
 * The roller is a vertical picker wheel that shows `visible_rows` (always
 * odd, 3..9) option rows at once, centered on the currently selected index.
 * It is driven by three input paths:
 *   - touch: press-drag to fling the wheel; a short tap on a non-center row
 *     steps the selection by that many rows;
 *   - mouse wheel: one step per event, honoring the infinite-wrap flag;
 *   - keyboard: Up/Left, Down/Right, PageUp, PageDown, Home, End.
 *
 * Slot model:
 *   Every live TAG_ROLLER node owns one entry of ctx->rollers
 *   (GuiRollerSlot, pool size EGUI_MAX_ROLLERS). The slot holds the option
 *   array pointer, count, selected index, visible-rows count, flags
 *   (EGUI_ROLLER_INFINITE), in-flight drag state, and the on_change callback.
 *
 * Animation behavior:
 *   On touch-up the wheel snaps to the nearest row. Any sub-pixel residual
 *   left after snapping is animated to zero over 120 ms with
 *   EGUI_EASE_OUT_QUAD via the shared animation subsystem, under the
 *   per-node tag EGUI_ROLLER_ANIM_TAG; the per-step callback
 *   (roller_anim_step) writes s->drag_offset and invalidates the node.
 *
 * All colors in this file are resolved for either 32-bit (ARGB) or 16-bit
 * (RGB565) depth at compile time via roller_col(), and dimmed variants via
 * roller_blend(). No allocation, no floats.
 */
#include "core/egui_internal.h"

/* Animation-system tag used for the roller's snap-to-row settle animation. */
#define EGUI_ROLLER_ANIM_TAG 0x3201u

/* ----- color helpers ----- */

/*
 * Pick the right color literal for the active EGUI_COLOR_DEPTH.
 *
 * Parameters:
 *   argb   - 32-bit 0xAARRGGBB literal, used when depth == 32.
 *   rgb565 - 16-bit RGB565 literal, used when depth == 16.
 * Return: a GuiColor suitable for the current depth.
 * Side effects: none.
 */
static GuiColor roller_col(uint32_t argb, uint16_t rgb565)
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
 * Alpha-blend fg over bg with 8-bit coverage `alpha` (0..255).
 *
 * Parameters:
 *   fg    - foreground GuiColor.
 *   bg    - background GuiColor.
 *   alpha - opacity of fg, 0 (fully transparent) to 255 (opaque).
 * Return: blended GuiColor with an opaque alpha channel
 *         (0xFF at 32-bit depth; RGB565 value at 16-bit depth).
 * Side effects: none.
 *
 * The 8-bit-per-channel math multiplies by 255, which is exact for 32-bit
 * mode; in 16-bit (RGB565) mode the same formula is applied on the packed
 * 5/6/5-bit fields and is a close approximation.
 */
static GuiColor roller_blend(GuiColor fg, GuiColor bg, uint8_t alpha)
{
    uint32_t a = alpha;
    uint32_t ia = 255u - a;
#if EGUI_COLOR_DEPTH == 32
    uint32_t fr = (fg >> 16) & 0xFFu;
    uint32_t fg_c = (fg >> 8) & 0xFFu;
    uint32_t fb = fg & 0xFFu;
    uint32_t br = (bg >> 16) & 0xFFu;
    uint32_t bg_c = (bg >> 8) & 0xFFu;
    uint32_t bb = bg & 0xFFu;
    uint32_t r = (fr * a + br * ia + 127u) / 255u;
    uint32_t g = (fg_c * a + bg_c * ia + 127u) / 255u;
    uint32_t b = (fb * a + bb * ia + 127u) / 255u;
    return (GuiColor)(0xFF000000u | (r << 16) | (g << 8) | b);
#else
    uint32_t fr = (fg >> 11) & 0x1Fu;
    uint32_t fg_c = (fg >> 5) & 0x3Fu;
    uint32_t fb = fg & 0x1Fu;
    uint32_t br = (bg >> 11) & 0x1Fu;
    uint32_t bg_c = (bg >> 5) & 0x3Fu;
    uint32_t bb = bg & 0x1Fu;
    uint32_t r = (fr * a + br * ia + 127u) / 255u;
    uint32_t g = (fg_c * a + bg_c * ia + 127u) / 255u;
    uint32_t b = (fb * a + bb * ia + 127u) / 255u;
    return (GuiColor)((r << 11) | (g << 5) | b);
#endif
}

/* ----- slot pool ----- */

/*
 * Reset a roller slot to its default (idle, unbound) state.
 *
 * Parameters:
 *   s - pointer to a GuiRollerSlot (one entry of ctx->rollers).
 * Side effects: overwrites every field of *s; node is set to EGUI_NULL_IDX
 *               so the slot is considered free, visible_rows takes the
 *               profile default (5 desktop / 3 MCU).
 */
static void roller_reset_slot(GuiRollerSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->options = (const char *const *)0;
    s->count = 0u;
    s->selected = 0u;
    s->visible_rows = EGUI_DESKTOP ? 5u : 3u;
    s->flags = 0u;
    s->drag_offset = 0;
    s->drag_start_y = 0;
    s->drag_start_off = 0;
    s->dragging = false;
    s->drag_moved = false;
    s->on_change = (void (*)(GuiIdx, uint16_t, void *))0;
}

/*
 * Look up the roller slot bound to node `idx`.
 *
 * Parameters:
 *   ctx - live GUI context.
 *   idx - node index; must refer to a live TAG_ROLLER node.
 * Return: pointer to the owning GuiRollerSlot, or 0 if `idx` is not a
 *         live roller node or no slot has been claimed for it yet.
 * Side effects: none.
 */
static GuiRollerSlot *find_roller_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) {
        return (GuiRollerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == idx) return &ctx->rollers[i];
    }
    return (GuiRollerSlot *)0;
}

/*
 * Const-context variant of find_roller_slot for read-only callers
 * (measure, paint).
 *
 * Parameters:
 *   ctx - const GUI context.
 *   idx - node index; must refer to a live TAG_ROLLER node.
 * Return: pointer to the owning GuiRollerSlot, or 0 if not found.
 * Side effects: none.
 */
static const GuiRollerSlot *find_roller_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) {
        return (const GuiRollerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == idx) return &ctx->rollers[i];
    }
    return (const GuiRollerSlot *)0;
}

/*
 * Look up the roller slot for `idx`, claiming a free one if none exists yet.
 *
 * Parameters:
 *   ctx - live GUI context.
 *   idx - node index; must refer to a live TAG_ROLLER node.
 * Return: pointer to the owning (or freshly claimed) GuiRollerSlot, or 0 if
 *         `idx` is not a live roller node or the pool is exhausted.
 * Side effects: may reset a free slot and bind it to `idx` (writes
 *               ctx->rollers[i]).
 */
static GuiRollerSlot *ensure_roller_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) {
        return (GuiRollerSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == EGUI_NULL_IDX) {
            s = &ctx->rollers[i];
            roller_reset_slot(s);
            s->node = idx;
            return s;
        }
    }
    return (GuiRollerSlot *)0;
}

/*
 * Normalize the visible-rows count to the valid range and force it odd.
 *
 * Parameters:
 *   s - roller slot or 0 (in which case the profile default is used).
 * Return: clamped odd count in [3, 9].
 * Side effects: none.
 */
static uint8_t roller_vis_rows(const GuiRollerSlot *s)
{
    uint8_t vr = s ? s->visible_rows : (EGUI_DESKTOP ? 5u : 3u);
    if (vr < 3u) vr = 3u;
    if (vr > 9u) vr = 9u;
    if ((vr & 1u) == 0u) vr++;
    return vr;
}

/*
 * Compute the wheel's geometry (inner rect, row height, center y, rows).
 *
 * Parameters:
 *   ctx       - const GUI context.
 *   idx       - roller node index.
 *   out_inner - [out] inner content rect, or 0 to skip.
 *   out_rh    - [out] row height in px (>= 12), or 0 to skip.
 *   out_cy    - [out] y-center of the middle row, or 0 to skip.
 *   out_vr    - [out] visible row count, or 0 to skip.
 * Return: true if geometry could be computed (node alive, visible,
 *         non-degenerate size).
 * Side effects: none.
 *
 * The inner rect is the node's bounding box shrunk by the CSS padding plus
 * border; row height divides the inner height by the visible-row count and
 * is floored at 12 px.
 */
static bool roller_geom(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_inner,
                        int16_t *out_rh, int16_t *out_cy, uint8_t *out_vr)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_ROLLER) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    // Resolve CSS padding + border to get the inset from the node's outer box.
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    uint8_t vr = roller_vis_rows(s);
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t bw = st.border_w ? (int16_t)st.border_w : 1;
    int16_t inset = (int16_t)(st.pad + bw);
    int16_t x1 = (int16_t)(n->x + inset);
    int16_t y1 = (int16_t)(n->y + inset);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t y2 = (int16_t)(n->y + n->h - 1 - inset);
    if (x2 < x1 || y2 < y1) return false;

    // Row height: inner height / visible rows, floored at 12 px so rows
    // stay tappable on small displays; cy is the vertical midpoint.
    int16_t inner_h = (int16_t)(y2 - y1 + 1);
    int16_t rh = (int16_t)(inner_h / (int16_t)vr);
    if (rh < 12) rh = 12;
    int16_t cy = (int16_t)((y1 + y2 + 1) / 2);

    if (out_inner) *out_inner = (GuiRect){ x1, y1, x2, y2 };
    if (out_rh) *out_rh = rh;
    if (out_cy) *out_cy = cy;
    if (out_vr) *out_vr = vr;
    return true;
}

/*
 * Map a raw (possibly unbounded) row offset to a valid option index.
 *
 * Parameters:
 *   raw      - signed row index (can be negative or >= count).
 *   count    - number of options (must be > 0 for a meaningful result).
 *   infinite - when true, wrap with modular arithmetic; when false, clamp
 *               to [0, count-1].
 * Return: valid index in [0, count-1], or 0 if count == 0.
 * Side effects: none.
 */
static uint16_t roller_wrap_index(int32_t raw, uint16_t count, bool infinite)
{
    if (count == 0u) return 0u;
    if (infinite) {
        // C's % keeps the sign of the dividend; add count to get [0, count).
        int32_t m = raw % (int32_t)count;
        if (m < 0) m += (int32_t)count;
        return (uint16_t)m;
    }
    if (raw < 0) return 0u;
    if (raw >= (int32_t)count) return (uint16_t)(count - 1u);
    return (uint16_t)raw;
}

/*
 * Per-step callback for the snap-to-row settle animation (see banner).
 *
 * Parameters:
 *   ctx   - GUI context.
 *   node  - roller node index.
 *   value - current animated pixel offset (interpolated by the animation
 *           system between `from` and 0); written to the slot's drag_offset.
 *   user  - unused (0 is passed at egui_anim_start time).
 * Side effects: mutates s->drag_offset and calls egui_invalidate_node().
 */
static void roller_anim_step(GuiCtx *ctx, GuiIdx node, int32_t value, void *user)
{
    (void)user;
    GuiRollerSlot *s = find_roller_slot(ctx, node);
    if (!s) return;
    s->drag_offset = value;
    egui_invalidate_node(ctx, node);
}

/*
 * Step the selection by `delta` rows, wrapping or clamping as configured.
 *
 * Parameters:
 *   ctx   - GUI context.
 *   idx   - roller node index.
 *   s     - the slot bound to idx (may be 0 -> no-op).
 *   delta - signed row delta (+1 = one row down).
 * Side effects: may write s->selected, clear s->drag_offset, call
 *               egui_invalidate_node(), and fire s->on_change() only when
 *               the selection actually changed.
 */
static void roller_step(GuiCtx *ctx, GuiIdx idx, GuiRollerSlot *s, int32_t delta)
{
    if (!s || s->count == 0u) return;
    uint16_t old_sel = s->selected;
    uint16_t nxt = roller_wrap_index((int32_t)s->selected + delta, s->count,
                                     (s->flags & EGUI_ROLLER_INFINITE) != 0u);
    s->drag_offset = 0;
    if (nxt != old_sel) {
        s->selected = nxt;
        egui_invalidate_node(ctx, idx);
        if (s->on_change) s->on_change(idx, s->selected, ctx->user_data);
    } else {
        egui_invalidate_node(ctx, idx);
    }
}

/* ----- lifecycle ----- */

/*
 * (Re)initialize the roller slot pool for `ctx`.
 *
 * Parameters:
 *   ctx - GUI context whose ctx->rollers array is reset.
 * Side effects: calls roller_reset_slot() on all EGUI_MAX_ROLLERS entries.
 */
void egui__roller_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        roller_reset_slot(&ctx->rollers[i]);
    }
}

/*
 * Release the roller slot bound to node `idx` (node freed or re-tagged).
 *
 * Parameters:
 *   ctx - GUI context.
 *   idx - node index whose slot is released.
 * Side effects: resets any matching slot to its default state; calls
 *               egui_anim_stop() implicitly via the reset (the slot's
 *               animation is keyed to the node and will be pruned by the
 *               animation subsystem when the node dies).
 */
void egui__roller_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_ROLLERS; i++) {
        if (ctx->rollers[i].node == idx) {
            roller_reset_slot(&ctx->rollers[i]);
        }
    }
}

/* ----- measurement ----- */

/*
 * Measure the roller's preferred size for the layout engine.
 *
 * Parameters:
 *   ctx    - const GUI context (font tables live here).
 *   idx    - roller node index.
 *   st     - resolved CSS for the node (font size used for text metrics).
 *   out_w  - [out] preferred width in px (max option text width + padding,
 *            or the profile default when no options are set yet).
 *   out_h  - [out] preferred height in px (visible_rows * row height).
 * Side effects: none.
 *
 * Row height is line-height + 8 px, floored at 26 (desktop) / 20 (MCU);
 * width is the widest option string plus 24 (desktop) / 16 (MCU) px of
 * horizontal padding, floored at 96 (desktop) / 68 (MCU).
 */
void egui__roller_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                         int32_t *out_w, int32_t *out_h)
{
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    uint8_t vr = roller_vis_rows(s);
    int16_t lh = egui_font_line_height(ctx, st->font_size);
    int16_t def_rh = EGUI_DESKTOP ? 26 : 20;
    int16_t rh = (int16_t)(lh + 8);
    if (rh < def_rh) rh = def_rh;

    int32_t max_tw = EGUI_DESKTOP ? 96 : 68;
    if (s && s->options) {
        for (uint16_t i = 0u; i < s->count; i++) {
            if (!s->options[i]) continue;
            int16_t tw = 0, th = 0;
            egui_measure_text(ctx, s->options[i], st->font_size, &tw, &th);
            int32_t padded = (int32_t)tw + (EGUI_DESKTOP ? 24 : 16);
            if (padded > max_tw) max_tw = padded;
        }
    }
    *out_w = max_tw;
    *out_h = (int32_t)vr * (int32_t)rh;
}

/* ----- touch / wheel / keyboard input ----- */

/*
 * Begin a touch-drag on the roller (finger or mouse button down).
 *
 * Parameters:
 *   ctx - GUI context.
 *   idx - roller node index.
 *   x   - x coordinate in screen px (unused; the wheel is vertical only).
 *   y   - y coordinate in screen px, recorded as the drag origin.
 * Side effects: claims the slot if needed, stops any in-flight settle
 *               animation, records drag_start_y / drag_start_off and sets
 *               dragging = true, drag_moved = false.
 */
void egui__roller_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)x;
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    egui_anim_stop(ctx, idx, EGUI_ROLLER_ANIM_TAG);
    s->drag_start_y = y;
    s->drag_start_off = s->drag_offset;
    s->dragging = true;
    s->drag_moved = false;
}

/*
 * Move a touch-drag on the roller.
 *
 * Parameters:
 *   ctx - GUI context.
 *   idx - roller node index.
 *   x   - x coordinate in screen px (unused).
 *   y   - current y coordinate in screen px.
 * Side effects: may set s->drag_moved, s->drag_offset and call
 *               egui_invalidate_node().
 *
 * A drag is only considered "moved" once |dy| >= 4 px; smaller motions are
 * noise so a plain tap (touch_up without drag) is not misreported as a
 * fling. For non-infinite wheels the offset is clamped so the user cannot
 * fling past the first or last row by more than one third of a row.
 */
void egui__roller_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    (void)x;
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || !s->dragging || s->count == 0u) return;

    int32_t dy = (int32_t)y - (int32_t)s->drag_start_y;
    if (dy >= 4 || dy <= -4) s->drag_moved = true;
    if (!s->drag_moved) return;

    int16_t rh = 0;
    if (!roller_geom(ctx, idx, (GuiRect *)0, &rh, (int16_t *)0, (uint8_t *)0) || rh <= 0) return;

    int32_t off = s->drag_start_off + dy;
    if ((s->flags & EGUI_ROLLER_INFINITE) == 0u) {
        int32_t max_down = (int32_t)s->selected * rh + rh / 3;
        int32_t max_up = -((int32_t)(s->count - 1u - s->selected) * rh + rh / 3);
        if (off > max_down) off = max_down;
        if (off < max_up) off = max_up;
    }
    if (s->drag_offset != off) {
        s->drag_offset = off;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * End a touch-drag on the roller (finger up or released outside).
 *
 * Parameters:
 *   ctx    - GUI context.
 *   idx    - roller node index.
 *   x      - x coordinate in screen px (unused).
 *   y      - y coordinate in screen px where the finger lifted.
 *   inside - true if the release point is inside the node's bounds.
 * Side effects: clears dragging/drag_moved; snaps the selection to the
 *               nearest row; may start a 120 ms settle animation; fires
 *               s->on_change() when the selection changed.
 *
 * Snap logic:
 *   - No drag moved (plain tap): if the release was inside, compute how many
 *     rows away `y` is from the center row and step that many rows in one
 *     go; otherwise just reset the offset.
 *   - Drag moved: convert the final pixel offset into whole-row steps
 *     (toward the center), apply them, and animate any leftover sub-row
 *     residual to zero.
 */
void egui__roller_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside)
{
    (void)x;
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s) return;
    bool was_moved = s->drag_moved;
    s->dragging = false;
    s->drag_moved = false;

    if (s->count == 0u) {
        s->drag_offset = 0;
        egui_invalidate_node(ctx, idx);
        return;
    }

    int16_t rh = 0, cy = 0;
    if (!roller_geom(ctx, idx, (GuiRect *)0, &rh, &cy, (uint8_t *)0) || rh <= 0) {
        s->drag_offset = 0;
        return;
    }

    // Plain tap: step the selection by the number of rows between the
    // release point and the center row, if any.
    if (!was_moved) {
        if (inside) {
            int32_t rel_y = (int32_t)y - (int32_t)cy;
            int32_t half = (int32_t)rh / 2;
            int32_t step = 0;
            if (rel_y > half) {
                step = (rel_y + half) / rh;
            } else if (rel_y < -half) {
                step = -((-rel_y + half) / rh);
            }
            if (step != 0) {
                roller_step(ctx, idx, s, step);
                return;
            }
        }
        s->drag_offset = 0;
        egui_invalidate_node(ctx, idx);
        return;
    }

    // Drag ended: snap to the nearest row and animate the residual.
    int32_t off = s->drag_offset;
    int32_t steps = (off >= 0) ? -((off + rh / 2) / rh) : ((-off + rh / 2) / rh);
    uint16_t old_sel = s->selected;
    bool inf = (s->flags & EGUI_ROLLER_INFINITE) != 0u;
    uint16_t new_sel = roller_wrap_index((int32_t)old_sel + steps, s->count, inf);
    // For finite wheels only the actually-applied delta counts toward the
    // residual, since clamping may have swallowed part of the fling.
    int32_t applied = inf ? steps : ((int32_t)new_sel - (int32_t)old_sel);
    int32_t residual = off + applied * (int32_t)rh;

    s->selected = new_sel;
    if (residual != 0) {
        if (!egui_anim_start(ctx, idx, EGUI_ROLLER_ANIM_TAG, residual, 0, 120u,
                             EGUI_EASE_OUT_QUAD, roller_anim_step, (GuiAnimDoneFn)0)) {
            s->drag_offset = 0;
        } else {
            s->drag_offset = residual;
        }
    } else {
        s->drag_offset = 0;
    }
    egui_invalidate_node(ctx, idx);
    if (new_sel != old_sel && s->on_change) {
        s->on_change(idx, s->selected, ctx->user_data);
    }
}

/*
 * Handle a mouse-wheel event on the roller.
 *
 * Parameters:
 *   ctx - GUI context.
 *   idx - roller node index.
 *   dy  - wheel delta in px; sign convention: positive scrolls down
 *         (toward later options), negative scrolls up.
 * Return: true if the event was consumed (a slot with options existed).
 * Side effects: calls roller_step() with delta +1 or -1.
 */
bool egui__roller_wheel(GuiCtx *ctx, GuiIdx idx, int16_t dy)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || s->count == 0u || dy == 0) return false;
    roller_step(ctx, idx, s, (dy > 0) ? 1 : -1);
    return true;
}

/*
 * Handle a keyboard event on the roller.
 *
 * Parameters:
 *   ctx - GUI context.
 *   idx - roller node index.
 *   key - the key that was pressed (see GuiKey).
 * Side effects: may call roller_step(), egui_roller_set_selected() and
 *               therefore egui_invalidate_node() / s->on_change().
 *
 * Mapping:
 *   UP/LEFT    -1 row
 *   DOWN/RIGHT +1 row
 *   PAGE_UP    -visible_rows rows
 *   PAGE_DOWN  +visible_rows rows
 *   HOME       jump to index 0
 *   END        jump to index count-1
 */
void egui__roller_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || s->count == 0u) return;
    int32_t vr = (int32_t)roller_vis_rows(s);

    switch (key) {
    case EGUI_KEY_UP:
    case EGUI_KEY_LEFT:
        roller_step(ctx, idx, s, -1);
        break;
    case EGUI_KEY_DOWN:
    case EGUI_KEY_RIGHT:
        roller_step(ctx, idx, s, 1);
        break;
    case EGUI_KEY_PAGE_UP:
        roller_step(ctx, idx, s, -vr);
        break;
    case EGUI_KEY_PAGE_DOWN:
        roller_step(ctx, idx, s, vr);
        break;
    case EGUI_KEY_HOME:
        egui_roller_set_selected(ctx, idx, 0u);
        break;
    case EGUI_KEY_END:
        egui_roller_set_selected(ctx, idx, (uint16_t)(s->count - 1u));
        break;
    default:
        break;
    }
}

/* ----- paint ----- */

/*
 * Paint the roller node into a tile.
 *
 * Parameters:
 *   ctx    - const GUI context (font data for text).
 *   idx    - roller node index.
 *   buf    - [out] tile pixel buffer to rasterize into.
 *   stride - pitch of the tile row in pixels.
 *   tile   - rect of the tile being painted.
 *   clip   - clipping rect (intersection of tile with the node's visible
 *             area), already in screen coordinates.
 *   n      - the node's layout record (position, size, state flags).
 *   st     - resolved CSS for the node.
 * Side effects: writes pixels into `buf` via egui_draw_* and
 *               egui_paint_str_in_rect().
 *
 * Render order: background rounded rect -> border -> selection band +
 * top/bottom guide lines -> visible option labels (rows outside the band
 * are drawn dimmed).
 */
void egui__roller_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                        const GuiRect *tile, const GuiRect *clip,
                        const GuiNode *n, const CssComputed *st)
{
    // Background: CSS bg or white; border: CSS border, or the neutral
    // grey, or blue when the node holds keyboard focus.
    GuiColor bg = st->has_bg ? st->bg_color : roller_col(0xFFFFFFFFu, 0xFFFF);
    GuiColor bd = st->border_w ? st->border_color : roller_col(0xFFCBD5E1u, 0xBDF7);
    if (n->state & ST_FOCUSED) bd = roller_col(0xFF2563EBu, 0x231F);

    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    uint8_t rad = st->radius ? st->radius : (EGUI_DESKTOP ? 6u : 4u);
    egui_draw_rrect(buf, stride, tile, clip, nb, rad, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, rad,
                           st->border_w ? st->border_w : 1u, bd);

    GuiRect inner;
    int16_t rh = 0, cy = 0;
    uint8_t vr = 0u;
    if (!roller_geom(ctx, idx, &inner, &rh, &cy, &vr)) return;

    GuiRect body_clip;
    if (!egui__rect_intersect(inner, *clip, &body_clip)) return;

    // Selection band: a one-row-tall highlight centered on the middle row,
    // with 1-px guide lines on its top and bottom edges.
    GuiColor sel_band = roller_col(0xFFEFF6FFu, 0xE71F);
    GuiColor sel_line = roller_col(0xFF2563EBu, 0x231F);
    GuiRect band = { inner.x1, (int16_t)(cy - rh / 2), inner.x2, (int16_t)(cy - rh / 2 + rh - 1) };
    GuiRect band_draw;
    if (egui__rect_intersect(band, body_clip, &band_draw)) {
        egui_draw_rect(buf, stride, tile, &body_clip, band_draw, sel_band);
        egui_draw_line(buf, stride, tile, &body_clip, band.x1, band.y1, band.x2, band.y1, 1u, sel_line);
        egui_draw_line(buf, stride, tile, &body_clip, band.x1, band.y2, band.x2, band.y2, 1u, sel_line);
    }

    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    if (!s || !s->options || s->count == 0u) return;

    // Split the pixel-level drag_offset into a whole-row base_shift and a
    // sub-row remainder (sub_off) so labels can be positioned in one loop.
    bool inf = (s->flags & EGUI_ROLLER_INFINITE) != 0u;
    int32_t base_shift = 0;
    int32_t sub_off = s->drag_offset;
    if (sub_off >= rh || sub_off <= -rh) {
        base_shift = -(sub_off / rh);
        sub_off %= rh;
    }

    int32_t half_rows = (int32_t)(vr / 2u) + 1;
    GuiColor fg_base = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : roller_col(0xFF0F172Au, 0x0841);
    GuiColor fg_dim = roller_blend(fg_base, bg, 110u);
    uint8_t fs = st->font_size ? st->font_size : 0u;

    // Walk the visible rows around the center: k = -half_rows..+half_rows.
    for (int32_t k = -half_rows; k <= half_rows; k++) {
        int32_t raw_i = (int32_t)s->selected + base_shift + k;
        uint16_t opt_i = 0u;
        if (inf) {
            opt_i = roller_wrap_index(raw_i, s->count, true);
        } else {
            if (raw_i < 0 || raw_i >= (int32_t)s->count) continue;
            opt_i = (uint16_t)raw_i;
        }
        const char *label = s->options[opt_i];
        if (!label || !label[0]) continue;

        int32_t row_cy = (int32_t)cy + k * (int32_t)rh + sub_off;
        GuiRect rr = { inner.x1, (int16_t)(row_cy - rh / 2), inner.x2,
                       (int16_t)(row_cy - rh / 2 + rh - 1) };
        if (rr.y2 < body_clip.y1 || rr.y1 > body_clip.y2) continue;

        // Rows closer to the center than one third of a row get full-
        // intensity text; anything further out is dimmed to ~43% opacity.
        int32_t dist = row_cy - (int32_t)cy;
        if (dist < 0) dist = -dist;
        GuiColor col = (dist <= rh / 3) ? fg_base : fg_dim;
        egui_paint_str_in_rect(ctx, buf, stride, tile, &body_clip, rr,
                               label, fs, col, TEXT_ALIGN_CENTER);
    }
}

/* ----- public API ----- */

/*
 * Install the option array and the initial selection on a roller.
 *
 * Parameters:
 *   ctx      - GUI context.
 *   idx      - roller node index.
 *   options  - array of `count` C strings (may be 0 / empty).
 *   count    - number of options.
 *   selected - initial selected index, clamped into [0, count).
 * Return: true if a slot was claimed and the options were installed;
 *         false if the node is not a live roller or the pool is exhausted.
 * Side effects: writes s->options/count/selected, resets the drag state,
 *               stops any in-flight settle animation, requests a relayout
 *               (option labels change the measured width), invalidates the
 *               node.
 */
bool egui_roller_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                             uint16_t count, uint16_t selected)
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return false;
    s->options = options;
    s->count = count;
    s->selected = (count > 0u && selected < count) ? selected : 0u;
    s->drag_offset = 0;
    s->dragging = false;
    s->drag_moved = false;
    egui_anim_stop(ctx, idx, EGUI_ROLLER_ANIM_TAG);
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Programmatically set the selected index (no animation, no callback guard
 * against no-ops: the callback still fires only when the index actually
 * changed).
 *
 * Parameters:
 *   ctx   - GUI context.
 *   idx   - roller node index.
 *   index - desired index, clamped to [0, count-1].
 * Side effects: stops any settle animation, clears drag_offset, writes
 *               s->selected, invalidates the node, fires s->on_change()
 *               when the selection moved.
 */
void egui_roller_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index)
{
    GuiRollerSlot *s = find_roller_slot(ctx, idx);
    if (!s || s->count == 0u) return;
    if (index >= s->count) index = (uint16_t)(s->count - 1u);
    egui_anim_stop(ctx, idx, EGUI_ROLLER_ANIM_TAG);
    s->drag_offset = 0;
    if (s->selected == index) {
        egui_invalidate_node(ctx, idx);
        return;
    }
    s->selected = index;
    egui_invalidate_node(ctx, idx);
    if (s->on_change) s->on_change(idx, s->selected, ctx->user_data);
}

/*
 * Return the currently selected index, or 0 if the node has no roller slot.
 *
 * Parameters:
 *   ctx - const GUI context.
 *   idx - roller node index.
 * Return: selected index in [0, count).
 * Side effects: none.
 */
uint16_t egui_roller_get_selected(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    return s ? s->selected : 0u;
}

/*
 * Set how many option rows the wheel shows.
 *
 * Parameters:
 *   ctx  - GUI context.
 *   idx  - roller node index.
 *   rows - requested visible row count; clamped to [3, 9] and forced odd.
 * Side effects: writes s->visible_rows, requests a relayout (the wheel's
 *               height changes), invalidates the node.
 */
void egui_roller_set_visible_rows(GuiCtx *ctx, GuiIdx idx, uint8_t rows)
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    if (rows < 3u) rows = 3u;
    if (rows > 9u) rows = 9u;
    if ((rows & 1u) == 0u) rows++;
    s->visible_rows = rows;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

/*
 * Set the roller's behavior flags (currently EGUI_ROLLER_INFINITE).
 *
 * Parameters:
 *   ctx   - GUI context.
 *   idx   - roller node index.
 *   flags - new flag value (replaces the current one).
 * Side effects: writes s->flags, invalidates the node.
 */
void egui_roller_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
    egui_invalidate_node(ctx, idx);
}

/*
 * Return the roller's current flags, or 0 if no slot exists.
 *
 * Parameters:
 *   ctx - const GUI context.
 *   idx - roller node index.
 * Return: s->flags, or 0 if the node is not a live roller.
 * Side effects: none.
 */
uint8_t egui_roller_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRollerSlot *s = find_roller_slot_c(ctx, idx);
    return s ? s->flags : 0u;
}

/*
 * Register (or clear, with on_change = 0) the selection-change callback.
 *
 * Parameters:
 *   ctx       - GUI context.
 *   idx       - roller node index.
 *   on_change - invoked as on_change(idx, new_index, ctx->user_data) every
 *               time the selection changes; pass 0 to remove it.
 * Side effects: writes s->on_change.
 */
void egui_roller_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user))
{
    GuiRollerSlot *s = ensure_roller_slot(ctx, idx);
    if (!s) return;
    s->on_change = on_change;
}

/*
 * Return the screen-space rect of a visible row relative to the center row.
 *
 * Parameters:
 *   ctx      - const GUI context.
 *   idx      - roller node index.
 *   rel_row  - 0 = center (selected) row; +1 = one row below; -1 = one row
 *              above; any value beyond ±(visible_rows/2) may fall outside
 *              the inner rect and yield false.
 *   out_rect - [out] row rect (clipped to the inner content rect), or 0.
 * Return: true if the row intersects the inner rect; false otherwise.
 * Side effects: writes *out_rect on success.
 */
bool egui_roller_row_rect(const GuiCtx *ctx, GuiIdx idx, int8_t rel_row, GuiRect *out_rect)
{
    if (!out_rect) return false;
    GuiRect inner;
    int16_t rh = 0, cy = 0;
    if (!roller_geom(ctx, idx, &inner, &rh, &cy, (uint8_t *)0)) return false;

    int32_t row_cy = (int32_t)cy + (int32_t)rel_row * (int32_t)rh;
    int32_t y1 = row_cy - (int32_t)rh / 2;
    int32_t y2 = y1 + (int32_t)rh - 1;
    if (y2 < inner.y1 || y1 > inner.y2) return false;
    if (y1 < inner.y1) y1 = inner.y1;
    if (y2 > inner.y2) y2 = inner.y2;

    out_rect->x1 = inner.x1;
    out_rect->y1 = (int16_t)y1;
    out_rect->x2 = inner.x2;
    out_rect->y2 = (int16_t)y2;
    return true;
}
