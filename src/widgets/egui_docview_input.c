/*
 * egui_docview_input.c - TAG_DOCVIEW pointer hit-testing, hover/cursor,
 *                        drag selection, keyboard shortcuts, and clipboard copy.
 */
#include "widgets/egui_docview_internal.h"

#if EGUI_USE_DOCVIEW

/**
 * Normalize `(anchor, caret)` selection endpoints into forward-ordered `(start, end)` bounds
 * clamped to valid blocks/slices; returns false when selection is empty.
 */
bool egui__dv_has_nonempty_sel(const GuiDocViewSlot *s,
                               uint32_t *out_sb, uint32_t *out_so,
                               uint32_t *out_eb, uint32_t *out_eo)
{
    if (!s || !s->blocks || s->count == 0u) return false;
    uint32_t sb = s->sel_anchor_block;
    uint32_t so = s->sel_anchor_off;
    uint32_t eb = s->sel_caret_block;
    uint32_t eo = s->sel_caret_off;
    if (sb >= s->count) {
        sb = s->count - 1u;
        so = dv_slice_len(s->blocks[sb].text, s->blocks[sb].text_len);
    } else {
        uint32_t sl = dv_slice_len(s->blocks[sb].text, s->blocks[sb].text_len);
        if (so > sl) so = sl;
    }
    if (eb >= s->count) {
        eb = s->count - 1u;
        eo = dv_slice_len(s->blocks[eb].text, s->blocks[eb].text_len);
    } else {
        uint32_t el = dv_slice_len(s->blocks[eb].text, s->blocks[eb].text_len);
        if (eo > el) eo = el;
    }
    if (sb > eb || (sb == eb && so > eo)) {
        uint32_t tb = sb, to = so;
        sb = eb; so = eo;
        eb = tb; eo = to;
    }
    if (sb == eb && so == eo) return false;
    if (out_sb) *out_sb = sb;
    if (out_so) *out_so = so;
    if (out_eb) *out_eb = eb;
    if (out_eo) *out_eo = eo;
    return true;
}

/** Target region classification returned by `dv_hit_test_point`. */
typedef enum {
    DV_HIT_NONE = 0,
    DV_HIT_COPY_BTN = 1,
    DV_HIT_TOOL_HEADER = 2,
    DV_HIT_TEXT = 3,
    DV_HIT_ACTION_BTN = 4
} DvHitPart;

/**
 * Map screen coordinate `(x, y)` inside `TAG_DOCVIEW` to an interactive affordance (copy
 * button, collapsible tool header, action button) or the nearest block & byte offset for
 * text selection / link clicks, using checkpoint-accelerated scrolling offsets.
 */
