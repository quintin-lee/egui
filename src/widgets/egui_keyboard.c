/*
 * egui_keyboard.c - on-screen virtual keyboard widget (TAG_KEYBOARD).
 *
 * Implements a touch-friendly 4-row QWERTY layout that inserts text into a
 * target widget (input / textarea / combobox).  The widget keeps all per-node
 * state in one of the fixed GuiKeyboardSlot slots on the context; it never
 * allocates.
 *
 * The key geometry is computed dynamically from the node rectangle in
 * egui_keyboard_key_rect(): rows are split evenly across the inner height,
 * and columns are distributed by the per-key "weight" of each mode's row
 * table, so wide keys such as "Space" (weight 10) span more pixels than a
 * letter (weight 2).
 *
 * State machine (all in GuiKeyboardSlot):
 *   - mode          current layout: EGUI_KB_LOWER / UPPER / SYMBOLS / NUMPAD.
 *   - pressed_*     the (row, col) under the finger since touch_down; -1 = none.
 *   - hover_*       the (row, col) the pointer is over, or -1 when the pointer
 *                   is not on any key.  While the pointer stays inside the
 *                   keyboard it is tracked with the "pressed" key, so a swipe
 *                   across keys re-targets the finger.
 *   - on_key        optional per-keypress observer, called with the label.
 *   - on_submit     optional callback fired after an "OK" press.
 *
 * Pressed-key activation (kb_activate_key) injects the label through
 * egui_input_text()/egui_input_key() so the target widget behaves exactly as
 * if a physical key had been pressed.  Text targets are resolved by
 * kb_resolve_target(): an explicit target wins; otherwise the currently
 * focused node is used when it is a text target.
 */
#include "core/egui_internal.h"

#if EGUI_USE_KEYBOARD

/* ----- Key layout tables ----- */

/* Semantics of a physical key position.  A plain KB_KEY_CHAR key inserts its
 * label into the resolved text target; the other kinds change state:
 *   KB_KEY_SHIFT     toggles EGUI_KB_UPPER / EGUI_KB_LOWER,
 *   KB_KEY_MODE_SYM  switches to the symbol layout,
 *   KB_KEY_MODE_NUM  switches to the numpad layout,
 *   KB_KEY_MODE_ABC  switches back to the letter (lower) layout,
 *   KB_KEY_SPACE     inserts a single space,
 *   KB_KEY_BKSP      synthesizes a Backspace keydown+keyup,
 *   KB_KEY_ENTER     synthesizes an Enter keydown+keyup and fires on_submit.
 */
typedef enum {
    KB_KEY_CHAR = 0,
    KB_KEY_SPACE = 1,
    KB_KEY_BKSP = 2,
    KB_KEY_ENTER = 3,
    KB_KEY_SHIFT = 4,
    KB_KEY_MODE_SYM = 5,
    KB_KEY_MODE_NUM = 6,
    KB_KEY_MODE_ABC = 7
} KbKeyKind;

/* Definition of one key position in a layout row:
 *   label  - 0-terminated text painted on the key ("q", "SH", "Space", "OK"...).
 *   weight - relative width share inside the row; columns are scaled so that
 *            sum(weight) across the row fills the available width.
 *   kind   - KbKeyKind semantics of this position.
 */
typedef struct {
    const char *label;
    uint8_t weight;
    uint8_t kind;
} KbKeyDef;

/* Every layout has exactly 4 rows; up to 10 columns (lower/symbol row 0). */
#define KB_ROW_COUNT 4u
#define KB_MAX_COLS 10u

/* Lower (QWERTY) layout, one row per table entry.
 * Row 0: QWERTYUIOP, row 1: ASDFGHJKL,
 * row 2: shift + ZXCVBNM + backspace,
 * row 3: "123" mode key, wide space, ".", "OK" submit.
 */
static const KbKeyDef k_kb_lower[KB_ROW_COUNT][KB_MAX_COLS] = {{{"q", 2u, KB_KEY_CHAR},
                                                                {"w", 2u, KB_KEY_CHAR},
                                                                {"e", 2u, KB_KEY_CHAR},
                                                                {"r", 2u, KB_KEY_CHAR},
                                                                {"t", 2u, KB_KEY_CHAR},
                                                                {"y", 2u, KB_KEY_CHAR},
                                                                {"u", 2u, KB_KEY_CHAR},
                                                                {"i", 2u, KB_KEY_CHAR},
                                                                {"o", 2u, KB_KEY_CHAR},
                                                                {"p", 2u, KB_KEY_CHAR}},
                                                               {{"a", 2u, KB_KEY_CHAR},
                                                                {"s", 2u, KB_KEY_CHAR},
                                                                {"d", 2u, KB_KEY_CHAR},
                                                                {"f", 2u, KB_KEY_CHAR},
                                                                {"g", 2u, KB_KEY_CHAR},
                                                                {"h", 2u, KB_KEY_CHAR},
                                                                {"j", 2u, KB_KEY_CHAR},
                                                                {"k", 2u, KB_KEY_CHAR},
                                                                {"l", 2u, KB_KEY_CHAR}},
                                                               {{"SH", 3u, KB_KEY_SHIFT},
                                                                {"z", 2u, KB_KEY_CHAR},
                                                                {"x", 2u, KB_KEY_CHAR},
                                                                {"c", 2u, KB_KEY_CHAR},
                                                                {"v", 2u, KB_KEY_CHAR},
                                                                {"b", 2u, KB_KEY_CHAR},
                                                                {"n", 2u, KB_KEY_CHAR},
                                                                {"m", 2u, KB_KEY_CHAR},
                                                                {"<-", 3u, KB_KEY_BKSP}},
                                                               {{"123", 4u, KB_KEY_MODE_SYM},
                                                                {"Space", 10u, KB_KEY_SPACE},
                                                                {".", 2u, KB_KEY_CHAR},
                                                                {"OK", 4u, KB_KEY_ENTER}}};
