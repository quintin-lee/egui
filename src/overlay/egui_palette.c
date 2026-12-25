/*
 * egui_palette.c - Zero-malloc Command Palette (Ctrl+K) modal overlay and anchored
 *                  Prompt/Input Autocomplete popup.
 *
 * Architecture:
 *   - Fuzzy ASCII scorer (`pal_score_text`) ranks matches into fixed-capacity
 *     caller-free index/score tables (`EGUI_CMDPALETTE_MAX_MATCHES` / autocomplete max).
 *   - Both overlays adapt light/dark colors from the root node background (`pal_is_dark_theme`),
 *     support full keyboard navigation, pointer hover/press/wheel, and IME placement.
 */
#include "core/egui_internal.h"

#if EGUI_USE_OVERLAYS

EGUI_STATIC_ASSERT(sizeof(((GuiCmdPaletteState *)0)->scores) <= 128u,
                   "cmd palette scores exceeds 128B budget");
EGUI_STATIC_ASSERT(sizeof(((GuiAutoCompleteState *)0)->scores) <= 64u,
                   "autocomplete scores exceeds 64B budget");

/**
 * Return true if `c` has perceptual RGB sum `< 384` (average channel `< 128`), indicating a
 * dark surface color.
 */
static bool pal_is_dark_color(GuiColor c)
{
#if EGUI_COLOR_DEPTH == 32
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    return (r + g + b) < 384u;
#else
    uint32_t r = ((c >> 11) & 0x1Fu) * 8u;
    uint32_t g = ((c >> 5) & 0x3Fu) * 4u;
    uint32_t b = (c & 0x1Fu) * 8u;
    return (r + g + b) < 384u;
#endif
}

/**
 * Infer dark vs light overlay palette polarity from the resolved background color of `ctx->root`.
 */
static bool pal_is_dark_theme(const GuiCtx *ctx)
{
    if (!ctx || ctx->root == EGUI_NULL_IDX) return false;
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[ctx->root], &st);
    if (!st.has_bg) return false;
    return pal_is_dark_color(st.bg_color);
}

/** Fold ASCII uppercase `'A'..'Z'` to lowercase for case-insensitive matching. */
static char pal_ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

/** Return true if `c` is a word/token separator for fuzzy boundary bonuses. */
static bool pal_is_boundary(char c)
{
    return c == ' ' || c == '/' || c == '\\' || c == '-' || c == '_' || c == '.' || c == ':';
}

/** Return bounded NUL-terminated string length up to `cap` bytes without calling libc `strlen`. */
static uint16_t pal_cstr_len_cap(const char *s, uint16_t cap)
{
    if (!s) return 0u;
    uint16_t n = 0u;
    while (n < cap && s[n] != '\0') n++;
    return n;
}

