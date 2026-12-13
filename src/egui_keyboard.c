/*
 * egui_keyboard.c - on-screen virtual keyboard widget (TAG_KEYBOARD).
 */
#include "egui_internal.h"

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

typedef struct {
    const char *label;
    uint8_t weight;
    uint8_t kind;
} KbKeyDef;

#define KB_ROW_COUNT 4u
#define KB_MAX_COLS  10u

static const KbKeyDef k_kb_lower[KB_ROW_COUNT][KB_MAX_COLS] = {
    { { "q", 2u, KB_KEY_CHAR }, { "w", 2u, KB_KEY_CHAR }, { "e", 2u, KB_KEY_CHAR },
      { "r", 2u, KB_KEY_CHAR }, { "t", 2u, KB_KEY_CHAR }, { "y", 2u, KB_KEY_CHAR },
      { "u", 2u, KB_KEY_CHAR }, { "i", 2u, KB_KEY_CHAR }, { "o", 2u, KB_KEY_CHAR },
      { "p", 2u, KB_KEY_CHAR } },
    { { "a", 2u, KB_KEY_CHAR }, { "s", 2u, KB_KEY_CHAR }, { "d", 2u, KB_KEY_CHAR },
      { "f", 2u, KB_KEY_CHAR }, { "g", 2u, KB_KEY_CHAR }, { "h", 2u, KB_KEY_CHAR },
      { "j", 2u, KB_KEY_CHAR }, { "k", 2u, KB_KEY_CHAR }, { "l", 2u, KB_KEY_CHAR } },
    { { "SH", 3u, KB_KEY_SHIFT }, { "z", 2u, KB_KEY_CHAR }, { "x", 2u, KB_KEY_CHAR },
      { "c", 2u, KB_KEY_CHAR },  { "v", 2u, KB_KEY_CHAR }, { "b", 2u, KB_KEY_CHAR },
      { "n", 2u, KB_KEY_CHAR },  { "m", 2u, KB_KEY_CHAR }, { "<-", 3u, KB_KEY_BKSP } },
    { { "123", 4u, KB_KEY_MODE_SYM }, { "Space", 10u, KB_KEY_SPACE },
      { ".", 2u, KB_KEY_CHAR },       { "OK", 4u, KB_KEY_ENTER } }
};
static const uint8_t k_kb_lower_cols[KB_ROW_COUNT] = { 10u, 9u, 9u, 4u };

static const KbKeyDef k_kb_upper[KB_ROW_COUNT][KB_MAX_COLS] = {
    { { "Q", 2u, KB_KEY_CHAR }, { "W", 2u, KB_KEY_CHAR }, { "E", 2u, KB_KEY_CHAR },
      { "R", 2u, KB_KEY_CHAR }, { "T", 2u, KB_KEY_CHAR }, { "Y", 2u, KB_KEY_CHAR },
      { "U", 2u, KB_KEY_CHAR }, { "I", 2u, KB_KEY_CHAR }, { "O", 2u, KB_KEY_CHAR },
      { "P", 2u, KB_KEY_CHAR } },
    { { "A", 2u, KB_KEY_CHAR }, { "S", 2u, KB_KEY_CHAR }, { "D", 2u, KB_KEY_CHAR },
      { "F", 2u, KB_KEY_CHAR }, { "G", 2u, KB_KEY_CHAR }, { "H", 2u, KB_KEY_CHAR },
      { "J", 2u, KB_KEY_CHAR }, { "K", 2u, KB_KEY_CHAR }, { "L", 2u, KB_KEY_CHAR } },
    { { "sh", 3u, KB_KEY_SHIFT }, { "Z", 2u, KB_KEY_CHAR }, { "X", 2u, KB_KEY_CHAR },
      { "C", 2u, KB_KEY_CHAR },  { "V", 2u, KB_KEY_CHAR }, { "B", 2u, KB_KEY_CHAR },
      { "N", 2u, KB_KEY_CHAR },  { "M", 2u, KB_KEY_CHAR }, { "<-", 3u, KB_KEY_BKSP } },
    { { "123", 4u, KB_KEY_MODE_SYM }, { "Space", 10u, KB_KEY_SPACE },
      { ".", 2u, KB_KEY_CHAR },       { "OK", 4u, KB_KEY_ENTER } }
};