static DvHitPart dv_hit_test_point(const GuiCtx *ctx, GuiIdx idx, const GuiDocViewSlot *s,
                                   int16_t x, int16_t y,
                                   uint32_t *out_bi, uint32_t *out_off,
                                   bool *out_is_link, DvLinkInfo *out_link,
                                   uint8_t *out_act_idx)
{
    if (out_is_link) *out_is_link = false;
    if (out_link) memset(out_link, 0, sizeof(*out_link));
    if (out_act_idx) *out_act_idx = 0u;
    if (!s || !s->blocks || s->count == 0u) return DV_HIT_NONE;
    GuiRect body;
    int16_t cx1 = 0, cw = 0, pad_y = 0;
    uint8_t base_fs = 14u;
    if (!egui__dv_geometry(ctx, idx, &body, &cx1, &cw, &pad_y, &base_fs, (CssComputed *)0)) {
        return DV_HIT_NONE;
    }
    if (x < body.x1 || x > body.x2 || y < body.y1 || y > body.y2) return DV_HIT_NONE;

    int32_t total_h = egui__dv_compute_total_h(ctx, s, cw, pad_y, base_fs);
    int32_t view_h = (int32_t)body.y2 - body.y1 + 1;
    int32_t max_s = (total_h > view_h) ? (total_h - view_h) : 0;
    int32_t sy = s->scroll_y;
    if (sy < 0) sy = 0;
    if (sy > max_s) sy = max_s;

    int32_t doc_y = (int32_t)(y - body.y1) + sy;
    uint32_t bi = 0u;
    int64_t cur_y = pad_y;
    egui__dv_find_start_block(s, cw, pad_y, base_fs, doc_y, &bi, &cur_y);

    uint32_t closest_text_bi = s->count;
    uint32_t closest_text_off = 0u;
    int64_t best_dist = 0x7FFFFFFF;

    for (; bi < s->count; bi++) {
        DvBlockMetrics bm;
        egui__dv_block_metrics(ctx, s, bi, cw, base_fs, &bm);
        int64_t btop = cur_y;
        int64_t bbot = cur_y + bm.total_h - 1;
        int64_t sy1 = (int64_t)body.y1 + btop - sy;
        int64_t sy2 = (int64_t)body.y1 + bbot - sy;
        int16_t blk_x1 = (int16_t)(cx1 + bm.box_x1_rel);
        int16_t blk_x2 = (int16_t)(cx1 + bm.box_x2_rel);
        int16_t blk_w = (int16_t)(blk_x2 - blk_x1 + 1);

        if (bm.has_copy && x >= cx1 + bm.copy_x1_rel && x <= cx1 + bm.copy_x2_rel &&
            (int64_t)y >= sy1 + bm.copy_y1_rel && (int64_t)y <= sy1 + bm.copy_y2_rel) {
            if (out_bi) *out_bi = bi;
            if (out_off) *out_off = 0u;
            return DV_HIT_COPY_BTN;
        }
        if (s->blocks[bi].kind == EGUI_DOC_TOOL_CALL &&
            x >= blk_x1 && x <= blk_x2 &&
            (int64_t)y >= sy1 && (int64_t)y < sy1 + bm.hdr_h) {
            if (out_bi) *out_bi = bi;
            if (out_off) *out_off = 0u;
            return DV_HIT_TOOL_HEADER;
        }
        if (bm.action_count > 0u &&
            (int64_t)y >= sy1 + bm.action_y1_rel && (int64_t)y <= sy1 + bm.action_y2_rel) {
            for (uint8_t ai = 0u; ai < bm.action_count; ai++) {
                if (x >= cx1 + bm.action_x1_rel[ai] && x <= cx1 + bm.action_x2_rel[ai]) {
                    if (out_bi) *out_bi = bi;
                    if (out_off) *out_off = 0u;
                    if (out_act_idx) *out_act_idx = ai;
                    return DV_HIT_ACTION_BTN;
                }
            }
        }
        if (bm.has_text) {
            int64_t dist = 0;
            if ((int64_t)y < sy1) dist = sy1 - (int64_t)y;
            else if ((int64_t)y > sy2) dist = (int64_t)y - sy2;
            if (dist < best_dist) {
                best_dist = dist;
                closest_text_bi = bi;
                const GuiDocBlock *b = &s->blocks[bi];
                uint32_t tlen = dv_slice_len(b->text, b->text_len);
                DvWalkRes wr;
                if (b->kind == EGUI_DOC_DIFF) {
                    uint8_t hdr_fs = (base_fs > 2u) ? (uint8_t)(base_fs - 2u) : base_fs;
                    wr = egui__dv_diff_walk(ctx, DV_WALK_HIT, b->text, tlen, bm.text_fs, hdr_fs, blk_w,
                                      false, 0u, 0u, (GuiColor *)0, 0, (const GuiRect *)0,
                                      (const GuiRect *)0, blk_x1, sy1 + bm.text_y_rel, x, (int64_t)y);
                } else if (b->kind == EGUI_DOC_TABLE) {
                    wr = egui__dv_table_walk(ctx, DV_WALK_HIT, b->text, tlen, bm.text_fs, blk_w, 0u, false,
                                       false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                       (const GuiRect *)0, (const GuiRect *)0,
                                       blk_x1, sy1 + bm.text_y_rel, x, (int64_t)y);
                } else {
                    wr = egui__dv_walk_block_text(
                        ctx, s, b, DV_WALK_HIT, b->text, tlen, bm.text_fs, bm.text_w,
                        bm.text_bold, 0u, false, false, 0u, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                        (const GuiRect *)0, (const GuiRect *)0,
                        (int16_t)(cx1 + bm.text_x_rel), sy1 + bm.text_y_rel, x, (int64_t)y);
                }
                closest_text_off = wr.hit_off;
                if (dist == 0 && wr.hit_is_link) {
                    if (out_is_link) *out_is_link = true;
                    if (out_link) *out_link = wr.hit_link;
                } else if (dist == 0) {
                    if (out_is_link) *out_is_link = false;
                }
            }
        }
        if (btop > doc_y && closest_text_bi < s->count) break;
        cur_y += bm.total_h + DV_DOC_GAP;
    }

    if (closest_text_bi < s->count) {
        if (out_bi) *out_bi = closest_text_bi;
        if (out_off) *out_off = closest_text_off;
        return DV_HIT_TEXT;
    }
    return DV_HIT_NONE;
}