/* Number of valid columns per row of the lower layout (10, 9, 9, 4). */
static const uint8_t k_kb_lower_cols[KB_ROW_COUNT] = {10u, 9u, 9u, 4u};

/* Upper-case variant of the lower layout: identical geometry, capitalized
 * labels, and the shift key shows "sh" instead of "SH".  The per-row
 * column counts are the same, so k_kb_lower_cols is reused for it.
 */
static const KbKeyDef k_kb_upper[KB_ROW_COUNT][KB_MAX_COLS] = {{{"Q", 2u, KB_KEY_CHAR},
                                                                {"W", 2u, KB_KEY_CHAR},
                                                                {"E", 2u, KB_KEY_CHAR},
                                                                {"R", 2u, KB_KEY_CHAR},
                                                                {"T", 2u, KB_KEY_CHAR},
                                                                {"Y", 2u, KB_KEY_CHAR},
                                                                {"U", 2u, KB_KEY_CHAR},
                                                                {"I", 2u, KB_KEY_CHAR},
                                                                {"O", 2u, KB_KEY_CHAR},
                                                                {"P", 2u, KB_KEY_CHAR}},
                                                               {{"A", 2u, KB_KEY_CHAR},
                                                                {"S", 2u, KB_KEY_CHAR},
                                                                {"D", 2u, KB_KEY_CHAR},
                                                                {"F", 2u, KB_KEY_CHAR},
                                                                {"G", 2u, KB_KEY_CHAR},
                                                                {"H", 2u, KB_KEY_CHAR},
                                                                {"J", 2u, KB_KEY_CHAR},
                                                                {"K", 2u, KB_KEY_CHAR},
                                                                {"L", 2u, KB_KEY_CHAR}},
                                                               {{"sh", 3u, KB_KEY_SHIFT},
                                                                {"Z", 2u, KB_KEY_CHAR},
                                                                {"X", 2u, KB_KEY_CHAR},
                                                                {"C", 2u, KB_KEY_CHAR},
                                                                {"V", 2u, KB_KEY_CHAR},
                                                                {"B", 2u, KB_KEY_CHAR},
                                                                {"N", 2u, KB_KEY_CHAR},
                                                                {"M", 2u, KB_KEY_CHAR},
                                                                {"<-", 3u, KB_KEY_BKSP}},
                                                               {{"123", 4u, KB_KEY_MODE_SYM},
                                                                {"Space", 10u, KB_KEY_SPACE},
                                                                {".", 2u, KB_KEY_CHAR},
                                                                {"OK", 4u, KB_KEY_ENTER}}};

/* Symbols layout.  Row 0: 0-9, row 1: common punctuation,
 * row 2: NUM mode key + more punctuation + backspace,
 * row 3: "ABC" back-to-letters key, space, ".", "OK".
 */
static const KbKeyDef k_kb_symbols[KB_ROW_COUNT][KB_MAX_COLS] = {{{"1", 2u, KB_KEY_CHAR},
                                                                  {"2", 2u, KB_KEY_CHAR},
                                                                  {"3", 2u, KB_KEY_CHAR},
                                                                  {"4", 2u, KB_KEY_CHAR},
                                                                  {"5", 2u, KB_KEY_CHAR},
                                                                  {"6", 2u, KB_KEY_CHAR},
                                                                  {"7", 2u, KB_KEY_CHAR},
                                                                  {"8", 2u, KB_KEY_CHAR},
                                                                  {"9", 2u, KB_KEY_CHAR},
                                                                  {"0", 2u, KB_KEY_CHAR}},
                                                                 {{"-", 2u, KB_KEY_CHAR},
                                                                  {"/", 2u, KB_KEY_CHAR},
                                                                  {":", 2u, KB_KEY_CHAR},
                                                                  {";", 2u, KB_KEY_CHAR},
                                                                  {"(", 2u, KB_KEY_CHAR},
                                                                  {")", 2u, KB_KEY_CHAR},
                                                                  {"$", 2u, KB_KEY_CHAR},
                                                                  {"&", 2u, KB_KEY_CHAR},
                                                                  {"@", 2u, KB_KEY_CHAR},
                                                                  {"\"", 2u, KB_KEY_CHAR}},
                                                                 {{"NUM", 3u, KB_KEY_MODE_NUM},
                                                                  {",", 2u, KB_KEY_CHAR},
                                                                  {"?", 2u, KB_KEY_CHAR},
                                                                  {"!", 2u, KB_KEY_CHAR},
                                                                  {"'", 2u, KB_KEY_CHAR},
                                                                  {"_", 2u, KB_KEY_CHAR},
                                                                  {"+", 2u, KB_KEY_CHAR},
                                                                  {"=", 2u, KB_KEY_CHAR},
                                                                  {"<-", 3u, KB_KEY_BKSP}},
                                                                 {{"ABC", 4u, KB_KEY_MODE_ABC},
                                                                  {"Space", 10u, KB_KEY_SPACE},
                                                                  {".", 2u, KB_KEY_CHAR},
                                                                  {"OK", 4u, KB_KEY_ENTER}}};