/** Safe bounded NUL-terminated copy into `dst[0..cap)` (writes `""` if `src` is NULL). */
static void pal_copy_str(char *dst, uint16_t cap, const char *src)
{
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    uint16_t i = 0u;
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/** Format unsigned 16-bit integer `v` into `out` in decimal without `snprintf`. */
static void pal_fmt_u16(char *out, uint16_t v)
{
    char tmp[8];
    uint8_t n = 0u;
    if (v == 0u) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (v > 0u && n < (uint8_t)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v = (uint16_t)(v / 10u);
    }
    for (uint8_t i = 0u; i < n; i++) out[i] = tmp[n - 1u - i];
    out[n] = '\0';
}

/** Format `"<a> / <b>"` match counter label for the command palette footer. */
static void pal_fmt_ratio(char *out, uint16_t a, uint16_t b)
{
    pal_fmt_u16(out, a);
    uint16_t p = pal_cstr_len_cap(out, 16u);
    out[p++] = ' ';
    out[p++] = '/';
    out[p++] = ' ';
    pal_fmt_u16(out + p, b);
}

/** Invalidate the entire viewport (used when modal backdrop appears or disappears). */
static void pal_invalidate_full(GuiCtx *ctx)
{
    if (!ctx || ctx->hal.screen_w <= 0 || ctx->hal.screen_h <= 0) return;
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

/*
 * Case-insensitive ASCII fuzzy/substring match score (>0 = match, 0 = no match).
 * Prefix = 1000, word-boundary contiguous = 800, substring = 600, ordered subseq = 100..450.
 */
static uint16_t pal_score_text(const char *hay, const char *q, uint16_t qlen)
{
    if (!hay || !hay[0] || !q || qlen == 0u) return 0u;
    uint16_t hlen = pal_cstr_len_cap(hay, 512u);
    if (qlen > hlen) return 0u;

    uint16_t best_contig = 0u;
    for (uint16_t i = 0u; i <= (uint16_t)(hlen - qlen); i++) {
        bool ok = true;
        for (uint16_t j = 0u; j < qlen; j++) {
            if (pal_ascii_lower(hay[i + j]) != pal_ascii_lower(q[j])) {
                ok = false;
                break;
            }
        }
        if (ok) {
            if (i == 0u) return 1000u;
            uint16_t sc = pal_is_boundary(hay[i - 1u]) ? 800u : 600u;
            if (sc > best_contig) best_contig = sc;
        }
    }
    if (best_contig > 0u) return best_contig;

    uint16_t qi = 0u;
    uint16_t score = 120u;
    uint16_t last_match = 0xFFFFu;
    uint16_t first_match = 0xFFFFu;
    for (uint16_t hi = 0u; hi < hlen && qi < qlen; hi++) {
        if (pal_ascii_lower(hay[hi]) == pal_ascii_lower(q[qi])) {
            if (first_match == 0xFFFFu) first_match = hi;
            if (last_match != 0xFFFFu && hi == (uint16_t)(last_match + 1u)) {
                score = (uint16_t)(score + 24u);
            } else if (hi == 0u || pal_is_boundary(hay[hi - 1u])) {
                score = (uint16_t)(score + 18u);
            } else {
                score = (uint16_t)(score + 8u);
            }
            last_match = hi;
            qi++;
        }
    }
    if (qi < qlen) return 0u;
    if (first_match < 40u) {
        score = (uint16_t)(score + (40u - first_match));
    }
    if (score > 450u) score = 450u;
    if (score < 100u) score = 100u;
    return score;
}

/**
 * Insert `(orig_idx, score)` into bounded descending top-K arrays `matches[]`/`scores[]`
 * via insertion sort; evicts lowest-scoring tail entry when `*match_count == max_matches`.
 */
static void pal_insert_match(uint16_t *matches, uint16_t *scores, uint16_t *match_count,
                             uint16_t max_matches, uint16_t orig_idx, uint16_t score)
{
    uint16_t cnt = *match_count;
    uint16_t pos = cnt;
    while (pos > 0u && scores[pos - 1u] < score) pos--;
    if (cnt < max_matches) {
        for (uint16_t k = cnt; k > pos; k--) {
            matches[k] = matches[k - 1u];
            scores[k] = scores[k - 1u];
        }
        matches[pos] = orig_idx;
        scores[pos] = score;
        *match_count = (uint16_t)(cnt + 1u);
    } else if (pos < max_matches) {
        for (uint16_t k = (uint16_t)(max_matches - 1u); k > pos; k--) {
            matches[k] = matches[k - 1u];
            scores[k] = scores[k - 1u];
        }
        matches[pos] = orig_idx;
        scores[pos] = score;
    }
}

/* ---------------------------------------------------------------- lifecycle */

void egui__palette_init(GuiCtx *ctx)
{
    if (!ctx) return;
    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    cp->open = false;
    cp->items = (const GuiCmdItem *)0;
    cp->count = 0u;
    cp->placeholder = (const char *)0;
    cp->query[0] = '\0';
    cp->query_len = 0u;
    cp->match_count = 0u;
    cp->selected = -1;
    cp->hover_row = -1;
    cp->press_row = -1;
    cp->scroll_row = 0u;
    cp->on_select = (GuiCmdSelectFn)0;
    cp->on_close = (void (*)(void *))0;

    GuiAutoCompleteState *ac = &ctx->autocomplete;
    ac->open = false;
    ac->owner_node = EGUI_NULL_IDX;
    ac->anchor = (GuiRect) { 0, 0, -1, -1 };
    ac->items = (const GuiAutoItem *)0;
    ac->count = 0u;
    ac->match_count = 0u;
    ac->selected = -1;
    ac->hover_row = -1;
    ac->press_row = -1;
    ac->scroll_row = 0u;
    ac->header[0] = '\0';
    ac->on_select = (GuiAutoSelectFn)0;
    ac->on_close = (void (*)(void *))0;
}

static void ac_close_internal(GuiCtx *ctx, bool fire_on_close);

/**
 * Close any autocomplete popup anchored to node `idx` when `idx` is destroyed, deferring
 * its `on_close` callback into `def` so callers never observe partially torn-down node trees.
 */
void egui__palette_free_node(GuiCtx *ctx, GuiIdx idx, EguiFreeDeferred *def)
{
    if (!ctx || idx == EGUI_NULL_IDX) return;
    if (ctx->autocomplete.open && ctx->autocomplete.owner_node == idx) {
        if (def && !def->ac_on_close) {
            def->ac_on_close = ctx->autocomplete.on_close;
        }
        ac_close_internal(ctx, false);
    }
}

/* ---------------------------------------------------------------- command palette */

static void cp_rebuild_matches(GuiCmdPaletteState *cp)
{
    cp->match_count = 0u;
    if (!cp->items || cp->count == 0u) {
        cp->selected = -1;
        cp->hover_row = -1;
        cp->press_row = -1;
        cp->scroll_row = 0u;
        return;
    }

    if (cp->query_len == 0u) {
        uint16_t take = cp->count;
        if (take > (uint16_t)EGUI_CMDPALETTE_MAX_MATCHES) {
            take = (uint16_t)EGUI_CMDPALETTE_MAX_MATCHES;
        }
        for (uint16_t i = 0u; i < take; i++) {
            if (cp->items[i].label) cp->matches[cp->match_count++] = i;
        }
    } else {
        for (uint16_t i = 0u; i < cp->count; i++) {
            const GuiCmdItem *it = &cp->items[i];
            if (!it->label) continue;
            uint16_t s_lbl = pal_score_text(it->label, cp->query, cp->query_len);
            uint16_t s_cat = (uint16_t)(pal_score_text(it->category, cp->query, cp->query_len) / 3u);
            uint16_t s_sc = (uint16_t)(pal_score_text(it->shortcut, cp->query, cp->query_len) / 4u);
            uint16_t best = s_lbl;
            if (s_cat > best) best = s_cat;
            if (s_sc > best) best = s_sc;
            if (best > 0u) {
                pal_insert_match(cp->matches, cp->scores, &cp->match_count,
                                 (uint16_t)EGUI_CMDPALETTE_MAX_MATCHES, i, best);
            }
        }
    }

    cp->scroll_row = 0u;
    cp->hover_row = -1;
    cp->press_row = -1;
    cp->selected = (cp->match_count > 0u) ? 0 : -1;
}

/**
 * Compute top-centered modal layout rectangles (outer box, query input, scrollable result list,
 * and optional desktop match-count footer) for the active Command Palette.
 */
static bool cp_geom(const GuiCtx *ctx, GuiRect *out_box, GuiRect *out_input,
                    GuiRect *out_list, GuiRect *out_footer,
                    int16_t *out_row_h, uint16_t *out_vis_rows)
{
    if (!ctx || !ctx->cmdpalette.open) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw < 80 || sh < 80) return false;

    const GuiCmdPaletteState *cp = &ctx->cmdpalette;
    int16_t pad = EGUI_DESKTOP ? 10 : 6;
    int16_t w = EGUI_DESKTOP ? 520 : 280;
    if (w > sw - 24) w = (int16_t)(sw - 24);
    if (w < 120) w = (int16_t)(sw - 8);

    int16_t input_h = EGUI_DESKTOP ? 38 : 26;
    int16_t row_h = EGUI_DESKTOP ? 34 : 22;
    int16_t footer_h = (EGUI_DESKTOP && sh >= 240) ? 24 : 0;
    int16_t y1 = (int16_t)(sh / 9);
    if (y1 < 8) y1 = 8;
    if (y1 > 64) y1 = 64;

    int16_t avail_h = (int16_t)(sh - y1 - 8 - input_h - 4 - footer_h);
    if (avail_h < row_h) {
        y1 = 8;
        avail_h = (int16_t)(sh - y1 - 8 - input_h - 4 - footer_h);
    }
    int16_t mv = (int16_t)(avail_h / row_h);
    if (mv < 1) mv = 1;
    if (mv > 8) mv = 8;
    uint16_t max_vis = (uint16_t)mv;
    uint16_t vis = (cp->match_count == 0u) ? 1u
                   : (cp->match_count < max_vis ? cp->match_count : max_vis);
    int16_t list_h = (int16_t)((int32_t)vis * row_h);
    int16_t box_h = (int16_t)(input_h + 4 + list_h + 4 + footer_h);
    if (y1 + box_h - 1 > sh - 4) {
        y1 = (int16_t)(sh - 4 - box_h + 1);
        if (y1 < 4) y1 = 4;
    }

    int16_t x1 = (int16_t)((sw - w) / 2);
    GuiRect box = { x1, y1, (int16_t)(x1 + w - 1), (int16_t)(y1 + box_h - 1) };
    if (out_box) *out_box = box;
    if (out_input) {
        *out_input = (GuiRect) { (int16_t)(x1 + pad), (int16_t)(y1 + 2),
                                 (int16_t)(box.x2 - pad), (int16_t)(y1 + input_h - 1) };
    }
    if (out_list) {
        *out_list = (GuiRect) { (int16_t)(x1 + 4), (int16_t)(y1 + input_h + 3),
                                (int16_t)(box.x2 - 4), (int16_t)(y1 + input_h + 2 + list_h) };
    }
    if (out_footer) {
        if (footer_h > 0) {
            *out_footer = (GuiRect) { x1, (int16_t)(box.y2 - footer_h + 1), box.x2, box.y2 };
        } else {
            *out_footer = (GuiRect) { 0, 0, -1, -1 };
        }
    }
    if (out_row_h) *out_row_h = row_h;
    if (out_vis_rows) *out_vis_rows = vis;
    return true;
}

/** Adjust `cp->scroll_row` so `cp->selected` stays inside the visible `[0..vis_rows)` window. */
static void cp_ensure_visible(GuiCtx *ctx, uint16_t vis_rows)
{
    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    if (cp->match_count == 0u || cp->selected < 0) {
        cp->scroll_row = 0u;
        return;
    }
    uint16_t sel = (uint16_t)cp->selected;
    if (sel < cp->scroll_row) {
        cp->scroll_row = sel;
    } else if (sel >= (uint16_t)(cp->scroll_row + vis_rows)) {
        cp->scroll_row = (uint16_t)(sel - vis_rows + 1u);
    }
    uint16_t max_sc = (cp->match_count > vis_rows) ? (uint16_t)(cp->match_count - vis_rows) : 0u;
    if (cp->scroll_row > max_sc) cp->scroll_row = max_sc;
}

/**
 * Tear down Command Palette overlay state, clear touch capture/IME, invalidate screen,
 * and optionally invoke `on_close(user_data)`.
 */
static void cp_close_internal(GuiCtx *ctx, bool fire_on_close)
{
    if (!ctx || !ctx->cmdpalette.open) return;
    void (*on_close)(void *user) = ctx->cmdpalette.on_close;
    ctx->cmdpalette.open = false;
    ctx->cmdpalette.hover_row = -1;
    ctx->cmdpalette.press_row = -1;
    ctx->cmdpalette.on_select = (GuiCmdSelectFn)0;
    ctx->cmdpalette.on_close = (void (*)(void *))0;
    ctx->touch_active = false;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->pressed_node = EGUI_NULL_IDX;
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    pal_invalidate_full(ctx);
    if (fire_on_close && on_close) on_close(ctx->user_data);
}

/** Close the palette and fire `on_select` for the item at filtered match index `match_pos`. */
static void cp_commit(GuiCtx *ctx, uint16_t match_pos)
{
    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    if (!ctx || !cp->open || match_pos >= cp->match_count) return;
    uint16_t orig_idx = cp->matches[match_pos];
    uint32_t id = (cp->items && orig_idx < cp->count) ? cp->items[orig_idx].id : 0u;
    GuiCmdSelectFn cb = cp->on_select;
    cp_close_internal(ctx, false);
    if (cb) cb(orig_idx, id, ctx->user_data);
}

/** Hit-test screen point `(x, y)` against visible Command Palette result rows (`-1` if outside). */
static int16_t cp_hit_row(const GuiCtx *ctx, int16_t x, int16_t y)
{
    GuiRect list_r;
    int16_t row_h = 0;
    uint16_t vis = 0u;
    if (!cp_geom(ctx, (GuiRect *)0, (GuiRect *)0, &list_r, (GuiRect *)0, &row_h, &vis)) {
        return -1;
    }
    if (!egui__pt_in_rect(list_r, x, y) || row_h <= 0 || ctx->cmdpalette.match_count == 0u) {
        return -1;
    }
    int16_t rel = (int16_t)((y - list_r.y1) / row_h);
    if (rel < 0 || (uint16_t)rel >= vis) return -1;
    uint16_t idx = (uint16_t)(ctx->cmdpalette.scroll_row + (uint16_t)rel);
    if (idx >= ctx->cmdpalette.match_count) return -1;
    return (int16_t)idx;
}

/**
 * Open the Command Palette modal overlay with caller-owned command list `items[0..count)`.
 * Dismisses open popups/menus/autocomplete, resets filter query, and invalidates full screen.
 */
void egui_cmdpalette_open(GuiCtx *ctx, const GuiCmdItem *items, uint16_t count,
                          const char *placeholder, GuiCmdSelectFn on_select,
                          void (*on_close)(void *user))
{
    if (!ctx) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    egui__clear_hover(ctx);

    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    cp->open = true;
    cp->items = items;
    cp->count = count;
    cp->placeholder = placeholder;
    cp->query[0] = '\0';
    cp->query_len = 0u;
    cp->on_select = on_select;
    cp->on_close = on_close;
    cp_rebuild_matches(cp);

    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    pal_invalidate_full(ctx);
}

/** Programmatically close the Command Palette without invoking `on_close`. */
void egui_cmdpalette_close(GuiCtx *ctx)
{
    cp_close_internal(ctx, false);
}

/** Return true while the Command Palette modal overlay is open. */
bool egui_cmdpalette_is_open(const GuiCtx *ctx)
{
    return ctx && ctx->cmdpalette.open;
}

/** Replace the palette filter query string, re-score matches, and repaint the palette box. */
void egui_cmdpalette_set_query(GuiCtx *ctx, const char *query)
{
    if (!ctx || !ctx->cmdpalette.open) return;
    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    pal_copy_str(cp->query, (uint16_t)EGUI_CMDPALETTE_QUERY_CAP, query);
    cp->query_len = pal_cstr_len_cap(cp->query, (uint16_t)(EGUI_CMDPALETTE_QUERY_CAP - 1u));
    cp_rebuild_matches(cp);
    GuiRect box;
    if (cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, (int16_t *)0,
                (uint16_t *)0)) {
        egui_invalidate(ctx, box);
    }
}