/** Update hovered copy/tool-header/action button or Markdown link state and repaint if changed. */
void egui__docview_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s) return;
    uint32_t bi = 0u, off = 0u;
    bool is_link = false;
    DvLinkInfo li;
    uint8_t act_idx = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off, &is_link, &li, &act_idx);
    int32_t new_copy = (part == DV_HIT_COPY_BTN) ? (int32_t)bi : -1;
    int32_t new_tool = (part == DV_HIT_TOOL_HEADER) ? (int32_t)bi : -1;
    int32_t new_link_blk = (part == DV_HIT_TEXT && is_link) ? (int32_t)bi : -1;
    uint32_t new_link_s = (new_link_blk >= 0) ? li.link_s : 0u;
    int32_t new_act_blk = (part == DV_HIT_ACTION_BTN) ? (int32_t)bi : -1;
    int8_t new_act_idx = (part == DV_HIT_ACTION_BTN) ? (int8_t)act_idx : -1;
    if (s->hover_copy_block != new_copy || s->hover_tool_block != new_tool ||
        s->hover_link_block != new_link_blk || s->hover_link_s != new_link_s ||
        s->hover_action_block != new_act_blk || s->hover_action_idx != new_act_idx) {
        s->hover_copy_block = new_copy;
        s->hover_tool_block = new_tool;
        s->hover_link_block = new_link_blk;
        s->hover_link_s = new_link_s;
        s->hover_action_block = new_act_blk;
        s->hover_action_idx = new_act_idx;
        egui_invalidate_node(ctx, idx);
    }
}