/* Per-row column counts of the symbols layout (10, 10, 9, 4). */
static const uint8_t k_kb_symbols_cols[KB_ROW_COUNT] = {10u, 10u, 9u, 4u};

/* 4x4 numpad layout: calculator-style digit grid with "-" and "." operators,
 * an "ABC" key back to letters and an "OK" submit key.
 */
static const KbKeyDef k_kb_numpad[KB_ROW_COUNT][KB_MAX_COLS] = {{{"7", 2u, KB_KEY_CHAR},
                                                                 {"8", 2u, KB_KEY_CHAR},
                                                                 {"9", 2u, KB_KEY_CHAR},
                                                                 {"<-", 2u, KB_KEY_BKSP}},
                                                                {{"4", 2u, KB_KEY_CHAR},
                                                                 {"5", 2u, KB_KEY_CHAR},
                                                                 {"6", 2u, KB_KEY_CHAR},
                                                                 {"-", 2u, KB_KEY_CHAR}},
                                                                {{"1", 2u, KB_KEY_CHAR},
                                                                 {"2", 2u, KB_KEY_CHAR},
                                                                 {"3", 2u, KB_KEY_CHAR},
                                                                 {".", 2u, KB_KEY_CHAR}},
                                                                {{"ABC", 2u, KB_KEY_MODE_ABC},
                                                                 {"0", 2u, KB_KEY_CHAR},
                                                                 {"+", 2u, KB_KEY_CHAR},
                                                                 {"OK", 2u, KB_KEY_ENTER}}};
/* Per-row column counts of the numpad layout (4 for every row). */
static const uint8_t k_kb_numpad_cols[KB_ROW_COUNT] = {4u, 4u, 4u, 4u};

/* ----- Color helper ----- */

/* ----- Slot management ----- */

/*
 * Zero a keyboard slot back to its pristine state.
 *   - node/target  -> EGUI_NULL_IDX (no owning widget, no text target yet),
 *   - mode         -> EGUI_KB_LOWER, flags -> EGUI_KB_AUTO_LOWER,
 *   - pressed/hover row/col -> -1 (nothing pressed / nothing under the pointer),
 *   - on_key/on_submit -> NULL.
 * The caller must re-set s->node afterwards when claiming the slot.
 */
static void kb_reset_slot(GuiKeyboardSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->target = EGUI_NULL_IDX;
    s->mode = (uint8_t)EGUI_KB_LOWER;
    s->flags = EGUI_KB_AUTO_LOWER;
    s->pressed_row = -1;
    s->pressed_col = -1;
    s->hover_row = -1;
    s->hover_col = -1;
    s->on_key = (void (*)(GuiIdx, const char *, void *))0;
    s->on_submit = (void (*)(GuiIdx, GuiIdx, void *))0;
}

EGUI_DECLARE_SLOT(kb_slot, GuiKeyboardSlot, keyboards, TAG_KEYBOARD, EGUI_MAX_KEYBOARDS,
                  kb_reset_slot)

/*
 * Resolve the key table of one row of a layout mode.
 * Params: mode - keyboard mode (EGUI_KB_LOWER/UPPER/SYMBOLS/NUMPAD);
 *          row  - 0..KB_ROW_COUNT-1;
 *          out_cols - optional out-param: valid key count of this row.
 * Returns: pointer into the matching k_kb_* table, or NULL when row is
 *          out of range (out_cols, when given, is then set to 0).
 * Note: EGUI_KB_UPPER reuses k_kb_lower_cols for its column counts.
 */