/** Return the active Command Palette search string (or `""` if `ctx` is NULL). */
const char *egui_cmdpalette_get_query(const GuiCtx *ctx)
{
    return ctx ? ctx->cmdpalette.query : "";
}

/** Return the number of filtered matches currently shown by the open Command Palette. */
uint16_t egui_cmdpalette_match_count(const GuiCtx *ctx)
{
    return (ctx && ctx->cmdpalette.open) ? ctx->cmdpalette.match_count : 0u;
}

/** Return the original `items[]` index of the currently selected row, or `-1` if none. */
int16_t egui_cmdpalette_selected_item(const GuiCtx *ctx)
{
    if (!ctx || !ctx->cmdpalette.open || ctx->cmdpalette.selected < 0) return -1;
    uint16_t pos = (uint16_t)ctx->cmdpalette.selected;
    if (pos >= ctx->cmdpalette.match_count) return -1;
    return (int16_t)ctx->cmdpalette.matches[pos];
}

/** Compute the outer screen-space bounding rectangle of the open Command Palette. */
bool egui_cmdpalette_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    return cp_geom(ctx, out_rect, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0,
                   (int16_t *)0, (uint16_t *)0);
}

/** Compute the screen-space rect of visible result row `visible_row` (0 = top visible row). */
bool egui_cmdpalette_item_rect(const GuiCtx *ctx, uint16_t visible_row, GuiRect *out_rect)
{
    GuiRect list_r;
    int16_t row_h = 0;
    uint16_t vis = 0u;
    if (!cp_geom(ctx, (GuiRect *)0, (GuiRect *)0, &list_r, (GuiRect *)0, &row_h, &vis)) {
        return false;
    }
    if (visible_row >= vis ||
        (uint16_t)(ctx->cmdpalette.scroll_row + visible_row) >= ctx->cmdpalette.match_count) {
        return false;
    }
    if (out_rect) {
        int16_t ry1 = (int16_t)(list_r.y1 + (int16_t)visible_row * row_h);
        *out_rect = (GuiRect) { list_r.x1, ry1, list_r.x2, (int16_t)(ry1 + row_h - 1) };
    }
    return true;
}

/**
 * Handle modal press/release inside or outside the Command Palette; clicking outside closes
 * the palette and consumes the event.
 */
bool egui__cmdpalette_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (!ctx || !ctx->cmdpalette.open) return false;
    GuiRect box;
    if (!cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0,
                 (int16_t *)0, (uint16_t *)0)) {
        return false;
    }
    int16_t hit = cp_hit_row(ctx, x, y);
    if (pressed) {
        if (!ctx->touch_active) {
            ctx->touch_active = true;
            ctx->touch_node = EGUI_NULL_IDX;
            if (!egui__pt_in_rect(box, x, y)) {
                cp_close_internal(ctx, true);
                ctx->touch_active = true;
                return true;
            }
            ctx->cmdpalette.press_row = hit;
            ctx->cmdpalette.hover_row = hit;
            if (hit >= 0) ctx->cmdpalette.selected = hit;
            egui_invalidate(ctx, box);
        }
        return true;
    }
    int16_t pr = ctx->cmdpalette.press_row;
    ctx->cmdpalette.press_row = -1;
    ctx->touch_active = false;
    ctx->touch_node = EGUI_NULL_IDX;
    if (pr >= 0 && hit == pr && (uint16_t)pr < ctx->cmdpalette.match_count) {
        cp_commit(ctx, (uint16_t)pr);
    } else {
        egui_invalidate(ctx, box);
    }
    return true;
}

/** Update Command Palette hover row and active selection on pointer motion. */
bool egui__cmdpalette_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (!ctx || !ctx->cmdpalette.open) return false;
    int16_t nh = cp_hit_row(ctx, x, y);
    if (ctx->cmdpalette.hover_row != nh) {
        ctx->cmdpalette.hover_row = nh;
        if (nh >= 0) ctx->cmdpalette.selected = nh;
        GuiRect box;
        if (cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0,
                    (int16_t *)0, (uint16_t *)0)) {
            egui_invalidate(ctx, box);
        }
    }
    return true;
}