static const KbKeyDef k_kb_symbols[KB_ROW_COUNT][KB_MAX_COLS] = {
    { { "1", 2u, KB_KEY_CHAR }, { "2", 2u, KB_KEY_CHAR }, { "3", 2u, KB_KEY_CHAR },
      { "4", 2u, KB_KEY_CHAR }, { "5", 2u, KB_KEY_CHAR }, { "6", 2u, KB_KEY_CHAR },
      { "7", 2u, KB_KEY_CHAR }, { "8", 2u, KB_KEY_CHAR }, { "9", 2u, KB_KEY_CHAR },
      { "0", 2u, KB_KEY_CHAR } },
    { { "-", 2u, KB_KEY_CHAR }, { "/", 2u, KB_KEY_CHAR }, { ":", 2u, KB_KEY_CHAR },
      { ";", 2u, KB_KEY_CHAR }, { "(", 2u, KB_KEY_CHAR }, { ")", 2u, KB_KEY_CHAR },
      { "$", 2u, KB_KEY_CHAR }, { "&", 2u, KB_KEY_CHAR }, { "@", 2u, KB_KEY_CHAR },
      { "\"", 2u, KB_KEY_CHAR } },
    { { "NUM", 3u, KB_KEY_MODE_NUM }, { ",", 2u, KB_KEY_CHAR }, { "?", 2u, KB_KEY_CHAR },
      { "!", 2u, KB_KEY_CHAR },       { "'", 2u, KB_KEY_CHAR }, { "_", 2u, KB_KEY_CHAR },
      { "+", 2u, KB_KEY_CHAR },       { "=", 2u, KB_KEY_CHAR }, { "<-", 3u, KB_KEY_BKSP } },
    { { "ABC", 4u, KB_KEY_MODE_ABC }, { "Space", 10u, KB_KEY_SPACE },
      { ".", 2u, KB_KEY_CHAR },       { "OK", 4u, KB_KEY_ENTER } }
};
static const uint8_t k_kb_symbols_cols[KB_ROW_COUNT] = { 10u, 10u, 9u, 4u };

static const KbKeyDef k_kb_numpad[KB_ROW_COUNT][KB_MAX_COLS] = {
    { { "7", 2u, KB_KEY_CHAR }, { "8", 2u, KB_KEY_CHAR },
      { "9", 2u, KB_KEY_CHAR }, { "<-", 2u, KB_KEY_BKSP } },
    { { "4", 2u, KB_KEY_CHAR }, { "5", 2u, KB_KEY_CHAR },
      { "6", 2u, KB_KEY_CHAR }, { "-", 2u, KB_KEY_CHAR } },
    { { "1", 2u, KB_KEY_CHAR }, { "2", 2u, KB_KEY_CHAR },
      { "3", 2u, KB_KEY_CHAR }, { ".", 2u, KB_KEY_CHAR } },
    { { "ABC", 2u, KB_KEY_MODE_ABC }, { "0", 2u, KB_KEY_CHAR },
      { "+", 2u, KB_KEY_CHAR },       { "OK", 2u, KB_KEY_ENTER } }
};
static const uint8_t k_kb_numpad_cols[KB_ROW_COUNT] = { 4u, 4u, 4u, 4u };

static GuiColor kb_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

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

static GuiKeyboardSlot *find_kb_slot(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_KEYBOARD) {
        return (GuiKeyboardSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_KEYBOARDS; i++) {
        if (ctx->keyboards[i].node == idx) return &ctx->keyboards[i];
    }
    return (GuiKeyboardSlot *)0;
}

static const GuiKeyboardSlot *find_kb_slot_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_KEYBOARD) {
        return (const GuiKeyboardSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_KEYBOARDS; i++) {
        if (ctx->keyboards[i].node == idx) return &ctx->keyboards[i];
    }
    return (const GuiKeyboardSlot *)0;
}

static GuiKeyboardSlot *ensure_kb_slot(GuiCtx *ctx, GuiIdx idx)
{
    GuiKeyboardSlot *s = find_kb_slot(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_KEYBOARD) {
        return (GuiKeyboardSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_KEYBOARDS; i++) {
        if (ctx->keyboards[i].node == EGUI_NULL_IDX) {
            s = &ctx->keyboards[i];
            kb_reset_slot(s);
            s->node = idx;
            return s;
        }
    }
    return (GuiKeyboardSlot *)0;
}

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

static void kb_hit_key(const GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode,
                       int16_t x, int16_t y, int8_t *out_row, int8_t *out_col)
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

static bool kb_is_text_target(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx)) return false;
    const GuiNode *tn = &ctx->nodes[idx];
    if (tn->state & ST_DISABLED) return false;
    return tn->tag == TAG_INPUT || tn->tag == TAG_TEXTAREA || tn->tag == TAG_COMBOBOX;
}