static const KbKeyDef *kb_row_defs(GuiKeyboardMode mode, uint8_t row, uint8_t *out_cols)
{
    if (row >= KB_ROW_COUNT) {
        if (out_cols) *out_cols = 0u;
        return (const KbKeyDef *)0;
    }
    switch (mode) {
    case EGUI_KB_UPPER:
        if (out_cols) *out_cols = k_kb_lower_cols[row];
        return k_kb_upper[row];
    case EGUI_KB_SYMBOLS:
        if (out_cols) *out_cols = k_kb_symbols_cols[row];
        return k_kb_symbols[row];
    case EGUI_KB_NUMPAD:
        if (out_cols) *out_cols = k_kb_numpad_cols[row];
        return k_kb_numpad[row];
    case EGUI_KB_LOWER:
    default:
        if (out_cols) *out_cols = k_kb_lower_cols[row];
        return k_kb_lower[row];
    }
}

/*
 * Find which key (row, col) a point inside the keyboard falls on.
 * Params: ctx/idx - the keyboard node; mode - active layout;
 *          (x, y) - pointer position in screen pixels.
 * Out-params: out_row/out_col - the hit row/col, or -1/-1 when the point is
 *          outside every key rect (gaps, padding).
 * Iterates the live geometry via egui_keyboard_key_rect() so it always
 * agrees with what is painted.
 */
static void kb_hit_key(const GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode, int16_t x, int16_t y,
                       int8_t *out_row, int8_t *out_col)
{
    *out_row = -1;
    *out_col = -1;
    uint8_t rc = egui_keyboard_row_count(mode);
    for (uint8_t r = 0u; r < rc; r++) {
        uint8_t cc = egui_keyboard_col_count(mode, r);
        for (uint8_t c = 0u; c < cc; c++) {
            GuiRect kr;
            if (egui_keyboard_key_rect(ctx, idx, r, c, &kr) && egui__pt_in_rect(kr, x, y)) {
                *out_row = (int8_t)r;
                *out_col = (int8_t)c;
                return;
            }
        }
    }
}

/*
 * Decide whether a node can receive typed text from the keyboard.
 * Returns: true only for live, enabled TAG_INPUT, TAG_TEXTAREA or
 *          TAG_COMBOBOX nodes.
 */
static bool kb_is_text_target(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return false;
    const GuiNode *tn = &ctx->nodes[idx];
    if (tn->state & ST_DISABLED) return false;
    return tn->tag == TAG_INPUT || tn->tag == TAG_TEXTAREA || tn->tag == TAG_COMBOBOX;
}

/*
 * Resolve the text node that key presses are injected into.
 * Returns: s->target when it is a valid text target (focus is forced onto it);
 *          otherwise ctx->focused_node when that focus is itself a text
 *          target; otherwise EGUI_NULL_IDX (keystrokes are dropped).
 * Side effect: may move focus via egui__set_focus().
 */
static GuiIdx kb_resolve_target(GuiCtx *ctx, GuiKeyboardSlot *s)
{
    if (kb_is_text_target(ctx, s->target) && egui__is_focusable(ctx, s->target)) {
        egui__set_focus(ctx, s->target);
        return s->target;
    }
    if (kb_is_text_target(ctx, ctx->focused_node) && egui__is_focusable(ctx, ctx->focused_node)) {
        return ctx->focused_node;
    }
    return EGUI_NULL_IDX;
}

/*
 * Execute a completed key press on the keyboard.
 * Params: ctx - context; idx - keyboard node; s - its slot (already found);
 *          row/col - the key position that was pressed and released.
 * Dispatches on the key kind of the current mode's table:
 *   - letters/symbols: inject the label with egui_input_text() into the
 *     resolved target; with EGUI_KB_AUTO_LOWER set, a press in UPPER mode
 *     reverts the layout back to lower after the character.
 *   - SPACE: inject a " " through egui_input_text().
 *   - BKSP / ENTER: synthesize a keydown+keyup pair via egui_input_key();
 *     ENTER additionally fires s->on_submit(idx, target, user_data).
 *   - SHIFT / mode keys: only change s->mode and invalidate the node.
 * Finally s->on_key is always notified with the key's label.
 * Side effects: may change focus, inject input into a target widget, mutate
 *          s->mode and invalidate the keyboard node.
 */