/** Route keyboard navigation, Escape/Cmd+K dismissal, Enter commit, and query Backspace/Delete. */
bool egui__cmdpalette_key(GuiCtx *ctx, GuiKey key, bool pressed)
{
    if (!ctx || !ctx->cmdpalette.open) return false;
    if (!pressed) return true;

    if (key == EGUI_KEY_ESCAPE || key == EGUI_KEY_CMD_PALETTE) {
        cp_close_internal(ctx, true);
        return true;
    }

    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    GuiRect box;
    uint16_t vis = 1u;
    if (!cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, &vis)) {
        return true;
    }

    if (key == EGUI_KEY_DOWN || key == EGUI_KEY_TAB) {
        if (cp->match_count > 0u) {
            cp->selected = (int16_t)((cp->selected < 0)
                                         ? 0
                                         : ((cp->selected + 1) % (int16_t)cp->match_count));
            cp_ensure_visible(ctx, vis);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_UP || key == EGUI_KEY_SHIFT_TAB) {
        if (cp->match_count > 0u) {
            cp->selected = (int16_t)((cp->selected < 0)
                                         ? (int16_t)(cp->match_count - 1u)
                                         : ((cp->selected + (int16_t)cp->match_count - 1) %
                                            (int16_t)cp->match_count));
            cp_ensure_visible(ctx, vis);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_HOME) {
        if (cp->match_count > 0u) {
            cp->selected = 0;
            cp_ensure_visible(ctx, vis);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_END) {
        if (cp->match_count > 0u) {
            cp->selected = (int16_t)(cp->match_count - 1u);
            cp_ensure_visible(ctx, vis);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_PAGE_DOWN) {
        if (cp->match_count > 0u) {
            int32_t nxt = (int32_t)cp->selected + (int32_t)vis;
            if (nxt >= (int32_t)cp->match_count) nxt = (int32_t)cp->match_count - 1;
            cp->selected = (int16_t)nxt;
            cp_ensure_visible(ctx, vis);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_PAGE_UP) {
        if (cp->match_count > 0u) {
            int32_t prv = (int32_t)cp->selected - (int32_t)vis;
            if (prv < 0) prv = 0;
            cp->selected = (int16_t)prv;
            cp_ensure_visible(ctx, vis);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_ENTER) {
        if (cp->selected >= 0 && (uint16_t)cp->selected < cp->match_count) {
            cp_commit(ctx, (uint16_t)cp->selected);
        }
    } else if (key == EGUI_KEY_BACKSPACE) {
        if (cp->query_len > 0u) {
            if (ctx->key_mods & EGUI_MOD_CTRL) {
                cp->query_len = 0u;
            } else {
                cp->query_len = egui__utf8_prev(cp->query, cp->query_len);
            }
            cp->query[cp->query_len] = '\0';
            cp_rebuild_matches(cp);
            egui_invalidate(ctx, box);
        }
    } else if (key == EGUI_KEY_DELETE) {
        if (cp->query_len > 0u) {
            cp->query_len = 0u;
            cp->query[0] = '\0';
            cp_rebuild_matches(cp);
            egui_invalidate(ctx, box);
        }
    }
    return true;
}

/** Append UTF-8 text input (ignoring newlines) to the Command Palette query and re-filter. */
bool egui__cmdpalette_text(GuiCtx *ctx, const char *utf8)
{
    if (!ctx || !ctx->cmdpalette.open) return false;
    if (!utf8 || !utf8[0]) return true;

    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    uint16_t raw_len = pal_cstr_len_cap(utf8, 256u);
    uint16_t max_len = (uint16_t)(EGUI_CMDPALETTE_QUERY_CAP - 1u);
    bool changed = false;
    uint16_t p = 0u;
    while (p < raw_len) {
        if (utf8[p] == '\r' || utf8[p] == '\n') {
            p++;
            continue;
        }
        uint16_t nxt = egui__utf8_next(utf8, raw_len, p);
        uint16_t clen = (uint16_t)(nxt - p);
        if ((uint32_t)cp->query_len + clen > max_len) break;
        for (uint16_t k = 0u; k < clen; k++) {
            cp->query[cp->query_len++] = utf8[p + k];
        }
        changed = true;
        p = nxt;
    }
    if (changed) {
        cp->query[cp->query_len] = '\0';
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        cp_rebuild_matches(cp);
        GuiRect box;
        if (cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0,
                    (int16_t *)0, (uint16_t *)0)) {
            egui_invalidate(ctx, box);
        }
    }
    return true;
}

/** Scroll the Command Palette match list vertically on mouse wheel input. */
bool egui__cmdpalette_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy)
{
    if (!ctx || !ctx->cmdpalette.open) return false;
    (void)x;
    (void)y;
    GuiRect box;
    uint16_t vis = 1u;
    if (!cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, &vis)) {
        return true;
    }
    GuiCmdPaletteState *cp = &ctx->cmdpalette;
    if (cp->match_count <= vis || dy == 0) return true;
    int32_t step = (dy > 0) ? 1 : -1;
    int32_t ns = (int32_t)cp->scroll_row + step;
    int32_t max_sc = (int32_t)(cp->match_count - vis);
    if (ns < 0) ns = 0;
    if (ns > max_sc) ns = max_sc;
    if ((uint16_t)ns != cp->scroll_row) {
        cp->scroll_row = (uint16_t)ns;
        egui_invalidate(ctx, box);
    }
    return true;
}

/** Return `EGUI_CURSOR_TEXT` over the query box, pointer over rows, or default elsewhere. */
GuiCursor egui__cmdpalette_cursor(const GuiCtx *ctx)
{
    if (!ctx || !ctx->cmdpalette.open) return EGUI_CURSOR_DEFAULT;
    GuiRect input_r;
    if (cp_geom(ctx, (GuiRect *)0, &input_r, (GuiRect *)0, (GuiRect *)0,
                (int16_t *)0, (uint16_t *)0)) {
        if (egui__pt_in_rect(input_r, ctx->pointer_x, ctx->pointer_y)) {
            return EGUI_CURSOR_TEXT;
        }
    }
    if (cp_hit_row(ctx, ctx->pointer_x, ctx->pointer_y) >= 0) {
        return EGUI_CURSOR_POINTER;
    }
    return EGUI_CURSOR_DEFAULT;
}

/** Compute screen-space IME preedit anchor rect inside the Command Palette query bar. */
bool egui__cmdpalette_ime_rect(const GuiCtx *ctx, GuiRect *out)
{
    if (!ctx || !out || !ctx->cmdpalette.open) return false;
    GuiRect input_r;
    if (!cp_geom(ctx, (GuiRect *)0, &input_r, (GuiRect *)0, (GuiRect *)0,
                 (int16_t *)0, (uint16_t *)0)) {
        return false;
    }
    uint8_t fs = EGUI_DESKTOP ? 14u : 12u;
    int16_t pw = 0, ph = 0;
    egui_measure_text(ctx, "> ", fs, &pw, &ph);
    int16_t lh = egui_font_line_height(ctx, fs);
    int16_t text_x1 = (int16_t)(input_r.x1 + pw + 2);
    int16_t cx = egui__caret_x(ctx, ctx->cmdpalette.query, ctx->cmdpalette.query_len, fs);
    int16_t x1 = (int16_t)(text_x1 + cx);
    if (x1 > input_r.x2 - 3) x1 = (int16_t)(input_r.x2 - 3);
    int16_t y1 = (int16_t)(input_r.y1 + ((input_r.y2 - input_r.y1 + 1) - lh) / 2);
    if (y1 < input_r.y1) y1 = input_r.y1;
    out->x1 = x1;
    out->y1 = y1;
    int16_t rect_w = 2;
#if EGUI_DESKTOP
    if (ctx->ime_comp[0] != '\0') {
        int16_t iw = 0, ih = 0;
        egui_measure_text(ctx, ctx->ime_comp, fs, &iw, &ih);
        if (iw > rect_w) rect_w = iw;
    }
#endif
    out->x2 = (int16_t)(x1 + rect_w);
    out->y2 = (int16_t)(y1 + lh);
    return true;
}

/** Invalidate only the Command Palette box rect (used during caret blink / text updates). */
void egui__cmdpalette_invalidate(GuiCtx *ctx)
{
    if (!ctx || !ctx->cmdpalette.open) return;
    GuiRect box;
    if (cp_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0,
                (int16_t *)0, (uint16_t *)0)) {
        egui_invalidate(ctx, box);
    }
}

/**
 * Paint the backdrop scrim, shadow, query bar (with caret/IME), filtered rows (with
 * category/shortcut badges), scrollbar thumb, and footer ratio inside `tile`.
 */
void egui__cmdpalette_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!ctx || !ctx->cmdpalette.open) return;

    GuiRect box, input_r, list_r, footer_r;
    int16_t row_h = 0;
    uint16_t vis = 0u;
    if (!cp_geom(ctx, &box, &input_r, &list_r, &footer_r, &row_h, &vis)) return;
    egui__paint_backdrop(tile, buf, stride);

    uint8_t rad = EGUI_DESKTOP ? 10u : 6u;
    egui_draw_shadow_rrect(buf, stride, &tile, &tile, box, rad, 3u);

    GuiRect bclip;
    if (!egui__rect_intersect(box, tile, &bclip)) return;

    const GuiCmdPaletteState *cp = &ctx->cmdpalette;
    bool dark = pal_is_dark_theme(ctx);
    GuiColor bg = dark ? EGUI_COL(0x1E, 0x29, 0x3B) : EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = dark ? EGUI_COL(0x33, 0x41, 0x55) : EGUI_COL(0xCB, 0xD5, 0xE1);
    GuiColor div_c = dark ? EGUI_COL(0x33, 0x41, 0x55) : EGUI_COL(0xE2, 0xE8, 0xF0);
    GuiColor in_bg = dark ? EGUI_COL(0x0F, 0x17, 0x2A) : EGUI_COL(0xF8, 0xFA, 0xFC);
    GuiColor fg = dark ? EGUI_COL(0xF1, 0xF5, 0xF9) : EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor muted = dark ? EGUI_COL(0x94, 0xA3, 0xB8) : EGUI_COL(0x64, 0x74, 0x8B);
    GuiColor accent = dark ? EGUI_COL(0x3B, 0x82, 0xF6) : EGUI_COL(0x25, 0x63, 0xEB);
    GuiColor sel_bg = dark ? EGUI_COL(0x1E, 0x3A, 0x8A) : EGUI_COL(0xDB, 0xEA, 0xFE);
    GuiColor hov_bg = dark ? EGUI_COL(0x27, 0x35, 0x49) : EGUI_COL(0xF1, 0xF5, 0xF9);
    GuiColor pill_bg = dark ? EGUI_COL(0x33, 0x41, 0x55) : EGUI_COL(0xE2, 0xE8, 0xF0);
    GuiColor pill_fg = dark ? EGUI_COL(0xE2, 0xE8, 0xF0) : EGUI_COL(0x33, 0x41, 0x55);

    egui_draw_rrect(buf, stride, &tile, &bclip, box, rad, bg);

    /* Query input header band */
    GuiRect hdr_bg = { (int16_t)(box.x1 + 1), (int16_t)(box.y1 + 1),
                       (int16_t)(box.x2 - 1), (int16_t)(list_r.y1 - 2) };
    egui_draw_rrect(buf, stride, &tile, &bclip, hdr_bg, (uint8_t)(rad > 2u ? rad - 2u : 2u), in_bg);

    uint8_t in_fs = EGUI_DESKTOP ? 14u : 12u;
    int16_t pw = 0, ph = 0;
    egui_measure_text(ctx, ">", in_fs, &pw, &ph);
    GuiRect prompt_r = { input_r.x1, input_r.y1, (int16_t)(input_r.x1 + pw + 4), input_r.y2 };
    egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, prompt_r, ">", in_fs, accent,
                           TEXT_ALIGN_LEFT);

    GuiRect text_r = { (int16_t)(prompt_r.x2 + 2), input_r.y1, (int16_t)(input_r.x2 - 4),
                       input_r.y2 };