/** Clear all docview hover targets when pointer leaves the widget. */
void egui__docview_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s) return;
    if (s->hover_copy_block != -1 || s->hover_tool_block != -1 ||
        s->hover_link_block != -1 || s->hover_link_s != 0u ||
        s->hover_action_block != -1 || s->hover_action_idx != -1) {
        s->hover_copy_block = -1;
        s->hover_tool_block = -1;
        s->hover_link_block = -1;
        s->hover_link_s = 0u;
        s->hover_action_block = -1;
        s->hover_action_idx = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/** Return hand pointer over interactive affordances/links, else I-beam if selectable. */
GuiCursor egui__docview_cursor(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiDocViewSlot *s = egui__dv_find_slot_c(ctx, idx);
    if (!s) return EGUI_CURSOR_DEFAULT;
    if (s->hover_copy_block >= 0 || s->hover_tool_block >= 0 ||
        s->hover_link_block >= 0 || s->hover_action_block >= 0) {
        return EGUI_CURSOR_POINTER;
    }
    return (s->flags & EGUI_DOCVIEW_SELECTABLE) ? EGUI_CURSOR_TEXT : EGUI_CURSOR_DEFAULT;
}

/**
 * Handle pointer-down inside `TAG_DOCVIEW`: single-click starts drag selection, double-click
 * selects UTF-8 word bounds, triple-click selects the entire block, or clears selection on empty hit.
 */
void egui__docview_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s || (s->flags & EGUI_DOCVIEW_SELECTABLE) == 0u) return;
    uint32_t bi = 0u, off = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off,
                                       (bool *)0, (DvLinkInfo *)0, (uint8_t *)0);
    if (part == DV_HIT_COPY_BTN || part == DV_HIT_TOOL_HEADER || part == DV_HIT_ACTION_BTN) {
        s->dragging_sel = false;
        return;
    }
    if (part == DV_HIT_TEXT) {
        if ((ctx->click_count == 2u || ctx->click_count == 3u) &&
            s->blocks && bi < s->count) {
            uint32_t blen = dv_slice_len(s->blocks[bi].text, s->blocks[bi].text_len);
            s->dragging_sel = false;
            s->sel_anchor_block = bi;
            s->sel_caret_block = bi;
            if (ctx->click_count == 3u || !s->blocks[bi].text || blen == 0u) {
                s->sel_anchor_off = 0u;
                s->sel_caret_off = blen;
            } else {
                uint32_t win_s = (off > 16384u) ? (off - 16384u) : 0u;
                if (win_s > 0u) {
                    while (win_s < blen && (((uint8_t)s->blocks[bi].text[win_s] & 0xC0u) == 0x80u)) {
                        win_s++;
                    }
                }
                uint32_t rem = blen - win_s;
                uint16_t win_len = (rem > 32768u) ? 32768u : (uint16_t)rem;
                if (rem > 32768u) {
                    while (win_len > 0u &&
                           (((uint8_t)s->blocks[bi].text[win_s + win_len] & 0xC0u) == 0x80u)) {
                        win_len--;
                    }
                }
                uint16_t rel_pos = (off >= win_s && (off - win_s) <= win_len)
                                       ? (uint16_t)(off - win_s)
                                       : 0u;
                uint16_t wa = rel_pos, wb = rel_pos;
                egui__utf8_word_bounds(s->blocks[bi].text + win_s, win_len, rel_pos, &wa, &wb);
                s->sel_anchor_off = win_s + wa;
                s->sel_caret_off = win_s + wb;
            }
            egui_invalidate_node(ctx, idx);
            return;
        }
        s->dragging_sel = true;
        s->sel_anchor_block = bi;
        s->sel_anchor_off = off;
        s->sel_caret_block = bi;
        s->sel_caret_off = off;
        egui_invalidate_node(ctx, idx);
    } else if (egui__dv_has_nonempty_sel(s, (uint32_t *)0, (uint32_t *)0,
                                         (uint32_t *)0, (uint32_t *)0)) {
        s->dragging_sel = false;
        s->sel_anchor_block = 0u;
        s->sel_anchor_off = 0u;
        s->sel_caret_block = 0u;
        s->sel_caret_off = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

/** Extend active `TAG_DOCVIEW` drag selection caret as pointer moves during button press. */
bool egui__docview_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s || !s->dragging_sel || (s->flags & EGUI_DOCVIEW_SELECTABLE) == 0u) return false;
    uint32_t bi = 0u, off = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off,
                                       (bool *)0, (DvLinkInfo *)0, (uint8_t *)0);
    if (part != DV_HIT_TEXT) return true;
    if (s->sel_caret_block != bi || s->sel_caret_off != off) {
        s->sel_caret_block = bi;
        s->sel_caret_off = off;
        egui_invalidate_node(ctx, idx);
    }
    return true;
}