static void kb_activate_key(GuiCtx *ctx, GuiIdx idx, GuiKeyboardSlot *s, uint8_t row, uint8_t col)
{
    uint8_t cols = 0u;
    const KbKeyDef *defs = kb_row_defs((GuiKeyboardMode)s->mode, row, &cols);
    if (!defs || col >= cols) return;
    const KbKeyDef *kd = &defs[col];
    GuiIdx target = EGUI_NULL_IDX;

    switch (kd->kind) {
    case KB_KEY_SHIFT:
        s->mode =
            (s->mode == (uint8_t)EGUI_KB_UPPER) ? (uint8_t)EGUI_KB_LOWER : (uint8_t)EGUI_KB_UPPER;
        egui_invalidate_node(ctx, idx);
        break;
    case KB_KEY_MODE_SYM:
        s->mode = (uint8_t)EGUI_KB_SYMBOLS;
        egui_invalidate_node(ctx, idx);
        break;
    case KB_KEY_MODE_NUM:
        s->mode = (uint8_t)EGUI_KB_NUMPAD;
        egui_invalidate_node(ctx, idx);
        break;
    case KB_KEY_MODE_ABC:
        s->mode = (uint8_t)EGUI_KB_LOWER;
        egui_invalidate_node(ctx, idx);
        break;
    case KB_KEY_CHAR:
        target = kb_resolve_target(ctx, s);
        if (target != EGUI_NULL_IDX) {
            egui_input_text(ctx, kd->label);
            s = find_kb_slot(ctx, idx);
            if (!s) return;
        }
        if (s->mode == (uint8_t)EGUI_KB_UPPER && (s->flags & EGUI_KB_AUTO_LOWER) != 0u) {
            s->mode = (uint8_t)EGUI_KB_LOWER;
            egui_invalidate_node(ctx, idx);
        }
        break;
    case KB_KEY_SPACE:
        target = kb_resolve_target(ctx, s);
        if (target != EGUI_NULL_IDX) {
            egui_input_text(ctx, " ");
            s = find_kb_slot(ctx, idx);
            if (!s) return;
        }
        break;
    case KB_KEY_BKSP:
        target = kb_resolve_target(ctx, s);
        if (target != EGUI_NULL_IDX) {
            egui_input_key(ctx, EGUI_KEY_BACKSPACE, true);
            egui_input_key(ctx, EGUI_KEY_BACKSPACE, false);
            s = find_kb_slot(ctx, idx);
            if (!s) return;
        }
        break;
    case KB_KEY_ENTER:
        target = kb_resolve_target(ctx, s);
        if (target != EGUI_NULL_IDX) {
            egui_input_key(ctx, EGUI_KEY_ENTER, true);
            egui_input_key(ctx, EGUI_KEY_ENTER, false);
            s = find_kb_slot(ctx, idx);
            if (!s) return;
        }
        if (s->on_submit) {
            s->on_submit(idx, target, ctx->user_data);
            s = find_kb_slot(ctx, idx);
            if (!s) return;
        }
        break;
    default:
        break;
    }

    if (s->on_key) {
        s->on_key(idx, kd->label, ctx->user_data);
    }
}

/* ----- Lifecycle ----- */

/*
 * Initialize all keyboard slots of the context (called from egui__init).
 * Resets every entry of ctx->keyboards to the pristine state; no node link.
 */
void egui__keyboard_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_KEYBOARDS; i++) {
        kb_reset_slot(&ctx->keyboards[i]);
    }
}

/*
 * Release any state held for a destroyed node.
 * Params: idx - the node that is going away.
 * Resets the slot that claims `idx` as its node, and clears the target field
 * of every other slot that pointed at `idx` (so stale targets never fire).
 */
void egui__keyboard_free(GuiCtx *ctx, GuiIdx idx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_KEYBOARDS; i++) {
        if (ctx->keyboards[i].node == idx) {
            kb_reset_slot(&ctx->keyboards[i]);
        } else if (ctx->keyboards[i].target == idx) {
            ctx->keyboards[i].target = EGUI_NULL_IDX;
        }
    }
}

/* ----- Pointer events ----- */

/*
 * Track the pointer over the keyboard (mouse move / touch drag without press).
 * Params: (x, y) - pointer position in screen pixels.
 * Hit-tests with kb_hit_key() in the current mode; only rewrites
 * hover_row/hover_col and invalidates the node when the hit key actually
 * changed, to avoid repaint churn.
 */