#if EGUI_DESKTOP
    bool has_ime = (ctx->ime_comp[0] != '\0');
#else
    bool has_ime = false;
#endif
    int16_t lh = egui_font_line_height(ctx, in_fs);
    int16_t cx = egui__caret_x(ctx, cp->query, cp->query_len, in_fs);
    int16_t caret_x = (int16_t)(text_r.x1 + cx);
    int16_t pen_y = (int16_t)(text_r.y1 + ((text_r.y2 - text_r.y1 + 1) - lh) / 2);
    if (pen_y < text_r.y1) pen_y = text_r.y1;

    if (cp->query_len > 0u || has_ime) {
        if (cp->query_len > 0u) {
            egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, text_r, cp->query, in_fs, fg,
                                   TEXT_ALIGN_LEFT);
        }
#if EGUI_DESKTOP
        if (has_ime) {
            GuiRect tclip;
            int16_t ime_w = 0, ime_caret_x = caret_x;
            if (egui__rect_intersect(text_r, bclip, &tclip)) {
                egui__paint_ime_comp(ctx, buf, stride, &tile, &tclip, caret_x, pen_y, lh, in_fs,
                                     fg, accent, &ime_w, &ime_caret_x);
            }
            caret_x = ime_caret_x;
        }
#endif
    } else if (cp->placeholder && cp->placeholder[0]) {
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, text_r, cp->placeholder, in_fs,
                               muted, TEXT_ALIGN_LEFT);
    }
    if (caret_x > text_r.x2 - 1) caret_x = (int16_t)(text_r.x2 - 1);
    GuiRect caret_r = { caret_x, pen_y, (int16_t)(caret_x + 1), (int16_t)(pen_y + lh - 1) };
    egui_draw_rect(buf, stride, &tile, &bclip, caret_r, accent);

    int16_t div_y = (int16_t)(list_r.y1 - 2);
    egui_draw_rect(buf, stride, &tile, &bclip,
                   (GuiRect) { (int16_t)(box.x1 + 1), div_y, (int16_t)(box.x2 - 1), div_y },
                   div_c);

    /* Rows */
    uint8_t row_fs = EGUI_DESKTOP ? 13u : 12u;
    uint8_t meta_fs = EGUI_DESKTOP ? 11u : 12u;
    if (cp->match_count == 0u) {
        GuiRect empty_r = { (int16_t)(list_r.x1 + 8), list_r.y1,
                            (int16_t)(list_r.x2 - 8), (int16_t)(list_r.y1 + row_h - 1) };
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, empty_r, "No matching commands",
                               row_fs, muted, TEXT_ALIGN_CENTER);
    } else {
        for (uint16_t r = 0u; r < vis; r++) {
            uint16_t mpos = (uint16_t)(cp->scroll_row + r);
            if (mpos >= cp->match_count) break;
            uint16_t orig = cp->matches[mpos];
            const GuiCmdItem *it = &cp->items[orig];
            int16_t ry1 = (int16_t)(list_r.y1 + (int16_t)r * row_h);
            int16_t ry2 = (int16_t)(ry1 + row_h - 1);
            GuiRect rr = { list_r.x1, ry1, list_r.x2, ry2 };
            bool is_sel = ((int16_t)mpos == cp->selected);
            bool is_hov = ((int16_t)mpos == cp->hover_row);
            if (is_sel) {
                egui_draw_rrect(buf, stride, &tile, &bclip, rr, 6u, sel_bg);
                GuiRect bar = { (int16_t)(rr.x1 + 1), (int16_t)(rr.y1 + 4),
                                (int16_t)(rr.x1 + 3), (int16_t)(rr.y2 - 4) };
                egui_draw_rect(buf, stride, &tile, &bclip, bar, accent);
            } else if (is_hov) {
                egui_draw_rrect(buf, stride, &tile, &bclip, rr, 6u, hov_bg);
            }

            int16_t right_edge = (int16_t)(rr.x2 - 8);
            if (it->shortcut && it->shortcut[0]) {
                int16_t sw_px = 0, sh_px = 0;
                egui_measure_text(ctx, it->shortcut, meta_fs, &sw_px, &sh_px);
                int16_t pill_w = (int16_t)(sw_px + 12);
                if (pill_w > 120) pill_w = 120;
                int16_t pill_h = (int16_t)(row_h - 10);
                if (pill_h < 14) pill_h = (int16_t)(row_h - 4);
                int16_t py1 = (int16_t)(ry1 + (row_h - pill_h) / 2);
                GuiRect pr = { (int16_t)(right_edge - pill_w + 1), py1, right_edge,
                               (int16_t)(py1 + pill_h - 1) };
                if (pr.x1 > rr.x1 + 60) {
                    egui_draw_rrect(buf, stride, &tile, &bclip, pr, 4u, pill_bg);
                    egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, pr, it->shortcut,
                                           meta_fs, pill_fg, TEXT_ALIGN_CENTER);
                    right_edge = (int16_t)(pr.x1 - 8);
                }
            }

            int16_t lx1 = (int16_t)(rr.x1 + 10);
            if (it->category && it->category[0] && right_edge - lx1 > 110) {
                int16_t cw = 0, ch = 0;
                egui_measure_text(ctx, it->category, meta_fs, &cw, &ch);
                if (cw > 84) cw = 84;
                GuiRect cr = { (int16_t)(right_edge - cw + 1), ry1, right_edge, ry2 };
                egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, cr, it->category,
                                       meta_fs, muted, TEXT_ALIGN_RIGHT);
                right_edge = (int16_t)(cr.x1 - 8);
            }

            if (right_edge > lx1 && it->label) {
                GuiRect lr = { lx1, ry1, right_edge, ry2 };
                egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, lr, it->label, row_fs, fg,
                                       TEXT_ALIGN_LEFT);
            }
        }

        if (cp->match_count > vis) {
            int16_t lh_px = (int16_t)(list_r.y2 - list_r.y1 + 1);
            int16_t thumb_h = (int16_t)((int32_t)lh_px * (int32_t)vis / (int32_t)cp->match_count);
            if (thumb_h < 10) thumb_h = 10;
            int16_t max_sc = (int16_t)(cp->match_count - vis);
            int16_t travel = (int16_t)(lh_px - thumb_h);
            int16_t ty = (int16_t)((max_sc > 0)
                                       ? (list_r.y1 + (int32_t)travel * (int32_t)cp->scroll_row /
                                                          (int32_t)max_sc)
                                       : list_r.y1);
            GuiRect sb = { (int16_t)(box.x2 - 4), ty, (int16_t)(box.x2 - 2),
                           (int16_t)(ty + thumb_h - 1) };
            egui_draw_rect(buf, stride, &tile, &bclip, sb, muted);
        }
    }

    if (footer_r.y1 <= footer_r.y2) {
        egui_draw_rect(buf, stride, &tile, &bclip,
                       (GuiRect) { (int16_t)(box.x1 + 1), footer_r.y1, (int16_t)(box.x2 - 1),
                                   footer_r.y1 },
                       div_c);
        GuiRect ffill = { (int16_t)(footer_r.x1 + 1), (int16_t)(footer_r.y1 + 1),
                          (int16_t)(footer_r.x2 - 1), (int16_t)(footer_r.y2 - 1) };
        egui_draw_rrect(buf, stride, &tile, &bclip, ffill, (uint8_t)(rad > 2u ? rad - 2u : 2u),
                        in_bg);
        GuiRect fl = { (int16_t)(footer_r.x1 + 10), (int16_t)(footer_r.y1 + 1),
                       (int16_t)(footer_r.x2 - 70), footer_r.y2 };
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, fl,
                               "Up/Down Navigate  Enter Run  Esc Close", 11u, muted,
                               TEXT_ALIGN_LEFT);
        char cnt_buf[20];
        uint16_t cur_num = (cp->match_count > 0u && cp->selected >= 0)
                               ? (uint16_t)(cp->selected + 1)
                               : 0u;
        pal_fmt_ratio(cnt_buf, cur_num, cp->match_count);
        GuiRect fr = { (int16_t)(footer_r.x2 - 68), (int16_t)(footer_r.y1 + 1),
                       (int16_t)(footer_r.x2 - 10), footer_r.y2 };
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, fr, cnt_buf, 11u, muted,
                               TEXT_ALIGN_RIGHT);
    }

    egui_draw_rrect_border(buf, stride, &tile, &bclip, box, rad, 1u, bd);
}

/* ---------------------------------------------------------------- autocomplete */