/**
 * Handle click completion (when not ending a multi-char drag): dispatches action buttons,
 * code/diff Copy button, tool-call collapse toggle, or Markdown inline link callback.
 */
void egui__docview_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s) return;
    bool was_drag_sel = s->dragging_sel &&
                        egui__dv_has_nonempty_sel(s, (uint32_t *)0, (uint32_t *)0,
                                                  (uint32_t *)0, (uint32_t *)0);
    s->dragging_sel = false;
    if (was_drag_sel) return;

    uint32_t bi = 0u, off = 0u;
    bool is_link = false;
    DvLinkInfo li;
    uint8_t act_idx = 0u;
    DvHitPart part = dv_hit_test_point(ctx, idx, s, x, y, &bi, &off, &is_link, &li, &act_idx);
    if (part == DV_HIT_ACTION_BTN && s->blocks && bi < s->count &&
        s->blocks[bi].actions && act_idx < s->blocks[bi].action_count) {
        const GuiDocAction *act = &s->blocks[bi].actions[act_idx];
        if (!act->disabled && s->on_block_action) {
            s->on_block_action(idx, bi, s->blocks[bi].id, act->id, ctx->user_data);
        }
    } else if (part == DV_HIT_COPY_BTN && s->blocks && bi < s->count &&
        (s->blocks[bi].kind == EGUI_DOC_CODE || s->blocks[bi].kind == EGUI_DOC_DIFF)) {
        if (s->on_copy_code) {
            uint32_t clen = dv_slice_len(s->blocks[bi].text, s->blocks[bi].text_len);
            s->on_copy_code(idx, bi, s->blocks[bi].text, clen, ctx->user_data);
        }
    } else if (part == DV_HIT_TOOL_HEADER && s->blocks && bi < s->count &&
               s->blocks[bi].kind == EGUI_DOC_TOOL_CALL) {
        bool next_col = !egui__dv_block_collapsed_raw(s, bi);
        egui__dv_set_block_collapsed_raw(s, bi, next_col);
        egui__dv_sync_scroll(ctx, idx, s, false);
        egui_invalidate_node(ctx, idx);
        if (s->on_toggle_block) {
            s->on_toggle_block(idx, bi, next_col, ctx->user_data);
        }
    } else if (part == DV_HIT_TEXT && ctx->click_count < 2u && is_link &&
               s->blocks && bi < s->count && s->on_link_click) {
        const char *txt = s->blocks[bi].text;
        uint32_t tlen = dv_slice_len(txt, s->blocks[bi].text_len);
        if (txt && li.url_off <= tlen && li.url_len <= tlen - li.url_off &&
            li.lbl_off <= tlen && li.lbl_len <= tlen - li.lbl_off) {
            s->on_link_click(idx, bi, txt + li.url_off, li.url_len,
                             txt + li.lbl_off, li.lbl_len, ctx->user_data);
        }
    }
}