void egui__keyboard_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    int8_t hr = -1, hc = -1;
    kb_hit_key(ctx, idx, (GuiKeyboardMode)s->mode, x, y, &hr, &hc);
    if (s->hover_row != hr || s->hover_col != hc) {
        s->hover_row = hr;
        s->hover_col = hc;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Drop the hover highlight (pointer left the keyboard entirely).
 * Only rewrites state and invalidates when a hover key was actually set.
 */
void egui__keyboard_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiKeyboardSlot *s = find_kb_slot(ctx, idx);
    if (!s) return;
    if (s->hover_row != -1 || s->hover_col != -1) {
        s->hover_row = -1;
        s->hover_col = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Pointer/touch pressed somewhere on the keyboard.
 * Params: (x, y) - press position in screen pixels.
 * Records the pressed key in pressed_row/pressed_col (-1/-1 when the press
 * landed on a gap).  A press outside any key still counts as an active
 * touch so the release path can tell "pressed and released" apart.
 */
void egui__keyboard_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    int8_t pr = -1, pc = -1;
    kb_hit_key(ctx, idx, (GuiKeyboardMode)s->mode, x, y, &pr, &pc);
    if (s->pressed_row != pr || s->pressed_col != pc) {
        s->pressed_row = pr;
        s->pressed_col = pc;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Finger still down, moved to a new position (swipe across keys).
 * Only acts when a press was registered (pressed_row >= 0); re-targets the
 * hover/pressed key to the key under the new position so the user can
 * swipe between keys without lifting the finger.
 */
void egui__keyboard_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiKeyboardSlot *s = find_kb_slot(ctx, idx);
    if (!s || s->pressed_row < 0) return;
    int8_t hr = -1, hc = -1;
    kb_hit_key(ctx, idx, (GuiKeyboardMode)s->mode, x, y, &hr, &hc);
    if (s->hover_row != hr || s->hover_col != hc) {
        s->hover_row = hr;
        s->hover_col = hc;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Finger lifted.
 * Params: (x, y) - release position; inside - true when the release point
 *          is still within the keyboard's node rect.
 * The key fires only when it was both pressed and released on the same key
 * position (rr == pr && rc == pc) - a swipe off the key releases without
 * typing.  The press state is always cleared and the node repainted.
 */
void egui__keyboard_touch_up(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y, bool inside)
{
    GuiKeyboardSlot *s = find_kb_slot(ctx, idx);
    if (!s) return;
    int8_t pr = s->pressed_row;
    int8_t pc = s->pressed_col;
    s->pressed_row = -1;
    s->pressed_col = -1;
    egui_invalidate_node(ctx, idx);
    if (!inside || pr < 0 || pc < 0) return;

    int8_t rr = -1, rc = -1;
    kb_hit_key(ctx, idx, (GuiKeyboardMode)s->mode, x, y, &rr, &rc);
    if (rr == pr && rc == pc) {
        kb_activate_key(ctx, idx, s, (uint8_t)pr, (uint8_t)pc);
    }
}

/*
 * Paint the keyboard node.
 * Draws the panel (rounded rect + border) using the resolved CSS styles
 * from st, falling back to hard-coded defaults (panel #E2E8F0, border
 * #CBD5E1, 4px radius / 1px border).  Then every row/column of the active
 * mode is painted:
 *   - normal letter keys: white fill, dark label;
 *   - function keys (shift / mode / space / backspace): light-gray fill;
 *   - "OK" enter key: blue (#2563EB) fill, white label;
 *   - pressed keys / active shift: darker blue fill, white label;
 *   - hovered key (not pressed): light-blue fill.
 * A 1px key border (#94A3B8) is drawn around each key.
 * The label font size is st->font_size (0 = default).
 */
void egui__keyboard_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    GuiKeyboardMode mode = s ? (GuiKeyboardMode)s->mode : EGUI_KB_LOWER;

    // Panel chrome: use CSS values when present, otherwise built-in defaults.
    GuiColor panel_bg = st->has_bg ? st->bg_color : EGUI_COL(0xE2, 0xE8, 0xF0);
    GuiColor panel_bd = st->border_w ? st->border_color : EGUI_COL(0xCB, 0xD5, 0xE1);
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    egui_draw_rrect(buf, stride, tile, clip, nb, st->radius ? st->radius : 4u, panel_bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius ? st->radius : 4u,
                           st->border_w ? st->border_w : 1u, panel_bd);

    // Key fills / labels per visual state (see the paint doc above).
    GuiColor key_bg = EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor key_fn = EGUI_COL(0xCB, 0xD5, 0xE1);
    GuiColor key_hover = EGUI_COL(0xEF, 0xF6, 0xFF);
    GuiColor key_press = EGUI_COL(0x25, 0x63, 0xEB);
    GuiColor key_ok = EGUI_COL(0x25, 0x63, 0xEB);
    GuiColor key_ok_press = EGUI_COL(0x1D, 0x4E, 0xD8);
    GuiColor key_bd = EGUI_COL(0x94, 0xA3, 0xB8);
    GuiColor fg_norm =
        (st->text_color != EGUI_COLOR_WHITE) ? st->text_color : EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor fg_inv = EGUI_COL(0xFF, 0xFF, 0xFF);

    uint8_t fs = st->font_size ? st->font_size : 0u;
    uint8_t rc = egui_keyboard_row_count(mode);
    uint8_t kr_rad = EGUI_DESKTOP ? 4u : 2u;

    for (uint8_t r = 0u; r < rc; r++) {
        uint8_t cols = 0u;
        const KbKeyDef *defs = kb_row_defs(mode, r, &cols);
        if (!defs) continue;
        for (uint8_t c = 0u; c < cols; c++) {
            GuiRect kr;
            if (!egui_keyboard_key_rect(ctx, idx, r, c, &kr)) continue;
            bool is_press = (s && s->pressed_row == (int8_t)r && s->pressed_col == (int8_t)c);
            bool is_hover =
                (!is_press && s && s->hover_row == (int8_t)r && s->hover_col == (int8_t)c);
            uint8_t kind = defs[c].kind;
            bool is_ok = (kind == KB_KEY_ENTER);
            // "function" keys: everything that is neither a plain letter nor space,
            // except the blue OK key which gets its own color.
            bool is_fn = (kind != KB_KEY_CHAR && kind != KB_KEY_SPACE && !is_ok);
            // The shift key looks pressed when the upper layout is active.
            bool shift_active = (kind == KB_KEY_SHIFT && mode == EGUI_KB_UPPER);

            // Fill priority: OK (blue, darker when pressed) > pressed/active-shift >
            // hover > function-gray > white.  Labels on blue fills use inverted fg.
            GuiColor fill = is_ok                        ? (is_press ? key_ok_press : key_ok)
                            : (is_press || shift_active) ? key_press
                            : is_hover                   ? key_hover
                            : is_fn                      ? key_fn
                                                         : key_bg;
            GuiColor txt_c = (is_ok || is_press || shift_active) ? fg_inv : fg_norm;

            egui_draw_rrect(buf, stride, tile, clip, kr, kr_rad, fill);
            egui_draw_rrect_border(buf, stride, tile, clip, kr, kr_rad, 1u, key_bd);
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, kr, defs[c].label, fs, txt_c,
                                   TEXT_ALIGN_CENTER);
        }
    }
}

/* ----- Public configuration API ----- */

/*
 * Configure a keyboard node in one shot.
 * Params: mode - initial layout (clamped to EGUI_KB_LOWER..EGUI_KB_NUMPAD);
 *         target - the text node that key presses are injected into, or
 *                 EGUI_NULL_IDX to fall back to the focused node.  Invalid
 *                 targets (not input/textarea/combobox, or disabled) are
 *                 stored as EGUI_NULL_IDX.
 * Returns: true on success, false when the node is not a live keyboard.
 * Side effects: resets press/hover state and invalidates the node.
 */
bool egui_keyboard_configure(GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode, GuiIdx target)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return false;
    s->mode = (uint8_t)((mode <= EGUI_KB_NUMPAD) ? mode : EGUI_KB_LOWER);
    s->target = kb_is_text_target(ctx, target) ? target : EGUI_NULL_IDX;
    s->pressed_row = -1;
    s->pressed_col = -1;
    s->hover_row = -1;
    s->hover_col = -1;
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Switch the active layout.  No-op (and cheap) when the mode already is
 * `mode`.  An out-of-range mode (> EGUI_KB_NUMPAD) is ignored.
 * A mode switch clears press/hover because the key under the pointer has
 * changed meaning (or disappeared).
 */
void egui_keyboard_set_mode(GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s || mode > EGUI_KB_NUMPAD) return;
    if (s->mode == (uint8_t)mode) return;
    s->mode = (uint8_t)mode;
    s->pressed_row = -1;
    s->pressed_col = -1;
    s->hover_row = -1;
    s->hover_col = -1;
    egui_invalidate_node(ctx, idx);
}

/*
 * Get the active layout.  Defaults to EGUI_KB_LOWER when the node has no
 * claimed slot yet.
 */
GuiKeyboardMode egui_keyboard_get_mode(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    return s ? (GuiKeyboardMode)s->mode : EGUI_KB_LOWER;
}

/*
 * Set the explicit text target.  Same validation as egui_keyboard_configure:
 * only a live, enabled input/textarea/combobox is accepted; anything else
 * (including EGUI_NULL_IDX) stores EGUI_NULL_IDX.
 */
void egui_keyboard_set_target(GuiCtx *ctx, GuiIdx idx, GuiIdx target)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    s->target = kb_is_text_target(ctx, target) ? target : EGUI_NULL_IDX;
}