static void ac_rebuild_matches(GuiAutoCompleteState *ac, const char *filter, bool preserve_sel)
{
    uint16_t flen = pal_cstr_len_cap(filter, 128u);
    int32_t prev_orig = (preserve_sel && ac->selected >= 0 && (uint16_t)ac->selected < ac->match_count)
                            ? (int32_t)ac->matches[ac->selected]
                            : -1;
    ac->match_count = 0u;
    if (!ac->items || ac->count == 0u) {
        ac->selected = -1;
        ac->hover_row = -1;
        ac->press_row = -1;
        ac->scroll_row = 0u;
        return;
    }

    if (flen == 0u) {
        uint16_t take = ac->count;
        if (take > (uint16_t)EGUI_AUTOCOMPLETE_MAX_ITEMS) {
            take = (uint16_t)EGUI_AUTOCOMPLETE_MAX_ITEMS;
        }
        for (uint16_t i = 0u; i < take; i++) {
            if (ac->items[i].label) ac->matches[ac->match_count++] = i;
        }
    } else {
        for (uint16_t i = 0u; i < ac->count; i++) {
            const GuiAutoItem *it = &ac->items[i];
            if (!it->label) continue;
            uint16_t s_lbl = pal_score_text(it->label, filter, flen);
            uint16_t s_det = (uint16_t)(pal_score_text(it->detail, filter, flen) / 3u);
            uint16_t best = (s_lbl >= s_det) ? s_lbl : s_det;
            if (best > 0u) {
                pal_insert_match(ac->matches, ac->scores, &ac->match_count,
                                 (uint16_t)EGUI_AUTOCOMPLETE_MAX_ITEMS, i, best);
            }
        }
    }

    ac->hover_row = -1;
    ac->press_row = -1;
    ac->scroll_row = 0u;
    if (ac->match_count == 0u) {
        ac->selected = -1;
        return;
    }
    ac->selected = 0;
    if (prev_orig >= 0) {
        for (uint16_t i = 0u; i < ac->match_count; i++) {
            if ((int32_t)ac->matches[i] == prev_orig) {
                ac->selected = (int16_t)i;
                break;
            }
        }
    }
}

/**
 * Compute anchored popup layout for autocomplete: prefers placing above `ac->anchor`, falls
 * back below if clipped at top, otherwise picks the side with greater remaining viewport space.
 */
static bool ac_geom(const GuiCtx *ctx, GuiRect *out_box, GuiRect *out_hdr,
                    GuiRect *out_list, int16_t *out_row_h, uint16_t *out_vis_rows)
{
    if (!ctx || !ctx->autocomplete.open || ctx->autocomplete.match_count == 0u) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw < 60 || sh < 60) return false;

    const GuiAutoCompleteState *ac = &ctx->autocomplete;
    int16_t w = EGUI_DESKTOP ? 340 : 210;
    if (w > sw - 12) w = (int16_t)(sw - 12);
    if (w < 80) w = (int16_t)(sw - 4);

    int16_t hdr_h = (ac->header[0] != '\0') ? (EGUI_DESKTOP ? 20 : 16) : 0;
    int16_t row_h = EGUI_LAYOUT_LIST_ROW_H;
    int16_t max_rows_fit = (int16_t)((sh - 16 - hdr_h - 8) / row_h);
    if (max_rows_fit < 1) max_rows_fit = 1;
    if (max_rows_fit > 6) max_rows_fit = 6;
    uint16_t vis = (ac->match_count < (uint16_t)max_rows_fit)
                       ? ac->match_count
                       : (uint16_t)max_rows_fit;
    if (vis == 0u) vis = 1u;

    int16_t list_h = (int16_t)((int32_t)vis * row_h);
    int16_t box_h = (int16_t)(4 + hdr_h + list_h + 4);

    int16_t above_y2 = (int16_t)(ac->anchor.y1 - 4);
    int16_t above_y1 = (int16_t)(above_y2 - box_h + 1);
    int16_t below_y1 = (int16_t)(ac->anchor.y2 + 4);
    int16_t below_y2 = (int16_t)(below_y1 + box_h - 1);

    int16_t y1;
    if (above_y1 >= 4) {
        y1 = above_y1;
    } else if (below_y2 <= sh - 4) {
        y1 = below_y1;
    } else {
        int16_t room_above = (int16_t)(ac->anchor.y1 - 4);
        int16_t room_below = (int16_t)(sh - 4 - ac->anchor.y2);
        if (room_above >= room_below) {
            y1 = above_y1;
        } else {
            y1 = below_y1;
        }
        if (y1 + box_h - 1 > sh - 4) y1 = (int16_t)(sh - 4 - box_h + 1);
        if (y1 < 4) y1 = 4;
    }

    int16_t x1 = ac->anchor.x1;
    if (x1 + w - 1 > sw - 4) x1 = (int16_t)(sw - 4 - w + 1);
    if (x1 < 4) x1 = 4;

    GuiRect box = { x1, y1, (int16_t)(x1 + w - 1), (int16_t)(y1 + box_h - 1) };
    if (out_box) *out_box = box;
    if (out_hdr) {
        if (hdr_h > 0) {
            *out_hdr = (GuiRect) { (int16_t)(x1 + 8), (int16_t)(y1 + 2),
                                   (int16_t)(box.x2 - 8), (int16_t)(y1 + 2 + hdr_h - 1) };
        } else {
            *out_hdr = (GuiRect) { 0, 0, -1, -1 };
        }
    }
    int16_t ly1 = (int16_t)(y1 + 4 + hdr_h);
    if (out_list) {
        *out_list = (GuiRect) { (int16_t)(x1 + 4), ly1, (int16_t)(box.x2 - 4),
                                (int16_t)(ly1 + list_h - 1) };
    }
    if (out_row_h) *out_row_h = row_h;
    if (out_vis_rows) *out_vis_rows = vis;
    return true;
}

/** Adjust `ac->scroll_row` so `ac->selected` remains visible in `[0..vis_rows)`. */
static void ac_ensure_visible(GuiCtx *ctx, uint16_t vis_rows)
{
    GuiAutoCompleteState *ac = &ctx->autocomplete;
    if (ac->match_count == 0u || ac->selected < 0) {
        ac->scroll_row = 0u;
        return;
    }
    uint16_t sel = (uint16_t)ac->selected;
    if (sel < ac->scroll_row) {
        ac->scroll_row = sel;
    } else if (sel >= (uint16_t)(ac->scroll_row + vis_rows)) {
        ac->scroll_row = (uint16_t)(sel - vis_rows + 1u);
    }
    uint16_t max_sc = (ac->match_count > vis_rows) ? (uint16_t)(ac->match_count - vis_rows) : 0u;
    if (ac->scroll_row > max_sc) ac->scroll_row = max_sc;
}

/** Invalidate an autocomplete popup rect expanded by its elevation-2 drop shadow. */
static void ac_invalidate_shadow_rect(GuiCtx *ctx, GuiRect r)
{
    /* Elevation tier 2 shadow: spread = 12, dy = 4. */
    GuiRect sr = {
        egui__clamp_i16((int32_t)r.x1 - 12),
        egui__clamp_i16((int32_t)r.y1 - 8),
        egui__clamp_i16((int32_t)r.x2 + 12),
        egui__clamp_i16((int32_t)r.y2 + 16),
    };
    egui_invalidate(ctx, sr);
}

/**
 * Dismiss the autocomplete popup, invalidate its previous bounds, clear pointers, and invoke
 * `on_close` when `fire_on_close` is true.
 */
static void ac_close_internal(GuiCtx *ctx, bool fire_on_close)
{
    if (!ctx || !ctx->autocomplete.open) return;
    GuiRect old_r;
    bool had_r = ac_geom(ctx, &old_r, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0);
    void (*on_close)(void *user) = ctx->autocomplete.on_close;
    ctx->autocomplete.open = false;
    ctx->autocomplete.owner_node = EGUI_NULL_IDX;
    ctx->autocomplete.match_count = 0u;
    ctx->autocomplete.selected = -1;
    ctx->autocomplete.hover_row = -1;
    ctx->autocomplete.press_row = -1;
    ctx->autocomplete.scroll_row = 0u;
    ctx->autocomplete.on_select = (GuiAutoSelectFn)0;
    ctx->autocomplete.on_close = (void (*)(void *))0;
    if (had_r) ac_invalidate_shadow_rect(ctx, old_r);
    if (fire_on_close && on_close) on_close(ctx->user_data);
}

/** Close autocomplete and deliver `on_select` for filtered match index `match_pos`. */
static void ac_commit(GuiCtx *ctx, uint16_t match_pos)
{
    GuiAutoCompleteState *ac = &ctx->autocomplete;
    if (!ctx || !ac->open || match_pos >= ac->match_count) return;
    uint16_t orig_idx = ac->matches[match_pos];
    const GuiAutoItem *item = (ac->items && orig_idx < ac->count) ? &ac->items[orig_idx]
                                                                  : (const GuiAutoItem *)0;
    GuiAutoSelectFn cb = ac->on_select;
    ac_close_internal(ctx, false);
    if (cb && item) cb(orig_idx, item, ctx->user_data);
}