/** Handle Ctrl+A select-all, Escape selection clear, and Up/Down/Page/Home/End scrolling. */
bool egui__docview_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s) return false;
    if (key == EGUI_KEY_SELECT_ALL) {
        if ((s->flags & EGUI_DOCVIEW_SELECTABLE) == 0u || !s->blocks || s->count == 0u) {
            return false;
        }
        uint32_t last = s->count - 1u;
        s->sel_anchor_block = 0u;
        s->sel_anchor_off = 0u;
        s->sel_caret_block = last;
        s->sel_caret_off = dv_slice_len(s->blocks[last].text, s->blocks[last].text_len);
        egui_invalidate_node(ctx, idx);
        return true;
    }
    if (key == EGUI_KEY_ESCAPE) {
        if (!egui__dv_has_nonempty_sel(s, (uint32_t *)0, (uint32_t *)0,
                                       (uint32_t *)0, (uint32_t *)0)) {
            return false;
        }
        egui_docview_clear_selection(ctx, idx);
        return true;
    }
    GuiRect body = { 0, 0, -1, -1 };
    int32_t total_h = 0;
    int32_t max_s = egui__dv_max_scroll(ctx, idx, s, &body, &total_h);
    (void)total_h;
    int32_t view_h = (body.y2 >= body.y1) ? ((int32_t)body.y2 - body.y1 + 1) : 120;
    int32_t step = EGUI_DESKTOP ? 40 : 28;
    int32_t page = (view_h > 32) ? (view_h - 24) : view_h;
    if (key == EGUI_KEY_UP) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y - step);
        return true;
    }
    if (key == EGUI_KEY_DOWN) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y + step);
        return true;
    }
    if (key == EGUI_KEY_PAGE_UP) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y - page);
        return true;
    }
    if (key == EGUI_KEY_PAGE_DOWN) {
        egui_docview_set_scroll(ctx, idx, s->scroll_y + page);
        return true;
    }
    if (key == EGUI_KEY_HOME) {
        egui_docview_set_scroll(ctx, idx, 0);
        return true;
    }
    if (key == EGUI_KEY_END) {
        egui_docview_set_scroll(ctx, idx, max_s);
        return true;
    }
    return false;
}

/** Read normalized non-empty selection range `(start_block, start_off, end_block, end_off)`. */
bool egui_docview_get_selection(const GuiCtx *ctx, GuiIdx idx, uint32_t *out_start_block,
                                uint32_t *out_start_off, uint32_t *out_end_block,
                                uint32_t *out_end_off)
{
    const GuiDocViewSlot *s = egui__dv_find_slot_c(ctx, idx);
    return egui__dv_has_nonempty_sel(s, out_start_block, out_start_off, out_end_block, out_end_off);
}

/** Programmatically set selection bounds across docview blocks/byte offsets and repaint. */
void egui_docview_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start_block, uint32_t start_off,
                                uint32_t end_block, uint32_t end_off)
{
    GuiDocViewSlot *s = egui__dv_ensure_slot(ctx, idx);
    if (!s || !s->blocks || s->count == 0u) return;
    if (start_block >= s->count) start_block = s->count - 1u;
    if (end_block >= s->count) end_block = s->count - 1u;
    uint32_t sl = dv_slice_len(s->blocks[start_block].text, s->blocks[start_block].text_len);
    uint32_t el = dv_slice_len(s->blocks[end_block].text, s->blocks[end_block].text_len);
    if (start_off > sl) start_off = sl;
    if (end_off > el) end_off = el;
    s->sel_anchor_block = start_block;
    s->sel_anchor_off = start_off;
    s->sel_caret_block = end_block;
    s->sel_caret_off = end_off;
    s->dragging_sel = false;
    egui_invalidate_node(ctx, idx);
}

/** Collapse and clear any active text selection in docview `idx`. */
void egui_docview_clear_selection(GuiCtx *ctx, GuiIdx idx)
{
    GuiDocViewSlot *s = egui__dv_find_slot(ctx, idx);
    if (!s) return;
    s->sel_anchor_block = 0u;
    s->sel_anchor_off = 0u;
    s->sel_caret_block = 0u;
    s->sel_caret_off = 0u;
    s->dragging_sel = false;
    egui_invalidate_node(ctx, idx);
}

/** Streaming run emitter used by `egui_docview_copy_selection` to strip Markdown syntax. */
typedef struct {
    const char *text;
    uint32_t sel_a;
    uint32_t sel_b;
    char *out;
    uint32_t written;
    uint32_t avail;
    bool full;
} DvCopyEmitCtx;