/*
 * Get the stored text target; EGUI_NULL_IDX when unset/invalid.
 */
GuiIdx egui_keyboard_get_target(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    return s ? s->target : EGUI_NULL_IDX;
}

/*
 * Set behavior flags.  Currently only EGUI_KB_AUTO_LOWER is defined:
 * auto-revert the layout from UPPER back to LOWER after every character.
 * Defaults to EGUI_KB_AUTO_LOWER when the slot is unclaimed.
 */
void egui_keyboard_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
}

/*
 * Get the current behavior flags (EGUI_KB_AUTO_LOWER by default).
 */
uint8_t egui_keyboard_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    return s ? s->flags : EGUI_KB_AUTO_LOWER;
}

/*
 * Register key-press observers.
 *   on_key    - called for every completed keypress with the pressed key's
 *               label (may be NULL);
 *   on_submit - called only after an "OK" (ENTER) keypress with the resolved
 *               text target (may be NULL).  Fires even when the target is
 *               EGUI_NULL_IDX, so apps can distinguish "OK pressed, no
 *               target" from "OK not pressed".
 * Either pointer may be NULL to disable that callback.
 */
void egui_keyboard_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_key)(GuiIdx node, const char *label, void *user),
                                 void (*on_submit)(GuiIdx node, GuiIdx target, void *user))
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    s->on_key = on_key;
    s->on_submit = on_submit;
}

/* ----- Geometry introspection API ----- */

/*
 * Number of rows in a layout mode.  Every mode has KB_ROW_COUNT (4) rows;
 * `mode` is accepted for API symmetry but does not change the result.
 */