static GuiIdx kb_resolve_target(GuiCtx *ctx, GuiKeyboardSlot *s)
{
    if (kb_is_text_target(ctx, s->target)) {
        egui__set_focus(ctx, s->target);
        return s->target;
    }
    if (kb_is_text_target(ctx, ctx->focused_node)) {
        return ctx->focused_node;
    }
    return EGUI_NULL_IDX;
}

static void kb_activate_key(GuiCtx *ctx, GuiIdx idx, GuiKeyboardSlot *s, uint8_t row, uint8_t col)
{
    uint8_t cols = 0u;
    const KbKeyDef *defs = kb_row_defs((GuiKeyboardMode)s->mode, row, &cols);
    if (!defs || col >= cols) return;
    const KbKeyDef *kd = &defs[col];
    GuiIdx target = EGUI_NULL_IDX;

    switch (kd->kind) {
    case KB_KEY_SHIFT:
        s->mode = (s->mode == (uint8_t)EGUI_KB_UPPER) ? (uint8_t)EGUI_KB_LOWER
                                                      : (uint8_t)EGUI_KB_UPPER;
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
        }
        break;
    case KB_KEY_BKSP:
        target = kb_resolve_target(ctx, s);
        if (target != EGUI_NULL_IDX) {
            egui_input_key(ctx, EGUI_KEY_BACKSPACE, true);
            egui_input_key(ctx, EGUI_KEY_BACKSPACE, false);
        }
        break;
    case KB_KEY_ENTER:
        target = kb_resolve_target(ctx, s);
        if (target != EGUI_NULL_IDX) {
            egui_input_key(ctx, EGUI_KEY_ENTER, true);
            egui_input_key(ctx, EGUI_KEY_ENTER, false);
        }
        if (s->on_submit) {
            s->on_submit(idx, target, ctx->user_data);
        }
        break;
    default:
        break;
    }

    if (s->on_key) {
        s->on_key(idx, kd->label, ctx->user_data);
    }
}

void egui__keyboard_init(GuiCtx *ctx)
{
    for (uint16_t i = 0u; i < EGUI_MAX_KEYBOARDS; i++) {
        kb_reset_slot(&ctx->keyboards[i]);
    }
}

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

void egui__keyboard_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    GuiKeyboardMode mode = s ? (GuiKeyboardMode)s->mode : EGUI_KB_LOWER;

    GuiColor panel_bg = st->has_bg ? st->bg_color : kb_col(0xFFE2E8F0u, 0xDEFB);
    GuiColor panel_bd = st->border_w ? st->border_color : kb_col(0xFFCBD5E1u, 0xBDF7);
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    egui_draw_rrect(buf, stride, tile, clip, nb, st->radius ? st->radius : 4u, panel_bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius ? st->radius : 4u,
                           st->border_w ? st->border_w : 1u, panel_bd);

    GuiColor key_bg = kb_col(0xFFFFFFFFu, 0xFFFF);
    GuiColor key_fn = kb_col(0xFFCBD5E1u, 0xCE79);
    GuiColor key_hover = kb_col(0xFFEFF6FFu, 0xE71F);
    GuiColor key_press = kb_col(0xFF2563EBu, 0x231F);
    GuiColor key_ok = kb_col(0xFF2563EBu, 0x231F);
    GuiColor key_ok_press = kb_col(0xFF1D4ED8u, 0x1A7B);
    GuiColor key_bd = kb_col(0xFF94A3B8u, 0x9537);
    GuiColor fg_norm = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : kb_col(0xFF0F172Au, 0x0841);
    GuiColor fg_inv = kb_col(0xFFFFFFFFu, 0xFFFF);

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
            bool is_hover = (!is_press && s && s->hover_row == (int8_t)r && s->hover_col == (int8_t)c);
            uint8_t kind = defs[c].kind;
            bool is_ok = (kind == KB_KEY_ENTER);
            bool is_fn = (kind != KB_KEY_CHAR && kind != KB_KEY_SPACE && !is_ok);
            bool shift_active = (kind == KB_KEY_SHIFT && mode == EGUI_KB_UPPER);

            GuiColor fill = is_ok ? (is_press ? key_ok_press : key_ok)
                          : (is_press || shift_active) ? key_press
                          : is_hover ? key_hover
                          : is_fn ? key_fn
                          : key_bg;
            GuiColor txt_c = (is_ok || is_press || shift_active) ? fg_inv : fg_norm;

            egui_draw_rrect(buf, stride, tile, clip, kr, kr_rad, fill);
            egui_draw_rrect_border(buf, stride, tile, clip, kr, kr_rad, 1u, key_bd);
            egui_paint_str_in_rect(ctx, buf, stride, tile, clip, kr,
                                   defs[c].label, fs, txt_c, TEXT_ALIGN_CENTER);
        }
    }
}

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