/** Map screen `(x, y)` inside the autocomplete list rect to filtered match index (`-1` none). */
static int16_t ac_hit_row(const GuiCtx *ctx, int16_t x, int16_t y)
{
    GuiRect list_r;
    int16_t row_h = 0;
    uint16_t vis = 0u;
    if (!ac_geom(ctx, (GuiRect *)0, (GuiRect *)0, &list_r, &row_h, &vis)) return -1;
    if (!egui__pt_in_rect(list_r, x, y) || row_h <= 0) return -1;
    int16_t rel = (int16_t)((y - list_r.y1) / row_h);
    if (rel < 0 || (uint16_t)rel >= vis) return -1;
    uint16_t idx = (uint16_t)(ctx->autocomplete.scroll_row + (uint16_t)rel);
    if (idx >= ctx->autocomplete.match_count) return -1;
    return (int16_t)idx;
}

/**
 * Open or refresh the anchored autocomplete popup for `owner_node` using `items[0..count)`
 * filtered by `filter`. Closes immediately if zero candidates match.
 */
void egui_autocomplete_open(GuiCtx *ctx, GuiIdx owner_node, GuiRect anchor,
                            const char *header, const GuiAutoItem *items, uint16_t count,
                            const char *filter, GuiAutoSelectFn on_select,
                            void (*on_close)(void *user))
{
    if (!ctx) return;
    GuiRect old_r;
    bool had_r = ac_geom(ctx, &old_r, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0);

    GuiAutoCompleteState *ac = &ctx->autocomplete;
    ac->open = true;
    ac->owner_node = owner_node;
    ac->anchor = anchor;
    ac->items = items;
    ac->count = count;
    pal_copy_str(ac->header, (uint16_t)sizeof(ac->header), header);
    ac->on_select = on_select;
    ac->on_close = on_close;
    ac_rebuild_matches(ac, filter, false);

    if (ac->match_count == 0u) {
        ac->open = false;
        if (had_r) ac_invalidate_shadow_rect(ctx, old_r);
        return;
    }

    GuiRect new_r;
    if (had_r) ac_invalidate_shadow_rect(ctx, old_r);
    if (ac_geom(ctx, &new_r, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0)) {
        ac_invalidate_shadow_rect(ctx, new_r);
    }
}

/**
 * Reposition and re-filter the open autocomplete popup as the user types; auto-closes if no
 * items remain matching `filter`.
 */
void egui_autocomplete_update(GuiCtx *ctx, GuiRect anchor, const char *filter)
{
    if (!ctx || !ctx->autocomplete.open) return;
    GuiRect old_r;
    bool had_r = ac_geom(ctx, &old_r, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0);

    GuiAutoCompleteState *ac = &ctx->autocomplete;
    ac->anchor = anchor;
    ac_rebuild_matches(ac, filter, true);
    if (ac->match_count == 0u) {
        ac_close_internal(ctx, false);
        if (had_r) ac_invalidate_shadow_rect(ctx, old_r);
        return;
    }

    uint16_t vis = 1u;
    GuiRect new_r;
    if (ac_geom(ctx, &new_r, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, &vis)) {
        ac_ensure_visible(ctx, vis);
        if (had_r) ac_invalidate_shadow_rect(ctx, old_r);
        ac_invalidate_shadow_rect(ctx, new_r);
        return;
    }
    if (had_r) ac_invalidate_shadow_rect(ctx, old_r);
}

/** Programmatically close the autocomplete popup without invoking `on_close`. */
void egui_autocomplete_close(GuiCtx *ctx)
{
    ac_close_internal(ctx, false);
}

/** Return true if the autocomplete popup is open and has at least one matching candidate. */
bool egui_autocomplete_is_open(const GuiCtx *ctx)
{
    return ctx && ctx->autocomplete.open && ctx->autocomplete.match_count > 0u;
}

/** Return the number of filtered autocomplete candidates currently displayed. */
uint16_t egui_autocomplete_match_count(const GuiCtx *ctx)
{
    return egui_autocomplete_is_open(ctx) ? ctx->autocomplete.match_count : 0u;
}

/** Return the original `items[]` index of the highlighted autocomplete row, or `-1`. */
int16_t egui_autocomplete_selected_item(const GuiCtx *ctx)
{
    if (!egui_autocomplete_is_open(ctx) || ctx->autocomplete.selected < 0) return -1;
    uint16_t pos = (uint16_t)ctx->autocomplete.selected;
    if (pos >= ctx->autocomplete.match_count) return -1;
    return (int16_t)ctx->autocomplete.matches[pos];
}

/** Compute the outer screen-space bounding rect of the open autocomplete popup. */
bool egui_autocomplete_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    return ac_geom(ctx, out_rect, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0);
}

/** Compute the screen-space rect of visible autocomplete row `visible_row`. */
bool egui_autocomplete_item_rect(const GuiCtx *ctx, uint16_t visible_row, GuiRect *out_rect)
{
    GuiRect list_r;
    int16_t row_h = 0;
    uint16_t vis = 0u;
    if (!ac_geom(ctx, (GuiRect *)0, (GuiRect *)0, &list_r, &row_h, &vis)) return false;
    if (visible_row >= vis ||
        (uint16_t)(ctx->autocomplete.scroll_row + visible_row) >= ctx->autocomplete.match_count) {
        return false;
    }
    if (out_rect) {
        int16_t ry1 = (int16_t)(list_r.y1 + (int16_t)visible_row * row_h);
        *out_rect = (GuiRect) { list_r.x1, ry1, list_r.x2, (int16_t)(ry1 + row_h - 1) };
    }
    return true;
}

/**
 * Handle pointer press/release on the non-modal autocomplete popup; clicks outside close the
 * popup and return false so the underlying input/prompt receives the event.
 */
bool egui__autocomplete_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (!egui_autocomplete_is_open(ctx)) return false;
    GuiRect box;
    if (!ac_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0)) {
        return false;
    }
    int16_t hit = ac_hit_row(ctx, x, y);
    if (pressed) {
        if (!ctx->touch_active) {
            if (!egui__pt_in_rect(box, x, y)) {
                ac_close_internal(ctx, true);
                return false; /* let click fall through to underlying widget */
            }
            ctx->touch_active = true;
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->autocomplete.press_row = (hit >= 0) ? hit : -2;
            ctx->autocomplete.hover_row = hit;
            if (hit >= 0) ctx->autocomplete.selected = hit;
            egui_invalidate(ctx, box);
            return true;
        }
        return ctx->autocomplete.press_row != -1;
    }
    int16_t pr = ctx->autocomplete.press_row;
    if (pr == -1) return false;
    ctx->autocomplete.press_row = -1;
    ctx->touch_active = false;
    ctx->touch_node = EGUI_NULL_IDX;
    if (pr >= 0 && hit == pr && (uint16_t)pr < ctx->autocomplete.match_count) {
        ac_commit(ctx, (uint16_t)pr);
    } else {
        egui_invalidate(ctx, box);
    }
    return true;
}

/** Track hovered row inside the autocomplete box and clear hover when moving outside. */
bool egui__autocomplete_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (!egui_autocomplete_is_open(ctx)) return false;
    GuiRect box;
    if (!ac_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, (uint16_t *)0)) {
        return false;
    }
    if (!egui__pt_in_rect(box, x, y)) {
        if (ctx->autocomplete.hover_row >= 0) {
            ctx->autocomplete.hover_row = -1;
            egui_invalidate(ctx, box);
        }
        return false;
    }
    int16_t nh = ac_hit_row(ctx, x, y);
    if (ctx->autocomplete.hover_row != nh) {
        ctx->autocomplete.hover_row = nh;
        if (nh >= 0) ctx->autocomplete.selected = nh;
        egui_invalidate(ctx, box);
    }
    return true;
}

/**
 * Handle Escape/Up/Down/PageUp/PageDown/Tab/unmodified-Enter for autocomplete; returns false
 * for typing keys so the owner input/textarea continues receiving characters.
 */