uint8_t egui_keyboard_row_count(GuiKeyboardMode mode)
{
    (void)mode;
    return KB_ROW_COUNT;
}

/*
 * Number of valid keys in one row of a mode.
 * Params: row - 0-based row; out of range returns 0.
 */
uint8_t egui_keyboard_col_count(GuiKeyboardMode mode, uint8_t row)
{
    uint8_t cols = 0u;
    (void)kb_row_defs(mode, row, &cols);
    return cols;
}

/*
 * Get the printed label of a key position.
 * Returns: the label string, or NULL when (row, col) is not a valid key in
 *          the given mode.
 */
const char *egui_keyboard_key_label(GuiKeyboardMode mode, uint8_t row, uint8_t col)
{
    uint8_t cols = 0u;
    const KbKeyDef *defs = kb_row_defs(mode, row, &cols);
    if (!defs || col >= cols) return (const char *)0;
    return defs[col].label;
}

/*
 * Compute the on-screen rectangle of one key of the live layout.
 * Params: row/col - key position in the node's active mode;
 *          out_rect - receives {x1,y1,x2,y2} in screen pixels.
 * Returns: true when the rect was filled, false when the node is not a
 *          live keyboard, the key position does not exist in the active
 *          mode, the node has no area, an ancestor hides it, or the
 *          inner region is too small to lay out the grid.
 *
 * Layout math: the node's padding+border (st.pad/st.border_w, defaults
 * 6px/1px on desktop, 3px/1px on embedded) define the inner box; the rows
 * split the inner height evenly (gaps of st.gap, default 4/2 px); every
 * row distributes its remaining width across keys in proportion to each
 * key's KbKeyDef.weight, with st.gap between neighbors.  The last key of a
 * row is stretched to the inner edge so the row always fills exactly.
 */
bool egui_keyboard_key_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t row, uint8_t col,
                            GuiRect *out_rect)
{
    if (!out_rect || !egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_KEYBOARD) {
        return false;
    }
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    GuiKeyboardMode mode = s ? (GuiKeyboardMode)s->mode : EGUI_KB_LOWER;
    uint8_t cols = 0u;
    const KbKeyDef *defs = kb_row_defs(mode, row, &cols);
    if (!defs || col >= cols) return false;

    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden_in_overlay(ctx, idx)) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    // Padding / border / gap: CSS values win, built-in defaults otherwise.
    int16_t pad = st.pad ? (int16_t)st.pad : (EGUI_DESKTOP ? 6 : 3);
    int16_t bw = st.border_w ? (int16_t)st.border_w : 1;
    int16_t inset = (int16_t)(pad + bw);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    int16_t gap = st.gap ? (int16_t)st.gap : (EGUI_DESKTOP ? 4 : 2);
    // Refuse to lay out when the inner box cannot hold the minimum grid.
    if (inner_w < (int16_t)cols * 4 || inner_h < (int16_t)KB_ROW_COUNT * 4) return false;

    // Rows: split the inner height evenly, counting inter-row gaps only for
    // the rows above the current one; the bottom row reaches the inner edge.
    int32_t row_avail_h = (int32_t)inner_h - (int32_t)(KB_ROW_COUNT - 1u) * gap;
    int32_t y1 = (int32_t)n->y + inset + (int32_t)row * row_avail_h / (int32_t)KB_ROW_COUNT +
                 (int32_t)row * gap;
    int32_t y2 =
        (row + 1u == KB_ROW_COUNT)
            ? ((int32_t)n->y + n->h - 1 - inset)
            : ((int32_t)n->y + inset + (int32_t)(row + 1u) * row_avail_h / (int32_t)KB_ROW_COUNT +
               (int32_t)row * gap - 1);

    // Columns: width share of each key is weight / row_weight_sum.
    int32_t sum_w = 0;
    int32_t pref_w = 0;
    for (uint8_t i = 0u; i < cols; i++) {
        sum_w += defs[i].weight;
        if (i < col) pref_w += defs[i].weight;
    }
    if (sum_w <= 0) return false;

    int32_t row_avail_w = (int32_t)inner_w - (int32_t)(cols - 1u) * gap;
    int32_t x_base = (int32_t)n->x + inset;
    int32_t x1 = x_base + pref_w * row_avail_w / sum_w + (int32_t)col * gap;
    // The last column is extended to the inner right edge to absorb
    // rounding so the row always fills the available width exactly.
    int32_t x2 =
        (col + 1u == cols)
            ? ((int32_t)n->x + n->w - 1 - inset)
            : (x_base + (pref_w + defs[col].weight) * row_avail_w / sum_w + (int32_t)col * gap - 1);
    if (x2 < x1 || y2 < y1) return false;

    out_rect->x1 = (int16_t)x1;
    out_rect->y1 = (int16_t)y1;
    out_rect->x2 = (int16_t)x2;
    out_rect->y2 = (int16_t)y2;
    return true;
}

#else
typedef int egui_disabled_tu_keyboard_t;
#endif /* EGUI_USE_KEYBOARD */
