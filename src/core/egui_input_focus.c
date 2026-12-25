/*
 * egui_input_focus.c - focus management and Tab/Shift+Tab focus traversal.
 */
#include "core/egui_internal.h"

/* ------------------------- focus management ------------------------- */
/**
 * Move keyboard focus to @p idx.  The previously focused node loses
 * ST_FOCUSED; the new node gains it.  Both nodes are invalidated.
 * Desktop: clears the IME composition buffer on focus change.
 *
 * @param ctx  Context.
 * @param idx  Node to focus, or EGUI_NULL_IDX to clear focus.
 * Side effects: updates ctx->focused_node; sets/clears ST_FOCUSED.
 */
void egui__set_focus(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || ctx->focused_node == idx) return;
#if EGUI_USE_OVERLAYS
    if (ctx->autocomplete.open && ctx->autocomplete.owner_node != EGUI_NULL_IDX &&
        idx != ctx->autocomplete.owner_node) {
        egui_autocomplete_close(ctx);
    }
#endif
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    if (ctx->focused_node != EGUI_NULL_IDX && egui__node_alive(ctx, ctx->focused_node)) {
        GuiIdx old = ctx->focused_node;
        if (ctx->pressed_node != old && (ctx->nodes[old].state & ST_PRESSED)) {
            egui__set_node_state_bit(ctx, old, ST_PRESSED, false);
        }
        egui__set_node_state_bit(ctx, old, ST_FOCUSED, false);
    }
    ctx->focused_node = idx;
    if (idx != EGUI_NULL_IDX && egui__node_alive(ctx, idx)) {
        egui__set_node_state_bit(ctx, idx, ST_FOCUSED, true);
    }
}

static bool is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx || !egui__node_alive(ctx, idx)) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (!egui__is_interactive_tag(n->tag)) return false;
    if (n->tag == TAG_KEYBOARD) return false;
#if EGUI_USE_ARC_LED
    if (n->tag == TAG_ARC && egui__arc_is_readonly(ctx, idx)) return false;
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    if (n->tag == TAG_CUSTOM && !egui__custom_is_focusable(ctx, idx)) return false;
#endif
    if (idx != ctx->root && n->parent == EGUI_NULL_IDX) return false;
    if (n->w <= 0 || n->h <= 0) return false;
    if (n->state & ST_DISABLED) return false;
    if (egui__ancestor_hidden_in_overlay(ctx, idx)) return false;
    GuiIdx ov = egui__node_overlay_ancestor(ctx, idx);
#if EGUI_USE_POPOVER_DRAWER
    if (egui_popover_is_open(ctx)) return ov == ctx->popover.node;
#endif
    GuiIdx mtop = egui_modal_top(ctx);
    if (mtop != EGUI_NULL_IDX) return ov == mtop;
#if EGUI_USE_POPOVER_DRAWER
    if (egui_drawer_is_open(ctx)) return ov == ctx->drawer.node;
#endif
    return ov == EGUI_NULL_IDX;
}

/**
 * Public wrapper around is_focusable for cross-TU access.
 */
bool egui__is_focusable(const GuiCtx *ctx, GuiIdx idx)
{
    return is_focusable(ctx, idx);
}

/**
 * Find the next focusable node in pool order (wrapping around).
 *
 * @param ctx   Context.
 * @param from  Current focus index, or EGUI_NULL_IDX for the first
 *              focusable node overall.
 * @return      Next focusable node, or EGUI_NULL_IDX if none.
 */
GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from)
{
    if (!ctx) return EGUI_NULL_IDX;
    /* focusable == visible, enabled TAG_BTN; walk in pool order, wrap around */
    GuiIdx first = EGUI_NULL_IDX, next = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!is_focusable(ctx, i)) continue;
        if (first == EGUI_NULL_IDX) first = i;
        if (from == EGUI_NULL_IDX) return first;
        if (i > from && next == EGUI_NULL_IDX) next = i;
    }
    return (next != EGUI_NULL_IDX) ? next : first;
}

/**
 * Move focus to the next focusable node (wrapping).  No-op if
 * there is only one focusable node or focus is already on it.
 *
 * @param ctx  Context.
 * Side effects: calls set_focus; invalidates old and new nodes.
 */
void egui_input_focus_next(GuiCtx *ctx)
{
    if (!ctx) return;
    GuiIdx nxt = egui_focus_next_from(ctx, ctx->focused_node);
    if (nxt == EGUI_NULL_IDX) {
        if (ctx->focused_node != EGUI_NULL_IDX && !is_focusable(ctx, ctx->focused_node)) {
            egui__set_focus(ctx, EGUI_NULL_IDX);
        }
        return;
    }
    if (nxt == ctx->focused_node) return;
    egui__set_focus(ctx, nxt);
}

/**
 * Find the previous focusable node in pool order (wrapping around).
 *
 * @param ctx   Context.
 * @param from  Current focus index.
 * @return      Previous focusable node, or EGUI_NULL_IDX.
 */
GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from)
{
    if (!ctx) return EGUI_NULL_IDX;
    GuiIdx last = EGUI_NULL_IDX, prev = EGUI_NULL_IDX;
    for (GuiIdx i = 0; i < ctx->node_count; i++) {
        if (!is_focusable(ctx, i)) continue;
        last = i;
        if (from != EGUI_NULL_IDX && i < from) prev = i;
    }
    return (prev != EGUI_NULL_IDX) ? prev : last;
}

/**
 * Move focus to the previous focusable node (wrapping).
 *
 * @param ctx  Context.
 * Side effects: calls set_focus; invalidates old and new nodes.
 */
void egui_input_focus_prev(GuiCtx *ctx)
{
    if (!ctx) return;
    GuiIdx prv = egui_focus_prev_from(ctx, ctx->focused_node);
    if (prv == EGUI_NULL_IDX) {
        if (ctx->focused_node != EGUI_NULL_IDX && !is_focusable(ctx, ctx->focused_node)) {
            egui__set_focus(ctx, EGUI_NULL_IDX);
        }
        return;
    }
    if (prv == ctx->focused_node) return;
    egui__set_focus(ctx, prv);
}