bool egui__autocomplete_key(GuiCtx *ctx, GuiKey key, bool pressed)
{
    if (!egui_autocomplete_is_open(ctx)) return false;
    GuiAutoCompleteState *ac = &ctx->autocomplete;

    if (key == EGUI_KEY_ESCAPE) {
        if (pressed) ac_close_internal(ctx, true);
        return true;
    }
    if (key == EGUI_KEY_UP || key == EGUI_KEY_DOWN ||
        key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN) {
        if (!pressed) return true;
        GuiRect box;
        uint16_t vis = 1u;
        if (!ac_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, &vis)) return true;
        if (key == EGUI_KEY_DOWN) {
            ac->selected = (int16_t)((ac->selected < 0)
                                         ? 0
                                         : ((ac->selected + 1) % (int16_t)ac->match_count));
        } else if (key == EGUI_KEY_UP) {
            ac->selected = (int16_t)((ac->selected < 0)
                                         ? (int16_t)(ac->match_count - 1u)
                                         : ((ac->selected + (int16_t)ac->match_count - 1) %
                                            (int16_t)ac->match_count));
        } else if (key == EGUI_KEY_PAGE_DOWN) {
            int32_t nxt = (int32_t)ac->selected + (int32_t)vis;
            if (nxt >= (int32_t)ac->match_count) nxt = (int32_t)ac->match_count - 1;
            ac->selected = (int16_t)nxt;
        } else {
            int32_t prv = (int32_t)ac->selected - (int32_t)vis;
            if (prv < 0) prv = 0;
            ac->selected = (int16_t)prv;
        }
        ac_ensure_visible(ctx, vis);
        egui_invalidate(ctx, box);
        return true;
    }
    if (key == EGUI_KEY_TAB) {
        if (pressed && ac->selected >= 0 && (uint16_t)ac->selected < ac->match_count) {
            ac_commit(ctx, (uint16_t)ac->selected);
        }
        return true;
    }
    if (key == EGUI_KEY_ENTER && !(ctx->key_mods & EGUI_MOD_SHIFT)) {
        if (pressed && ac->selected >= 0 && (uint16_t)ac->selected < ac->match_count) {
            ac_commit(ctx, (uint16_t)ac->selected);
        }
        return true;
    }
    return false;
}

/** Scroll autocomplete candidates when wheel events occur over the popup box. */
bool egui__autocomplete_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dy)
{
    if (!egui_autocomplete_is_open(ctx)) return false;
    GuiRect box;
    uint16_t vis = 1u;
    if (!ac_geom(ctx, &box, (GuiRect *)0, (GuiRect *)0, (int16_t *)0, &vis)) return false;
    if (!egui__pt_in_rect(box, x, y)) return false;
    GuiAutoCompleteState *ac = &ctx->autocomplete;
    if (ac->match_count <= vis || dy == 0) return true;
    int32_t step = (dy > 0) ? 1 : -1;
    int32_t ns = (int32_t)ac->scroll_row + step;
    int32_t max_sc = (int32_t)(ac->match_count - vis);
    if (ns < 0) ns = 0;
    if (ns > max_sc) ns = max_sc;
    if ((uint16_t)ns != ac->scroll_row) {
        ac->scroll_row = (uint16_t)ns;
        egui_invalidate(ctx, box);
    }
    return true;
}

/** Return `EGUI_CURSOR_POINTER` when hovering an autocomplete row, else `EGUI_CURSOR_DEFAULT`. */
GuiCursor egui__autocomplete_cursor(const GuiCtx *ctx)
{
    if (!egui_autocomplete_is_open(ctx)) return EGUI_CURSOR_DEFAULT;
    if (ac_hit_row(ctx, ctx->pointer_x, ctx->pointer_y) >= 0) {
        return EGUI_CURSOR_POINTER;
    }
    return EGUI_CURSOR_DEFAULT;
}

/** Paint the autocomplete shadow card, optional header divider, candidate rows, and scrollbar. */
void egui__autocomplete_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_autocomplete_is_open(ctx)) return;
    GuiRect box, hdr_r, list_r;
    int16_t row_h = 0;
    uint16_t vis = 0u;
    if (!ac_geom(ctx, &box, &hdr_r, &list_r, &row_h, &vis)) return;

    egui_draw_shadow_rrect(buf, stride, &tile, &tile, box, 6u, 2u);

    GuiRect bclip;
    if (!egui__rect_intersect(box, tile, &bclip)) return;

    const GuiAutoCompleteState *ac = &ctx->autocomplete;
    bool dark = pal_is_dark_theme(ctx);
    GuiColor bg = dark ? EGUI_COL(0x1E, 0x29, 0x3B) : EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = dark ? EGUI_COL(0x33, 0x41, 0x55) : EGUI_COL(0xCB, 0xD5, 0xE1);
    GuiColor div_c = dark ? EGUI_COL(0x33, 0x41, 0x55) : EGUI_COL(0xE2, 0xE8, 0xF0);
    GuiColor fg = dark ? EGUI_COL(0xF1, 0xF5, 0xF9) : EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor muted = dark ? EGUI_COL(0x94, 0xA3, 0xB8) : EGUI_COL(0x64, 0x74, 0x8B);
    GuiColor accent = dark ? EGUI_COL(0x3B, 0x82, 0xF6) : EGUI_COL(0x25, 0x63, 0xEB);
    GuiColor sel_bg = dark ? EGUI_COL(0x1E, 0x3A, 0x8A) : EGUI_COL(0xDB, 0xEA, 0xFE);
    GuiColor hov_bg = dark ? EGUI_COL(0x27, 0x35, 0x49) : EGUI_COL(0xF1, 0xF5, 0xF9);

    egui_draw_rrect(buf, stride, &tile, &bclip, box, 6u, bg);

    if (hdr_r.y1 <= hdr_r.y2 && ac->header[0] != '\0') {
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, hdr_r, ac->header, 11u, muted,
                               TEXT_ALIGN_LEFT);
        int16_t dy = (int16_t)(list_r.y1 - 1);
        egui_draw_rect(buf, stride, &tile, &bclip,
                       (GuiRect) { (int16_t)(box.x1 + 1), dy, (int16_t)(box.x2 - 1), dy },
                       div_c);
    }

    uint8_t row_fs = 12u;
    uint8_t det_fs = EGUI_DESKTOP ? 11u : 12u;
    for (uint16_t r = 0u; r < vis; r++) {
        uint16_t mpos = (uint16_t)(ac->scroll_row + r);
        if (mpos >= ac->match_count) break;
        uint16_t orig = ac->matches[mpos];
        const GuiAutoItem *it = &ac->items[orig];
        int16_t ry1 = (int16_t)(list_r.y1 + (int16_t)r * row_h);
        int16_t ry2 = (int16_t)(ry1 + row_h - 1);
        GuiRect rr = { list_r.x1, ry1, list_r.x2, ry2 };
        bool is_sel = ((int16_t)mpos == ac->selected);
        bool is_hov = ((int16_t)mpos == ac->hover_row);
        if (is_sel) {
            egui_draw_rrect(buf, stride, &tile, &bclip, rr, 4u, sel_bg);
            GuiRect bar = { (int16_t)(rr.x1 + 1), (int16_t)(rr.y1 + 3),
                            (int16_t)(rr.x1 + 3), (int16_t)(rr.y2 - 3) };
            egui_draw_rect(buf, stride, &tile, &bclip, bar, accent);
        } else if (is_hov) {
            egui_draw_rrect(buf, stride, &tile, &bclip, rr, 4u, hov_bg);
        }

        int16_t lx1 = (int16_t)(rr.x1 + 8);
        int16_t rx2 = (int16_t)(rr.x2 - 8);
        if (it->detail && it->detail[0] && rx2 - lx1 > 120) {
            int16_t avail = (int16_t)(rx2 - lx1);
            int16_t dw = 0, dh = 0;
            egui_measure_text(ctx, it->detail, det_fs, &dw, &dh);
            int16_t max_dw = (int16_t)((avail * 45) / 100);
            if (dw > max_dw) dw = max_dw;
            GuiRect dr = { (int16_t)(rx2 - dw + 1), ry1, rx2, ry2 };
            egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, dr, it->detail, det_fs,
                                   muted, TEXT_ALIGN_RIGHT);
            rx2 = (int16_t)(dr.x1 - 8);
        }
        if (rx2 > lx1 && it->label) {
            GuiRect lr = { lx1, ry1, rx2, ry2 };
            egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, lr, it->label, row_fs, fg,
                                   TEXT_ALIGN_LEFT);
        }
    }

    if (ac->match_count > vis) {
        int16_t lh_px = (int16_t)(list_r.y2 - list_r.y1 + 1);
        int16_t thumb_h = (int16_t)((int32_t)lh_px * (int32_t)vis / (int32_t)ac->match_count);
        if (thumb_h < 8) thumb_h = 8;
        int16_t max_sc = (int16_t)(ac->match_count - vis);
        int16_t travel = (int16_t)(lh_px - thumb_h);
        int16_t ty = (int16_t)((max_sc > 0)
                                   ? (list_r.y1 + (int32_t)travel * (int32_t)ac->scroll_row /
                                                      (int32_t)max_sc)
                                   : list_r.y1);
        egui_draw_rect(buf, stride, &tile, &bclip,
                       (GuiRect) { (int16_t)(box.x2 - 4), ty, (int16_t)(box.x2 - 2),
                                   (int16_t)(ty + thumb_h - 1) },
                       muted);
    }

    egui_draw_rrect_border(buf, stride, &tile, &bclip, box, 6u, 1u, bd);
}

#else
typedef int egui_disabled_tu_palette_t;
#endif /* EGUI_USE_OVERLAYS */