GuiKeyboardMode egui_keyboard_get_mode(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    return s ? (GuiKeyboardMode)s->mode : EGUI_KB_LOWER;
}

void egui_keyboard_set_target(GuiCtx *ctx, GuiIdx idx, GuiIdx target)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    s->target = kb_is_text_target(ctx, target) ? target : EGUI_NULL_IDX;
}

GuiIdx egui_keyboard_get_target(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    return s ? s->target : EGUI_NULL_IDX;
}

void egui_keyboard_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    s->flags = flags;
}

uint8_t egui_keyboard_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiKeyboardSlot *s = find_kb_slot_c(ctx, idx);
    return s ? s->flags : EGUI_KB_AUTO_LOWER;
}

void egui_keyboard_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_key)(GuiIdx node, const char *label, void *user),
                                 void (*on_submit)(GuiIdx node, GuiIdx target, void *user))
{
    GuiKeyboardSlot *s = ensure_kb_slot(ctx, idx);
    if (!s) return;
    s->on_key = on_key;
    s->on_submit = on_submit;
}

uint8_t egui_keyboard_row_count(GuiKeyboardMode mode)
{
    (void)mode;
    return KB_ROW_COUNT;
}

uint8_t egui_keyboard_col_count(GuiKeyboardMode mode, uint8_t row)
{
    uint8_t cols = 0u;
    (void)kb_row_defs(mode, row, &cols);
    return cols;
}

const char *egui_keyboard_key_label(GuiKeyboardMode mode, uint8_t row, uint8_t col)
{
    uint8_t cols = 0u;
    const KbKeyDef *defs = kb_row_defs(mode, row, &cols);
    if (!defs || col >= cols) return (const char *)0;
    return defs[col].label;
}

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
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden(ctx, idx)) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t pad = st.pad ? (int16_t)st.pad : (EGUI_DESKTOP ? 6 : 3);
    int16_t bw = st.border_w ? (int16_t)st.border_w : 1;
    int16_t inset = (int16_t)(pad + bw);
    int16_t inner_w = (int16_t)(n->w - inset * 2);
    int16_t inner_h = (int16_t)(n->h - inset * 2);
    int16_t gap = st.gap ? (int16_t)st.gap : (EGUI_DESKTOP ? 4 : 2);
    if (inner_w < (int16_t)cols * 4 || inner_h < (int16_t)KB_ROW_COUNT * 4) return false;

    int32_t row_avail_h = (int32_t)inner_h - (int32_t)(KB_ROW_COUNT - 1u) * gap;
    int32_t y1 = (int32_t)n->y + inset + (int32_t)row * row_avail_h / (int32_t)KB_ROW_COUNT +
                 (int32_t)row * gap;
    int32_t y2 = (row + 1u == KB_ROW_COUNT)
                     ? ((int32_t)n->y + n->h - 1 - inset)
                     : ((int32_t)n->y + inset + (int32_t)(row + 1u) * row_avail_h / (int32_t)KB_ROW_COUNT +
                        (int32_t)row * gap - 1);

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
    int32_t x2 = (col + 1u == cols)
                     ? ((int32_t)n->x + n->w - 1 - inset)
                     : (x_base + (pref_w + defs[col].weight) * row_avail_w / sum_w +
                        (int32_t)col * gap - 1);
    if (x2 < x1 || y2 < y1) return false;

    out_rect->x1 = (int16_t)x1;
    out_rect->y1 = (int16_t)y1;
    out_rect->x2 = (int16_t)x2;
    out_rect->y2 = (int16_t)y2;
    return true;
}