/** Copy intersected UTF-8 bytes of one plain inline run into caller copy buffer cleanly. */
static void dv_copy_emit_run(const DvInlineRun *run, void *user)
{
    DvCopyEmitCtx *c = (DvCopyEmitCtx *)user;
    if (!run || c->full || run->len == 0u) return;
    uint32_t r_end = run->off + run->len;
    if (r_end <= c->sel_a || run->off >= c->sel_b) return;
    uint32_t a = (c->sel_a > run->off) ? c->sel_a : run->off;
    uint32_t z = (c->sel_b < r_end) ? c->sel_b : r_end;
    uint32_t pos = a;
    while (pos < z && c->written < c->avail) {
        uint8_t clen = dv_utf8_char_len((uint8_t)c->text[pos]);
        if (pos + clen > z) clen = (uint8_t)(z - pos);
        if (c->written + clen > c->avail) {
            c->full = true;
            break;
        }
        for (uint8_t k = 0u; k < clen; k++) c->out[c->written++] = c->text[pos + k];
        pos += clen;
    }
    if (pos < z) c->full = true;
}

/**
 * Copy currently selected docview content into `out[0..cap)` as clean plain UTF-8 text
 * (stripping inline Markdown markup and ANSI SGR escape sequences while preserving code-point
 * boundaries). Returns byte length excluding trailing NUL.
 */
uint32_t egui_docview_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out, uint32_t cap)
{
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (cap <= 1u) return 0u;

    const GuiDocViewSlot *s = egui__dv_find_slot_c(ctx, idx);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    if (!egui__dv_has_nonempty_sel(s, &sb, &so, &eb, &eo)) return 0u;

    uint32_t written = 0u;
    uint32_t avail = cap - 1u;
    bool first_emitted = false;

    for (uint32_t bi = sb; bi <= eb && written < avail; bi++) {
        const GuiDocBlock *b = &s->blocks[bi];
        if (b->kind == EGUI_DOC_DIVIDER) continue;
        if (b->kind == EGUI_DOC_TOOL_CALL && egui__dv_block_collapsed_raw(s, bi)) continue;
        uint32_t tlen = dv_slice_len(b->text, b->text_len);
        uint32_t a = (bi == sb) ? so : 0u;
        uint32_t z = (bi == eb) ? eo : tlen;
        if (a > tlen) a = tlen;
        if (z > tlen) z = tlen;
        if (z <= a && b->kind == EGUI_DOC_TOOL_CALL && tlen == 0u) continue;

        if (first_emitted) {
            out[written++] = '\n';
        }
        first_emitted = true;

        if (egui__dv_use_inline_md(s, b) && egui__dv_has_md_special(b->text, tlen)) {
            DvCopyEmitCtx cc;
            cc.text = b->text;
            cc.sel_a = a;
            cc.sel_b = z;
            cc.out = out;
            cc.written = written;
            cc.avail = avail;
            cc.full = false;
            egui__dv_md_scan_range(b->text, 0u, tlen, 0u, (const DvLinkInfo *)0, 0u,
                                   dv_copy_emit_run, &cc);
            written = cc.written;
            if (cc.full) break;
        } else if ((b->kind == EGUI_DOC_TOOL_CALL || (b->flags & EGUI_DOC_ANSI) != 0u) &&
                   ((b->flags & EGUI_DOC_ANSI) != 0u ||
                    (b->text && tlen > 0u && memchr(b->text, '\x1b', tlen) != NULL))) {
            bool trunc = false;
            written += egui__dv_ansi_copy_clean(b->text, a, z, out + written,
                                               avail - written, &trunc);
            if (trunc) break;
        } else if (b->text) {
            uint32_t pos = a;
            while (pos < z && written < avail) {
                uint8_t clen = dv_utf8_char_len((uint8_t)b->text[pos]);
                if (pos + clen > z) clen = (uint8_t)(z - pos);
                if (written + clen > avail) break;
                for (uint8_t k = 0u; k < clen; k++) out[written++] = b->text[pos + k];
                pos += clen;
            }
            if (pos < z) break;
        }
    }

    out[written] = '\0';
    return written;
}

#else
typedef int egui_disabled_tu_docview_input_t;
#endif /* EGUI_USE_DOCVIEW */
