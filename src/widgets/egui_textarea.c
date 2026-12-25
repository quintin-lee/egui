/*
 * egui_textarea.c - multi-line scrollable UTF-8 text editor (TAG_TEXTAREA).
 *
 * Equivalent of egui::TextEdit::multiline: an editable UTF-8 buffer with
 * caret, selection and scroll; word wrap (optional NOWRAP flag) with soft
 * break tracking; mouse hit test (click / drag) and keyboard editing
 * (arrows, HOME/END, BACKSPACE, DELETE, ENTER, CTRL+C/V/X/A, CTRL+Z undo);
 * placeholder text, read-only / password modes; IME composition on
 * desktop platforms.
 *
 * Layout: one pixel buffer (TaLine) per visual line. The wrap algorithm
 * splits text into "soft lines" at space boundaries when a line would
 * exceed the wrap width; "\n" always forces a hard break.
 */
#include "core/egui_internal.h"

#if EGUI_USE_TEXTAREA

EGUI_STATIC_ASSERT(EGUI_TEXTAREA_UNDO_MAX <= (EGUI_DESKTOP ? 64u : 8u), "textarea undo op ring "
                                                                        "exceeds budget");
EGUI_STATIC_ASSERT(EGUI_TEXTAREA_UNDO_BYTES <= (EGUI_DESKTOP ? 2048u : 256u), "textarea undo byte "
                                                                              "ring exceeds "
                                                                              "budget");

/*
 * One visual line of a textarea.
 *
 * A visual line is either a hard line (text between two '\n') or a
 * soft-wrapped fragment produced by the wrap algorithm. start/end are
 * byte offsets into the slot's buffer: [start, end) holds the visible
 * text of this line.
 *
 * next_start is the byte offset where the following visual line begins;
 * it equals end + 1 when the line ended on a hard break ('\n') and
 * equals end when the wrap is soft.
 *
 * hard_break reports whether this line terminates in a '\n' character.
 * A hard-break line claims the caret only at its own end when
 * caret == end (no trailing position after the newline belongs to it);
 * a soft line claims the caret when caret == end as well, so the caret
 * can rest on a soft boundary.
 */
typedef struct {
    uint16_t start;
    uint16_t end;
    uint16_t next_start;
    bool hard_break;
} TaLine;

EGUI_DECLARE_SLOT_FIND(ta_slot, GuiTextAreaSlot, textareas, TAG_TEXTAREA, EGUI_MAX_TEXTAREAS)

/*
 * Plain byte copy of n bytes from src to dst. No overlap handling; use
 * ta_bytes_move() when source and destination may overlap.
 */
static void ta_bytes_copy(char *dst, const char *src, uint16_t n)
{
    for (uint16_t i = 0u; i < n; i++)
        dst[i] = src[i];
}

/*
 * Copy n bytes from src to dst, handling overlapping source correctly
 * (forward when dst < src, backward when dst > src).
 *
 * Used for in-place deletion shifts within the slot buffer.
 */
static void ta_bytes_move(char *dst, const char *src, uint16_t n)
{
    if (dst == src || n == 0u) return;
    if (dst < src) {
        for (uint16_t i = 0u; i < n; i++)
            dst[i] = src[i];
    } else {
        for (uint16_t i = n; i > 0u; i--)
            dst[i - 1u] = src[i - 1u];
    }
}

/*
 * Length of a NUL-terminated string capped at max_len bytes.
 *
 * @return number of bytes in s before the terminator, at most max_len.
 */
static uint16_t ta_cstr_len_cap(const char *s, uint16_t max_len)
{
    if (!s) return 0u;
    uint16_t n = 0u;
    while (n < max_len && s[n])
        n++;
    return n;
}

/*
 * Effective line height for a font size, with a floor of 12 px so the
 * caret and glyphs always have a usable cell even at tiny font sizes.
 *
 * @return egui_font_line_height() result, or 12 when that is smaller.
 */
static int16_t ta_eff_lh(const GuiCtx *ctx, uint8_t font_size)
{
    int16_t lh = egui_font_line_height(ctx, font_size);
    return (lh < 12) ? 12 : lh;
}

/*
 * Combine the resolved CSS font size with EGUI_FONT_MONO when the slot has
 * EGUI_TEXTAREA_MONO set.
 */
static uint8_t ta_eff_font(const GuiTextAreaSlot *ta, uint8_t font_size)
{
    return (ta && (ta->flags & EGUI_TEXTAREA_MONO) != 0u) ? (uint8_t)(font_size | EGUI_FONT_MONO)
                                                          : font_size;
}

/*
 * Compute the wrap width in pixels for the current body rect.
 *
 * @param ta    slot; when NOWRAP is set, or body is degenerate, returns -1.
 * @param body  body rect (inside border+padding).
 * @return inner width minus 8 px (4 px each side of text) when the body is
 *         wide enough, or the raw inner width when it is not; -1 disables
 *         wrapping.
 */
static int16_t ta_wrap_width(const GuiTextAreaSlot *ta, GuiRect body)
{
    if (!ta || (ta->flags & EGUI_TEXTAREA_NOWRAP) != 0u) return -1;
    int16_t inner_w = (int16_t)(body.x2 - body.x1 + 1);
    return (inner_w > 16) ? (int16_t)(inner_w - 8) : inner_w;
}

/*
 * Measure the pixel width of the UTF-8 codepoint at byte offset pos in
 * buf[0..len), without requiring a NUL-terminated string. The bytes of
 * the codepoint are copied into an 8-byte scratch, terminated, and passed
 * to egui__cp_width().
 *
 * The next offset is clamped to at most 7 bytes past pos, so a malformed
 * byte sequence advances by 1 rather than by the reported length.
 *
 * @return pixel width of the codepoint; *out_next (if non-zero) is the
 *         byte offset of the next codepoint.
 */
static int16_t ta_cp_width_bounded(const GuiCtx *ctx, const char *buf, uint16_t len, uint16_t pos,
                                   uint8_t font_size, uint16_t *out_next)
{
    uint16_t nxt = egui__utf8_next(buf, len, pos);
    uint16_t clen = (uint16_t)(nxt - pos);
    if (clen > 7u) clen = 7u;
    char tmp[8];
    for (uint16_t i = 0u; i < clen; i++)
        tmp[i] = buf[pos + i];
    tmp[clen] = '\0';
    uint16_t dummy = 0u;
    int16_t w = egui__cp_width(ctx, tmp, &dummy, font_size);
    if (out_next) *out_next = nxt;
    return w;
}

/*
 * Advance to the next visual line starting at byte offset pos.
 *
 * The function walks the buffer from pos, accumulating codepoint widths,
 * until one of:
 *  - a '\n' is hit: a hard break, the line ends just before it.
 *  - a soft break at a space when the next word would exceed wrap_w.
 *  - end of buffer.
 *
 * Soft wraps prefer to break at the last space seen (break_end) so that
 * the word does not get split across lines. If no break point was seen
 * and the line still overflows, the break falls back to the current
 * position (cur_w boundary).
 *
 * @param ctx      context (font metrics via egui__cp_width).
 * @param ta       slot (buf/len/flags source).
 * @param wrap_w   wrap width in px; <= 0 or NOWRAP disables soft wrapping.
 * @param font_size glyph size in px.
 * @param pos      byte offset to start the line from.
 * @param out      line info filled on success.
 * @param out_has_next  true when the returned line is not the last.
 * @return false when pos > ta->len; true otherwise.
 */
static bool ta_next_line(const GuiCtx *ctx, const GuiTextAreaSlot *ta, int16_t wrap_w,
                         uint8_t font_size, uint16_t pos, TaLine *out, bool *out_has_next)
{
    if (!ta || !ta->buf) {
        *out_has_next = false;
        return false;
    }
    if (pos > ta->len) {
        *out_has_next = false;
        return false;
    }
    if (pos == ta->len) {
        out->start = pos;
        out->end = pos;
        out->next_start = pos;
        out->hard_break = false;
        *out_has_next = false;
        return true;
    }

    uint16_t p = pos;
    int32_t cur_w = 0;
    uint16_t break_end = pos;
    bool has_break = false;
    bool nowrap = (ta->flags & EGUI_TEXTAREA_NOWRAP) != 0u || wrap_w <= 0;

    while (p < ta->len) {
        if (ta->buf[p] == '\n') {
            out->start = pos;
            out->end = p;
            out->next_start = (uint16_t)(p + 1u);
            out->hard_break = true;
            *out_has_next = true;
            return true;
        }
        uint16_t nxt = p;
        int16_t cp_w = ta_cp_width_bounded(ctx, ta->buf, ta->len, p, font_size, &nxt);
        if (!nowrap && p > pos && cur_w + (int32_t)cp_w > (int32_t)wrap_w) {
            if (has_break && break_end > pos) {
                out->start = pos;
                out->end = break_end;
                out->next_start = break_end;
                out->hard_break = false;
                *out_has_next = true;
                return true;
            }
            out->start = pos;
            out->end = p;
            out->next_start = p;
            out->hard_break = false;
            *out_has_next = true;
            return true;
        }
        cur_w += (int32_t)cp_w;
        if (ta->buf[p] == ' ') {
            break_end = nxt;
            has_break = true;
        }
        p = nxt;
    }

    out->start = pos;
    out->end = ta->len;
    out->next_start = ta->len;
    out->hard_break = false;
    *out_has_next = false;
    return true;
}

/*
 * Decide whether caret byte offset belongs to visual line ln.
 *
 * A caret inside [start, end) is on the line. A caret at end is on the
 * line only when the line is a hard break (the newline itself belongs to
 * the next line) or when it is the final line of the buffer.
 */
static bool ta_caret_belongs_to_line(const TaLine *ln, uint16_t len, uint16_t caret)
{
    if (caret >= ln->start && caret < ln->end) return true;
    if (caret == ln->end && (ln->hard_break || ln->end == len)) return true;
    return false;
}

/*
 * Walk every visual line of the buffer and report the total line count
 * and the index of the line containing the caret.
 *
 * The caret line is found by the first line for which
 * ta_caret_belongs_to_line() returns true. When the buffer is empty, the
 * total is clamped to 1 and the caret line is 0.
 *
 * @param out_total_lines  number of visual lines (>= 1).
 * @param out_caret_line   index of the caret's line (clamped to the total).
 * @param out_caret_ln     filled with the caret's line info, when non-zero.
 */
static void ta_measure_lines(const GuiCtx *ctx, const GuiTextAreaSlot *ta, GuiRect body,
                             uint8_t font_size, int32_t *out_total_lines, int32_t *out_caret_line,
                             TaLine *out_caret_ln)
{
    int16_t wrap_w = ta_wrap_width(ta, body);
    uint16_t pos = 0u;
    bool more = true;
    int32_t total = 0;
    int32_t caret_line = 0;
    bool found_caret = false;
    TaLine last_ln = {0u, 0u, 0u, false};

    while (more) {
        TaLine ln;
        if (!ta_next_line(ctx, ta, wrap_w, font_size, pos, &ln, &more)) break;
        if (!found_caret && ta_caret_belongs_to_line(&ln, ta->len, ta->caret)) {
            caret_line = total;
            if (out_caret_ln) *out_caret_ln = ln;
            found_caret = true;
        }
        last_ln = ln;
        total++;
        pos = ln.next_start;
    }
    if (total == 0) total = 1;
    if (!found_caret) {
        caret_line = total - 1;
        if (out_caret_ln) *out_caret_ln = last_ln;
    }
    if (out_total_lines) *out_total_lines = total;
    if (out_caret_line) *out_caret_line = caret_line;
}

/*
 * Return the visual line at index want_idx (0-based).
 *
 * When want_idx exceeds the last line, the last line is returned instead
 * and true is still reported, so callers can safely clamp to the last
 * line.
 *
 * @return true when at least one line exists (out_ln filled with the last
 *         line when want_idx was out of range), false when the buffer has
 *         no lines at all.
 */
static bool ta_get_line_at(const GuiCtx *ctx, const GuiTextAreaSlot *ta, GuiRect body,
                           uint8_t font_size, int32_t want_idx, TaLine *out_ln)
{
    int16_t wrap_w = ta_wrap_width(ta, body);
    uint16_t pos = 0u;
    bool more = true;
    int32_t idx = 0;
    TaLine last_ln = {0u, 0u, 0u, false};
    bool have_any = false;

    while (more) {
        TaLine ln;
        if (!ta_next_line(ctx, ta, wrap_w, font_size, pos, &ln, &more)) break;
        have_any = true;
        last_ln = ln;
        if (idx == want_idx) {
            if (out_ln) *out_ln = ln;
            return true;
        }
        idx++;
        pos = ln.next_start;
    }
    if (have_any && out_ln) *out_ln = last_ln;
    return have_any;
}

/*
 * 2-D hit test: find the caret byte offset under screen point (x, y).
 *
 * The y coordinate is mapped to a line index (with scroll offset), then
 * the x coordinate is mapped to a byte offset within that line via
 * egui__hit_byte(). The result is clamped to the last valid codepoint
 * boundary on soft-broken lines, so the caret never lands inside a
 * multi-byte sequence.
 *
 * @return byte offset in the buffer, or the current caret when the
 *         viewport cannot be computed.
 */
static uint16_t ta_hit_2d(const GuiCtx *ctx, GuiIdx idx, const GuiTextAreaSlot *ta, int16_t x,
                          int16_t y)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!ta || !ta->buf || !egui_textarea_viewport(ctx, idx, &body, &max_s)) {
        return ta ? ta->caret : 0u;
    }
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    uint8_t fs = ta_eff_font(ta, st.font_size);
    int16_t lh = ta_eff_lh(ctx, fs);
    int16_t step = (int16_t)(lh + 2);

    int32_t total_lines = 0;
    ta_measure_lines(ctx, ta, body, fs, &total_lines, (int32_t *)0, (TaLine *)0);
    int32_t rel_y = ((int32_t)y - body.y1) + ta->scroll_y;
    int32_t line_idx = (rel_y < 0) ? 0 : (rel_y / step);
    if (line_idx >= total_lines) line_idx = total_lines - 1;

    TaLine ln;
    if (!ta_get_line_at(ctx, ta, body, fs, line_idx, &ln)) return 0u;

    int16_t sx_off = 0;
    if ((ta->flags & EGUI_TEXTAREA_NOWRAP) != 0u) sx_off = ta->scroll_x;
    int32_t local_x32 = (int32_t)x - body.x1 + sx_off;
    if (local_x32 < 0) local_x32 = 0;
    if (local_x32 > 32767) local_x32 = 32767;
    int16_t local_x = (int16_t)local_x32;
    uint16_t ln_len = (uint16_t)(ln.end - ln.start);
    uint16_t max_off = ln_len;
    // For soft-broken lines, the byte at ln.end may be the start of the
    // next codepoint. Walk back to the previous codepoint boundary so the
    // caret can only sit on a complete codepoint.
    if (!ln.hard_break && ln.end < ta->len && ln_len > 0u) {
        uint16_t prev_abs = egui__utf8_prev(ta->buf, ln.end);
        if (prev_abs >= ln.start) max_off = (uint16_t)(prev_abs - ln.start);
    }
    uint16_t off = egui__hit_byte(ctx, ta->buf + ln.start, ln_len, local_x, fs);
    if (off > max_off) off = max_off;
    return (uint16_t)(ln.start + off);
}

static int16_t ta_max_scroll_x(const GuiCtx *ctx, const GuiTextAreaSlot *ta, GuiRect body,
                               uint8_t fs, int32_t max_sy)
{
    if (!ta || !ta->buf || (ta->flags & EGUI_TEXTAREA_NOWRAP) == 0u) return 0;
    int32_t body_w = (max_sy > 0 ? (int32_t)(body.x2 - 8) : (int32_t)body.x2) - body.x1 + 1;
    if (body_w <= 8) return 0;
    int32_t max_w = 0;
    uint16_t pos = 0u;
    bool more = true;
    while (more) {
        TaLine ln;
        if (!ta_next_line(ctx, ta, 0, fs, pos, &ln, &more)) break;
        uint16_t ln_len = (uint16_t)(ln.end - ln.start);
        int16_t lw = egui__caret_x(ctx, ta->buf + ln.start, ln_len, fs);
        if (lw > max_w) max_w = lw;
        pos = ln.next_start;
    }
    int32_t max_sx = (max_w + 8 > body_w) ? (max_w + 8 - body_w) : 0;
    if (max_sx > 32767) max_sx = 32767;
    return (int16_t)max_sx;
}

/*
 * Scroll the viewport so the caret's line (and horizontal position in NOWRAP)
 * is visible.
 */
static void ta_sync_scroll(const GuiCtx *ctx, GuiIdx idx, GuiTextAreaSlot *ta)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!ta || !ta->buf || !egui_textarea_viewport(ctx, idx, &body, &max_s)) return;
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    uint8_t fs = ta_eff_font(ta, st.font_size);
    int16_t lh = ta_eff_lh(ctx, fs);
    int16_t step = (int16_t)(lh + 2);
    int32_t body_h = (int32_t)body.y2 - body.y1 + 1;

    int32_t total_lines = 0, caret_line = 0;
    TaLine cln = {0u, 0u, 0u, false};
    ta_measure_lines(ctx, ta, body, fs, &total_lines, &caret_line, &cln);
    (void)total_lines;

    int32_t top = caret_line * step;
    int32_t bot = top + lh;
    if (top < ta->scroll_y)
        ta->scroll_y = top;
    else if (bot > ta->scroll_y + body_h)
        ta->scroll_y = bot - body_h;

    if (ta->scroll_y < 0) ta->scroll_y = 0;
    if (ta->scroll_y > max_s) ta->scroll_y = max_s;

    if ((ta->flags & EGUI_TEXTAREA_NOWRAP) != 0u) {
        int32_t body_w = (max_s > 0 ? (int32_t)(body.x2 - 8) : (int32_t)body.x2) - body.x1 + 1;
        uint16_t rel = (ta->caret >= cln.start) ? (uint16_t)(ta->caret - cln.start) : 0u;
        int16_t cx = egui__caret_x(ctx, ta->buf + cln.start, rel, fs);
        if (body_w > 8) {
            if (cx - ta->scroll_x < 0) ta->scroll_x = cx;
            if (cx - ta->scroll_x > body_w - 6) ta->scroll_x = (int16_t)(cx - (body_w - 6));
        }
        int16_t max_sx = ta_max_scroll_x(ctx, ta, body, fs, max_s);
        if (ta->scroll_x < 0) ta->scroll_x = 0;
        if (ta->scroll_x > max_sx) ta->scroll_x = max_sx;
    } else {
        ta->scroll_x = 0;
    }
}

static void ta_maybe_relayout(GuiCtx *ctx, const GuiTextAreaSlot *ta)
{
    if (ctx && ta && (ta->flags & EGUI_TEXTAREA_AUTO_GROW) != 0u) {
        egui_request_relayout(ctx);
    }
}

/*
 * Delete the bytes in [a, b) from the slot buffer and shift the tail left.
 *
 * @param a  start of the range (inclusive); must be <= b.
 * @param b  end of the range (exclusive); must be <= ta->len.
 *
 * The caret and selection anchor are reset to a.
 */
static void ta_delete_range(GuiTextAreaSlot *ta, uint16_t a, uint16_t b)
{
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    if (a >= b || b > ta->len) return;
    uint16_t del = (uint16_t)(b - a);
    uint16_t tail = (uint16_t)(ta->len - b);
    ta_bytes_move(ta->buf + a, ta->buf + b, (uint16_t)(tail + 1u));
    ta->len = (uint16_t)(ta->len - del);
    ta->caret = a;
    ta->sel_anchor = a;
}

/*
 * Move the caret by delta_lines visual lines, preserving the horizontal
 * preference (preferred_x) when set, otherwise computing it from the
 * current caret position.
 *
 * The target line is clamped to [0, total_lines - 1]. The caret within
 * the target line is chosen by the closest codepoint boundary to
 * preferred_x, never crossing a multi-byte sequence (the last codepoint
 * boundary before preferred_x is used when preferred_x falls inside a
 * codepoint).
 */
static void ta_move_vert(GuiCtx *ctx, GuiIdx idx, GuiTextAreaSlot *ta, int32_t delta_lines,
                         bool keep_sel)
{
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_textarea_viewport(ctx, idx, &body, &max_s)) return;
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    uint8_t fs = ta_eff_font(ta, st.font_size);

    int32_t total_lines = 0, caret_line = 0;
    TaLine cur_ln = {0u, 0u, 0u, false};
    ta_measure_lines(ctx, ta, body, fs, &total_lines, &caret_line, &cur_ln);

    if (ta->preferred_x < 0) {
        uint16_t rel = (ta->caret >= cur_ln.start) ? (uint16_t)(ta->caret - cur_ln.start) : 0u;
        ta->preferred_x = egui__caret_x(ctx, ta->buf + cur_ln.start, rel, fs);
    }

    int32_t target_line = caret_line + delta_lines;
    if (target_line < 0) target_line = 0;
    if (target_line >= total_lines) target_line = total_lines - 1;

    TaLine dst_ln;
    if (!ta_get_line_at(ctx, ta, body, fs, target_line, &dst_ln)) return;
    uint16_t ln_len = (uint16_t)(dst_ln.end - dst_ln.start);
    uint16_t max_off = ln_len;
    if (!dst_ln.hard_break && dst_ln.end < ta->len && ln_len > 0u) {
        uint16_t prev_abs = egui__utf8_prev(ta->buf, dst_ln.end);
        if (prev_abs >= dst_ln.start) max_off = (uint16_t)(prev_abs - dst_ln.start);
    }
    uint16_t off = egui__hit_byte(ctx, ta->buf + dst_ln.start, ln_len, ta->preferred_x, fs);
    if (off > max_off) off = max_off;
    ta->caret = (uint16_t)(dst_ln.start + off);
    if (!keep_sel) ta->sel_anchor = ta->caret;
}

/* ----- Undo / Redo ring history (zero-malloc) ----- */

/*
 * Reset the slot's undo/redo history to empty.
 */
static void ta_history_clear(GuiTextAreaSlot *ta)
{
    if (!ta) return;
    ta->undo_count = 0u;
    ta->undo_cursor = 0u;
    ta->undo_bytes_used = 0u;
}

/*
 * Evict the oldest undo record (index 0) and compact undo_buf and undo_ops.
 */
static void ta_history_drop_oldest(GuiTextAreaSlot *ta)
{
    if (!ta || ta->undo_count == 0u) return;
    uint16_t drop_bytes = (uint16_t)(ta->undo_ops[0].old_len + ta->undo_ops[0].new_len);
    if (drop_bytes > ta->undo_bytes_used) drop_bytes = ta->undo_bytes_used;
    uint16_t remain = (uint16_t)(ta->undo_bytes_used - drop_bytes);
    ta_bytes_move(ta->undo_buf, ta->undo_buf + drop_bytes, remain);
    ta->undo_bytes_used = remain;
    for (uint16_t i = 1u; i < ta->undo_count; i++) {
        GuiTextAreaUndoOp op = ta->undo_ops[i];
        op.data_off = (op.data_off >= drop_bytes) ? (uint16_t)(op.data_off - drop_bytes) : 0u;
        ta->undo_ops[i - 1u] = op;
    }
    ta->undo_count = (uint16_t)(ta->undo_count - 1u);
    if (ta->undo_cursor > 0u) ta->undo_cursor = (uint16_t)(ta->undo_cursor - 1u);
}

/*
 * Begin recording an edit that replaces buf[pos .. pos + old_len) with new_len
 * bytes. Truncates any pending redo branch, evicts old records as needed to fit
 * the fixed pools, snapshots the old bytes before mutation, and returns the slot
 * record (or NULL when the edit exceeds EGUI_TEXTAREA_UNDO_BYTES).
 */
static GuiTextAreaUndoOp *ta_history_begin(GuiTextAreaSlot *ta, uint16_t pos, uint16_t old_len,
                                           uint16_t new_len, uint16_t caret_before,
                                           uint16_t anchor_before, uint16_t caret_after)
{
    if (!ta || !ta->buf) return (GuiTextAreaUndoOp *)0;
    uint32_t need = (uint32_t)old_len + (uint32_t)new_len;
    if (need > (uint32_t)EGUI_TEXTAREA_UNDO_BYTES || EGUI_TEXTAREA_UNDO_MAX == 0) {
        ta_history_clear(ta);
        return (GuiTextAreaUndoOp *)0;
    }
    if (ta->undo_cursor < ta->undo_count) {
        if (ta->undo_cursor == 0u) {
            ta->undo_bytes_used = 0u;
        } else {
            const GuiTextAreaUndoOp *last = &ta->undo_ops[ta->undo_cursor - 1u];
            ta->undo_bytes_used = (uint16_t)(last->data_off + last->old_len + last->new_len);
        }
        ta->undo_count = ta->undo_cursor;
    }
    while (ta->undo_count >= (uint16_t)EGUI_TEXTAREA_UNDO_MAX ||
           (uint32_t)ta->undo_bytes_used + need > (uint32_t)EGUI_TEXTAREA_UNDO_BYTES) {
        if (ta->undo_count == 0u) break;
        ta_history_drop_oldest(ta);
    }
    if (ta->undo_count >= (uint16_t)EGUI_TEXTAREA_UNDO_MAX ||
        (uint32_t)ta->undo_bytes_used + need > (uint32_t)EGUI_TEXTAREA_UNDO_BYTES) {
        return (GuiTextAreaUndoOp *)0;
    }
    GuiTextAreaUndoOp *op = &ta->undo_ops[ta->undo_count];
    op->pos = pos;
    op->old_len = old_len;
    op->new_len = new_len;
    op->data_off = ta->undo_bytes_used;
    op->caret_before = caret_before;
    op->anchor_before = anchor_before;
    op->caret_after = caret_after;
    if (old_len > 0u) {
        ta_bytes_copy(ta->undo_buf + op->data_off, ta->buf + pos, old_len);
    }
    ta->undo_bytes_used = (uint16_t)(ta->undo_bytes_used + (uint16_t)need);
    ta->undo_count = (uint16_t)(ta->undo_count + 1u);
    ta->undo_cursor = ta->undo_count;
    return op;
}

/*
 * Snapshot the inserted bytes (after mutation) into an undo record started by
 * ta_history_begin().
 */
static void ta_history_store_new(GuiTextAreaSlot *ta, const GuiTextAreaUndoOp *op)
{
    if (!ta || !ta->buf || !op || op->new_len == 0u) return;
    ta_bytes_copy(ta->undo_buf + op->data_off + op->old_len, ta->buf + op->pos, op->new_len);
}

/*
 * Apply one undo or redo step to ta->buf and notify listeners.
 */
static bool ta_apply_history(GuiCtx *ctx, GuiIdx idx, GuiTextAreaSlot *ta, bool is_redo)
{
    if (!ta || !ta->buf || ta->cap == 0u || (ta->flags & EGUI_TEXTAREA_READONLY) != 0u) {
        return false;
    }
    const GuiTextAreaUndoOp *op;
    uint16_t from_len, to_len, src_off, next_caret, next_anchor, next_cursor;
    if (is_redo) {
        if (ta->undo_cursor >= ta->undo_count) return false;
        op = &ta->undo_ops[ta->undo_cursor];
        from_len = op->old_len;
        to_len = op->new_len;
        src_off = (uint16_t)(op->data_off + op->old_len);
        next_caret = op->caret_after;
        next_anchor = op->caret_after;
        next_cursor = (uint16_t)(ta->undo_cursor + 1u);
    } else {
        if (ta->undo_cursor == 0u) return false;
        op = &ta->undo_ops[ta->undo_cursor - 1u];
        from_len = op->new_len;
        to_len = op->old_len;
        src_off = op->data_off;
        next_caret = op->caret_before;
        next_anchor = op->anchor_before;
        next_cursor = (uint16_t)(ta->undo_cursor - 1u);
    }

    if (op->pos > ta->len || (uint32_t)op->pos + from_len > ta->len ||
        (uint32_t)op->data_off + op->old_len + op->new_len > ta->undo_bytes_used) {
        ta_history_clear(ta);
        return false;
    }
    uint32_t result_len = (uint32_t)ta->len - from_len + to_len;
    if (result_len >= ta->cap) {
        ta_history_clear(ta);
        return false;
    }

    uint16_t tail = (uint16_t)(ta->len - (op->pos + from_len));
    ta_bytes_move(ta->buf + op->pos + to_len, ta->buf + op->pos + from_len, (uint16_t)(tail + 1u));
    if (to_len > 0u) {
        ta_bytes_copy(ta->buf + op->pos, ta->undo_buf + src_off, to_len);
    }
    ta->len = (uint16_t)result_len;
    ta->buf[ta->len] = '\0';
    ta->caret = (next_caret <= ta->len) ? next_caret : (uint16_t)(op->pos + to_len);
    ta->sel_anchor = (next_anchor <= ta->len) ? next_anchor : ta->caret;
    ta->undo_cursor = next_cursor;
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    ta->preferred_x = -1;
    ta_maybe_relayout(ctx, ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
    if (ta->on_change) ta->on_change(idx, ta->buf, ctx->user_data);
    return true;
}

/* ----- Slot lifecycle ----- */

/*
 * Zero every slot in ctx->textareas[] to the unbound state. Called from
 * the top-level init; safe to re-call.
 */
void egui__textarea_init(GuiCtx *ctx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_TEXTAREAS; i++) {
        ctx->textareas[i].node = EGUI_NULL_IDX;
        ctx->textareas[i].buf = (char *)0;
        ctx->textareas[i].cap = 0u;
        ctx->textareas[i].len = 0u;
        ctx->textareas[i].caret = 0u;
        ctx->textareas[i].sel_anchor = 0u;
        ctx->textareas[i].scroll_y = 0;
        ctx->textareas[i].scroll_x = 0;
        ctx->textareas[i].preferred_x = -1;
        ctx->textareas[i].flags = 0u;
        ctx->textareas[i].min_rows = 0u;
        ctx->textareas[i].max_rows = 0u;
        ctx->textareas[i].placeholder = (const char *)0;
        ctx->textareas[i].on_change = (void (*)(GuiIdx, const char *, void *))0;
        ctx->textareas[i].on_submit = (void (*)(GuiIdx, const char *, void *))0;
        ta_history_clear(&ctx->textareas[i]);
    }
}

/*
 * Release the slot bound to node idx: clear every field back to the
 * unbound state. Other slots are left alone.
 */
void egui__textarea_free(GuiCtx *ctx, GuiIdx idx)
{
    if (!ctx) return;
    for (uint16_t i = 0u; i < EGUI_MAX_TEXTAREAS; i++) {
        if (ctx->textareas[i].node == idx) {
            ctx->textareas[i].node = EGUI_NULL_IDX;
            ctx->textareas[i].buf = (char *)0;
            ctx->textareas[i].cap = 0u;
            ctx->textareas[i].len = 0u;
            ctx->textareas[i].caret = 0u;
            ctx->textareas[i].sel_anchor = 0u;
            ctx->textareas[i].scroll_y = 0;
            ctx->textareas[i].scroll_x = 0;
            ctx->textareas[i].preferred_x = -1;
            ctx->textareas[i].flags = 0u;
            ctx->textareas[i].min_rows = 0u;
            ctx->textareas[i].max_rows = 0u;
            ctx->textareas[i].placeholder = (const char *)0;
            ctx->textareas[i].on_change = (void (*)(GuiIdx, const char *, void *))0;
            ctx->textareas[i].on_submit = (void (*)(GuiIdx, const char *, void *))0;
            ta_history_clear(&ctx->textareas[i]);
        }
    }
}

/*
 * Report the body rect, max scroll offset, total content height, and
 * current scroll offset. Used by the generic scrollbar layer.
 *
 * @return true when the viewport can be computed and there is something
 *         to scroll (max_scroll > 0); false otherwise.
 */
bool egui__textarea_scrollbar_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                                   int32_t *out_max_scroll, int64_t *out_total_h,
                                   int32_t *out_scroll_y)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    if (!ta) return false;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_textarea_viewport(ctx, idx, &body, &max_s) || max_s <= 0) return false;
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    uint8_t fs = ta_eff_font(ta, st.font_size);
    int16_t step = (int16_t)(ta_eff_lh(ctx, fs) + 2);
    int32_t total_lines = 0;
    ta_measure_lines(ctx, ta, body, fs, &total_lines, (int32_t *)0, (TaLine *)0);
    if (out_body) *out_body = body;
    if (out_max_scroll) *out_max_scroll = max_s;
    if (out_total_h) *out_total_h = (int64_t)total_lines * (int64_t)step;
    if (out_scroll_y) *out_scroll_y = ta->scroll_y;
    return true;
}

/*
 * Place the caret at the clicked point. The selection is collapsed to the
 * new position and the horizontal preference is reset. On desktop, any
 * in-progress IME composition is cancelled.
 *
 * The viewport is scrolled so the new caret line is visible, and the node
 * is invalidated.
 */
void egui__textarea_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf) return;
    uint16_t pos = ta_hit_2d(ctx, idx, ta, x, y);
    if (ctx->click_count == 2u) {
        uint16_t wa = pos, wb = pos;
        egui__utf8_word_bounds(ta->buf, ta->len, pos, &wa, &wb);
        ta->sel_anchor = wa;
        ta->caret = wb;
    } else if (ctx->click_count == 3u) {
        uint16_t ls = pos;
        while (ls > 0u && ta->buf[ls - 1u] != '\n')
            ls--;
        uint16_t le = pos;
        while (le < ta->len && ta->buf[le] != '\n')
            le++;
        ta->sel_anchor = ls;
        ta->caret = le;
    } else {
        ta->caret = pos;
        ta->sel_anchor = pos;
    }
    ta->preferred_x = -1;
#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
}

/*
 * Move the caret (and the selection anchor) to the dragged-to point.
 * No-op when the hit position is unchanged; IME composition is
 * cancelled on any move.
 */
void egui__textarea_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf || ctx->click_count >= 2u) return;
    uint16_t pos = ta_hit_2d(ctx, idx, ta, x, y);
    if (ta->caret != pos) {
        ta->caret = pos;
        ta->preferred_x = -1;
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        ta_sync_scroll(ctx, idx, ta);
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Process a keyboard event on the textarea.
 *
 * Navigation keys (UP/DOWN/PAGE_UP/PAGE_DOWN/HOME/END/LEFT/RIGHT) move
 * the caret without modifying the buffer. Editing keys (ENTER/BACKSPACE/
 * DELETE) only work when the slot is not read-only; a pending selection
 * is always deleted first.
 *
 * On desktop, IME composition is reset before every key.
 *
 * After any change, the viewport is re-synced, the node invalidated, and
 * the on_change callback fires.
 */
void egui__textarea_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf) return;
    bool ro = (ta->flags & EGUI_TEXTAREA_READONLY) != 0u;
    bool shift = (ctx->key_mods & EGUI_MOD_SHIFT) != 0u;
    bool ctrl = (ctx->key_mods & EGUI_MOD_CTRL) != 0u;
    bool changed = false;

    switch (key) {
    case EGUI_KEY_UP:
    case EGUI_KEY_DOWN:
    case EGUI_KEY_PAGE_UP:
    case EGUI_KEY_PAGE_DOWN: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        int32_t d = (key == EGUI_KEY_UP) ? -1 : 1;
        if (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN) {
            GuiRect body;
            int32_t ms = 0;
            CssComputed st;
            egui_resolve_style(ctx, &ctx->nodes[idx], &st);
            uint8_t fs = ta_eff_font(ta, st.font_size);
            int16_t step = (int16_t)(ta_eff_lh(ctx, fs) + 2);
            int32_t page = 4;
            if (egui_textarea_viewport(ctx, idx, &body, &ms)) {
                page = ((int32_t)body.y2 - body.y1 + 1) / step;
                if (page < 1) page = 1;
            }
            d = (key == EGUI_KEY_PAGE_UP) ? -page : page;
        }
        ta_move_vert(ctx, idx, ta, d, shift);
        break;
    }
    case EGUI_KEY_HOME:
    case EGUI_KEY_END: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        GuiRect body;
        int32_t ms = 0;
        if (egui_textarea_viewport(ctx, idx, &body, &ms)) {
            CssComputed st;
            egui_resolve_style(ctx, &ctx->nodes[idx], &st);
            uint8_t fs = ta_eff_font(ta, st.font_size);
            int32_t total = 0, cl = 0;
            TaLine ln = {0u, 0u, 0u, false};
            ta_measure_lines(ctx, ta, body, fs, &total, &cl, &ln);
            (void)total;
            (void)cl;
            if (key == EGUI_KEY_HOME) {
                ta->caret = ln.start;
            } else if (ln.hard_break || ln.end == ta->len) {
                ta->caret = ln.end;
            } else {
                ta->caret = (ln.end > ln.start) ? egui__utf8_prev(ta->buf, ln.end) : ln.end;
            }
        } else {
            ta->caret = (key == EGUI_KEY_HOME) ? 0u : ta->len;
        }
        if (!shift) ta->sel_anchor = ta->caret;
        ta->preferred_x = -1;
        break;
    }
    case EGUI_KEY_LEFT:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ctrl) {
            ta->caret = egui__utf8_word_prev(ta->buf, ta->len, ta->caret);
            if (!shift) ta->sel_anchor = ta->caret;
        } else if (shift) {
            if (ta->caret > 0u) ta->caret = egui__utf8_prev(ta->buf, ta->caret);
        } else {
            if (ta->caret != ta->sel_anchor) {
                ta->caret = (ta->caret < ta->sel_anchor) ? ta->caret : ta->sel_anchor;
            } else if (ta->caret > 0u) {
                ta->caret = egui__utf8_prev(ta->buf, ta->caret);
            }
            ta->sel_anchor = ta->caret;
        }
        ta->preferred_x = -1;
        break;
    case EGUI_KEY_RIGHT:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ctrl) {
            ta->caret = egui__utf8_word_next(ta->buf, ta->len, ta->caret);
            if (!shift) ta->sel_anchor = ta->caret;
        } else if (shift) {
            if (ta->caret < ta->len) ta->caret = egui__utf8_next(ta->buf, ta->len, ta->caret);
        } else {
            if (ta->caret != ta->sel_anchor) {
                ta->caret = (ta->caret > ta->sel_anchor) ? ta->caret : ta->sel_anchor;
            } else if (ta->caret < ta->len) {
                ta->caret = egui__utf8_next(ta->buf, ta->len, ta->caret);
            }
            ta->sel_anchor = ta->caret;
        }
        ta->preferred_x = -1;
        break;
    case EGUI_KEY_SELECT_ALL:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        ta->sel_anchor = 0u;
        ta->caret = ta->len;
        ta->preferred_x = -1;
        break;
    case EGUI_KEY_ENTER: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        bool enter_submit = (ta->flags & EGUI_TEXTAREA_ENTER_SUBMIT) != 0u;
        if ((enter_submit && !shift) ||
            (ctrl && ta->on_submit != (void (*)(GuiIdx, const char *, void *))0)) {
            if (ta->on_submit) ta->on_submit(idx, ta->buf, ctx->user_data);
            return;
        }
        if (ro) return;
        uint16_t orig_caret = ta->caret;
        uint16_t orig_anchor = ta->sel_anchor;
        uint16_t del_a = (orig_caret < orig_anchor) ? orig_caret : orig_anchor;
        uint16_t del_b = (orig_caret > orig_anchor) ? orig_caret : orig_anchor;
        uint16_t old_len = (uint16_t)(del_b - del_a);
        uint16_t ins_len = ((uint32_t)(ta->len - old_len) + 1u < ta->cap) ? 1u : 0u;
        if (old_len > 0u || ins_len > 0u) {
            GuiTextAreaUndoOp *op = ta_history_begin(ta, del_a, old_len, ins_len, orig_caret,
                                                     orig_anchor, (uint16_t)(del_a + ins_len));
            if (old_len > 0u) ta_delete_range(ta, del_a, del_b);
            if (ins_len > 0u) {
                uint16_t tail = (uint16_t)(ta->len - ta->caret);
                ta_bytes_move(ta->buf + ta->caret + 1u, ta->buf + ta->caret, (uint16_t)(tail + 1u));
                ta->buf[ta->caret] = '\n';
                ta->len = (uint16_t)(ta->len + 1u);
                ta->caret = (uint16_t)(ta->caret + 1u);
                ta->sel_anchor = ta->caret;
            }
            ta_history_store_new(ta, op);
            changed = true;
        }
        ta->preferred_x = -1;
        break;
    }
    case EGUI_KEY_BACKSPACE: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ro) return;
        uint16_t orig_caret = ta->caret;
        uint16_t orig_anchor = ta->sel_anchor;
        uint16_t del_a = 0u, del_b = 0u;
        if (orig_caret != orig_anchor) {
            del_a = (orig_caret < orig_anchor) ? orig_caret : orig_anchor;
            del_b = (orig_caret > orig_anchor) ? orig_caret : orig_anchor;
        } else if (orig_caret > 0u) {
            del_a = ctrl ? egui__utf8_word_prev(ta->buf, ta->len, orig_caret)
                         : egui__utf8_prev(ta->buf, orig_caret);
            del_b = orig_caret;
        }
        if (del_a < del_b) {
            ta_history_begin(ta, del_a, (uint16_t)(del_b - del_a), 0u, orig_caret, orig_anchor,
                             del_a);
            ta_delete_range(ta, del_a, del_b);
            changed = true;
        }
        ta->preferred_x = -1;
        break;
    }
    case EGUI_KEY_DELETE: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ro) return;
        uint16_t orig_caret = ta->caret;
        uint16_t orig_anchor = ta->sel_anchor;
        uint16_t del_a = 0u, del_b = 0u;
        if (orig_caret != orig_anchor) {
            del_a = (orig_caret < orig_anchor) ? orig_caret : orig_anchor;
            del_b = (orig_caret > orig_anchor) ? orig_caret : orig_anchor;
        } else if (orig_caret < ta->len) {
            del_a = orig_caret;
            del_b = ctrl ? egui__utf8_word_next(ta->buf, ta->len, orig_caret)
                         : egui__utf8_next(ta->buf, ta->len, orig_caret);
        }
        if (del_a < del_b) {
            ta_history_begin(ta, del_a, (uint16_t)(del_b - del_a), 0u, orig_caret, orig_anchor,
                             del_a);
            ta_delete_range(ta, del_a, del_b);
            changed = true;
        }
        ta->preferred_x = -1;
        break;
    }
    case EGUI_KEY_UNDO:
        (void)egui_textarea_undo(ctx, idx);
        return;
    case EGUI_KEY_REDO:
        (void)egui_textarea_redo(ctx, idx);
        return;
    default:
        return;
    }

    if (changed) ta_maybe_relayout(ctx, ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
    if (changed && ta->on_change) ta->on_change(idx, ta->buf, ctx->user_data);
}

/*
 * Insert UTF-8 text at the caret position.
 *
 * A pending selection is deleted first. '\r' bytes are stripped so that
 * CRLF input from a desktop app becomes a single '\n'. The text is
 * validated codepoint-by-codepoint against the remaining capacity, so a
 * multi-byte sequence is never split across the buffer boundary.
 *
 * @param utf8  NUL-terminated UTF-8 string to insert; 0 or empty is a no-op.
 */
void egui__textarea_text(GuiCtx *ctx, GuiIdx idx, const char *utf8)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf || !utf8 || !utf8[0]) return;
    if (ta->flags & EGUI_TEXTAREA_READONLY) return;

#if EGUI_DESKTOP
    egui__ime_clear(ctx);
#endif
    uint16_t orig_caret = ta->caret;
    uint16_t orig_anchor = ta->sel_anchor;
    uint16_t del_a = (orig_caret < orig_anchor) ? orig_caret : orig_anchor;
    uint16_t del_b = (orig_caret > orig_anchor) ? orig_caret : orig_anchor;
    uint16_t old_len = (uint16_t)(del_b - del_a);
    uint16_t post_del_len = (uint16_t)(ta->len - old_len);

    // Capacity check: keep at least one byte for the NUL terminator.
    uint16_t avail = (ta->cap > 1u && post_del_len < (uint16_t)(ta->cap - 1u))
                         ? (uint16_t)(ta->cap - 1u - post_del_len)
                         : 0u;
    uint16_t raw_len = ta_cstr_len_cap(utf8, 0xFFFEu);

    /* strip '\r' while validating UTF-8 sequence boundaries against avail */
    // First pass: compute the total insert length, skipping '\r' bytes
    // and stopping when a codepoint would exceed the remaining space.
    uint16_t ins_len = 0u;
    uint16_t p = 0u;
    while (p < raw_len) {
        if (utf8[p] == '\r') {
            p++;
            continue;
        }
        uint16_t nxt = egui__utf8_next(utf8, raw_len, p);
        uint16_t clen = (uint16_t)(nxt - p);
        if ((uint32_t)ins_len + clen > avail) break;
        ins_len = (uint16_t)(ins_len + clen);
        p = nxt;
    }

    if (ins_len == 0u && old_len == 0u) return;

    GuiTextAreaUndoOp *op = ta_history_begin(ta, del_a, old_len, ins_len, orig_caret, orig_anchor,
                                             (uint16_t)(del_a + ins_len));
    if (old_len > 0u) ta_delete_range(ta, del_a, del_b);

    // Second pass: shift the tail right by ins_len bytes, then copy the
    // filtered text into the gap. The NUL terminator is preserved by
    // moving tail + 1 bytes.
    if (ins_len > 0u) {
        uint16_t tail = (uint16_t)(ta->len - ta->caret);
        ta_bytes_move(ta->buf + ta->caret + ins_len, ta->buf + ta->caret, (uint16_t)(tail + 1u));
        uint16_t wp = ta->caret;
        uint16_t rem = ins_len;
        p = 0u;
        while (p < raw_len && rem > 0u) {
            if (utf8[p] == '\r') {
                p++;
                continue;
            }
            uint16_t nxt = egui__utf8_next(utf8, raw_len, p);
            uint16_t clen = (uint16_t)(nxt - p);
            if (clen > rem) break;
            ta_bytes_copy(ta->buf + wp, utf8 + p, clen);
            wp = (uint16_t)(wp + clen);
            rem = (uint16_t)(rem - clen);
            p = nxt;
        }
        ta->len = (uint16_t)(ta->len + ins_len);
        ta->caret = (uint16_t)(ta->caret + ins_len);
        ta->sel_anchor = ta->caret;
    }

    ta_history_store_new(ta, op);
    ta->preferred_x = -1;
    ta_maybe_relayout(ctx, ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
    if (ta->on_change) ta->on_change(idx, ta->buf, ctx->user_data);
}

/*
 * Compute the screen rect of the current caret position (available on both MCU
 * and desktop for prompt autocomplete anchoring and IME candidate positioning).
 *
 * The rect is 2 px wide, one line height tall, anchored at the caret's
 * x coordinate on its line. Coordinates are clamped to the body viewport.
 *
 * @return true when the viewport and caret are available; false when
 *         out_rect is NULL, the slot is unbound, or the viewport cannot be computed.
 */
bool egui_textarea_caret_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect)
{
    if (!out_rect) return false;
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    GuiRect body;
    int32_t ms = 0;
    if (!ta || !ta->buf || !egui_textarea_viewport(ctx, idx, &body, &ms)) return false;
    CssComputed st;
    egui_resolve_style(ctx, &ctx->nodes[idx], &st);
    uint8_t fs = ta_eff_font(ta, st.font_size);
    int16_t lh = ta_eff_lh(ctx, fs);
    int16_t step = (int16_t)(lh + 2);
    int32_t total = 0, caret_line = 0;
    TaLine cln = {0u, 0u, 0u, false};
    ta_measure_lines(ctx, ta, body, fs, &total, &caret_line, &cln);
    (void)total;
    uint16_t rel = (ta->caret >= cln.start) ? (uint16_t)(ta->caret - cln.start) : 0u;
    int16_t cx = egui__caret_x(ctx, ta->buf + cln.start, rel, fs);
    int16_t sx_off = 0;
    if ((ta->flags & EGUI_TEXTAREA_NOWRAP) != 0u) sx_off = ta->scroll_x;
    int32_t x1_32 = (int32_t)body.x1 + (int32_t)cx - (int32_t)sx_off;
    if (x1_32 < body.x1) x1_32 = body.x1;
    if (x1_32 > body.x2) x1_32 = body.x2;
    int16_t x1 = (int16_t)x1_32;
    int32_t y1 = (int32_t)body.y1 + caret_line * step - ta->scroll_y;
    if (y1 < body.y1) y1 = body.y1;
    if (y1 > body.y2) y1 = body.y2;
    out_rect->x1 = x1;
    out_rect->y1 = (int16_t)y1;
    out_rect->x2 = egui__clamp_i16((int32_t)x1 + 2);
    out_rect->y2 = egui__clamp_i16((int32_t)out_rect->y1 + lh);
    return true;
}

#if EGUI_DESKTOP
bool egui__textarea_ime_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out)
{
    if (!egui_textarea_caret_rect(ctx, idx, out)) return false;
    if (ctx->ime_comp[0] != '\0') {
        const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
        CssComputed st;
        egui_resolve_style(ctx, &ctx->nodes[idx], &st);
        uint8_t fs = ta_eff_font(ta, st.font_size);
        int16_t iw = 0, ih = 0;
        egui_measure_text(ctx, ctx->ime_comp, fs, &iw, &ih);
        if (iw > 2) out->x2 = egui__clamp_i16((int32_t)out->x1 + iw);
    }
    return true;
}
#endif

/*
 * Paint one visual line by splitting it into at most 255-byte chunks.
 *
 * The chunk boundary is aligned to a UTF-8 codepoint start: when the
 * 255-byte cut falls in the middle of a multi-byte sequence, the chunk
 * is shortened to the last codepoint boundary before the cut. This
 * prevents egui__paint_str_at from seeing a truncated multi-byte
 * sequence.
 */
static void ta_paint_line_chunks(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip, const char *line_ptr,
                                 uint16_t line_len, int16_t x0, int16_t y0, uint8_t font_size,
                                 GuiColor color)
{
    char chunk[256];
    uint16_t off = 0u;
    int32_t pen_x32 = x0;
    while (off < line_len) {
        uint16_t take = (uint16_t)(line_len - off);
        if (take > 255u) {
            take = 255u;
            while (take > 0u && (((uint8_t)line_ptr[off + take] & 0xC0u) == 0x80u))
                take--;
            if (take == 0u) take = 1u;
        }
        for (uint16_t k = 0u; k < take; k++)
            chunk[k] = line_ptr[off + k];
        chunk[take] = '\0';
        int32_t cw = egui__caret_x(ctx, chunk, take, font_size);
        if (pen_x32 > clip->x2) break;
        if (pen_x32 + cw >= clip->x1) {
            int16_t pen_x = egui__clamp_i16(pen_x32);
            egui__paint_str_at(ctx, buf, stride, tile, clip, pen_x, y0, chunk, font_size, color);
        }
        pen_x32 += cw;
        off = (uint16_t)(off + take);
    }
}

/*
 * Paint the textarea: background, border, focus ring, placeholder,
 * selection highlight, text lines, caret, and scrollbar.
 *
 * The text walk uses the same TaLine iterator as measurement. For each
 * visible line the selection is drawn as a translucent fill (sel_c),
 * the text is painted in 255-byte chunks, and the caret is drawn as a
 * 2-px vertical bar on the line that owns it.
 *
 * The placeholder is painted only when the buffer is empty and a
 * non-empty placeholder string is set.
 */
void egui__textarea_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                          const CssComputed *st)
{
    bool focused =
        ((n->state & ST_FOCUSED) != 0u) && !(n->state & ST_DISABLED) && (ctx->focused_node == idx);
    GuiRect nb = {n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1)};
    GuiColor bg = st->has_bg ? st->bg_color : EGUI_COLOR_WHITE;
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0xCE79u);
    uint8_t bw = st->border_w ? st->border_w : 1u;
    egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, bg);
    egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, bw, edge);
    if (focused) {
        GuiColor fc = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, 2u, fc);
    }

    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    GuiRect body;
    int32_t max_s = 0;
    if (!ta || !ta->buf || !egui_textarea_viewport(ctx, idx, &body, &max_s)) return;

    // When a scrollbar is present, text stops 8 px short of the right
    // edge so it never runs under the thumb.
    int16_t text_x2 = (max_s > 0) ? (int16_t)(body.x2 - 8) : body.x2;
    if (text_x2 < body.x1) return;
    GuiRect text_area = {body.x1, body.y1, text_x2, body.y2};
    GuiRect bclip;
    if (!egui__rect_intersect(text_area, *clip, &bclip)) return;

    GuiColor fg = (st->text_color != EGUI_COLOR_WHITE)
                      ? st->text_color
                      : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : 0x0841u);
    uint8_t fs = ta_eff_font(ta, st->font_size);
    int16_t lh = ta_eff_lh(ctx, fs);
    int16_t step = (int16_t)(lh + 2);

#if EGUI_DESKTOP
    bool has_ime = focused && (ctx->ime_comp[0] != '\0');
#else
    bool has_ime = false;
#endif
    if (ta->len == 0u && !has_ime && ta->placeholder && ta->placeholder[0]) {
        GuiColor ph_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x8410u);
        egui__paint_str_at(ctx, buf, stride, tile, &bclip, body.x1, body.y1, ta->placeholder, fs,
                           ph_c);
    }

    uint16_t sel_a = ta->sel_anchor < ta->caret ? ta->sel_anchor : ta->caret;
    uint16_t sel_b = ta->sel_anchor > ta->caret ? ta->sel_anchor : ta->caret;
    bool has_sel = focused && (sel_a < sel_b);
    GuiColor sel_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x442563EBu : 0xBDFEu);

    int16_t wrap_w = ta_wrap_width(ta, body);
    int16_t scroll_x_off = 0;
    if ((ta->flags & EGUI_TEXTAREA_NOWRAP) != 0u) scroll_x_off = ta->scroll_x;
    int16_t line_x0 = (int16_t)(body.x1 - scroll_x_off);
    uint16_t pos = 0u;
    bool more = true;
    int32_t line_idx = 0;
    bool caret_drawn = false;

    while (more) {
        TaLine ln;
        if (!ta_next_line(ctx, ta, wrap_w, fs, pos, &ln, &more)) break;
        int32_t ly1 = (int32_t)body.y1 + line_idx * step - ta->scroll_y;
        int32_t ly2 = ly1 + lh - 1;
        line_idx++;
        pos = ln.next_start;

        if (ly2 < bclip.y1) continue;
        if (ly1 > bclip.y2) break;

        uint16_t ln_len = (uint16_t)(ln.end - ln.start);
        if (has_sel) {
            uint16_t oa = sel_a > ln.start ? sel_a : ln.start;
            uint16_t line_sel_max = ln.hard_break ? (uint16_t)(ln.end + 1u) : ln.end;
            uint16_t ob = sel_b < line_sel_max ? sel_b : line_sel_max;
            if (oa < ob) {
                uint16_t rel_a = (uint16_t)(oa - ln.start);
                uint16_t rel_b = (ob <= ln.end) ? (uint16_t)(ob - ln.start) : ln_len;
                int32_t sx1_32 =
                    (int32_t)line_x0 + egui__caret_x(ctx, ta->buf + ln.start, rel_a, fs);
                int32_t sx2_32 =
                    (int32_t)line_x0 + egui__caret_x(ctx, ta->buf + ln.start, rel_b, fs) - 1;
                if (ob > ln.end) sx2_32 += 6;
                int16_t sx1 = egui__clamp_i16(sx1_32);
                int16_t sx2 = egui__clamp_i16(sx2_32);
                if (sx1 <= sx2) {
                    GuiRect sr = {sx1, (int16_t)ly1, sx2, (int16_t)ly2};
                    egui_draw_rect(buf, stride, tile, &bclip, sr, sel_c);
                }
            }
        }

        bool line_caret =
            focused && !caret_drawn && ta_caret_belongs_to_line(&ln, ta->len, ta->caret);
        if (line_caret && has_ime) {
#if EGUI_DESKTOP
            uint16_t rel = (uint16_t)(ta->caret - ln.start);
            int16_t cx =
                egui__clamp_i16((int32_t)line_x0 + egui__caret_x(ctx, ta->buf + ln.start, rel, fs));
            if (rel > 0u) {
                ta_paint_line_chunks(ctx, buf, stride, tile, &bclip, ta->buf + ln.start, rel,
                                     line_x0, (int16_t)ly1, fs, fg);
            }
            int16_t ime_w = 0, caret_x = cx;
            egui__paint_ime_comp(ctx, buf, stride, tile, &bclip, cx, (int16_t)ly1, lh, fs, fg,
                                 EGUI_COL(0x25u, 0x63u, 0xEBu), &ime_w, &caret_x);
            GuiRect cr = {caret_x, (int16_t)(ly1 + 1), egui__clamp_i16((int32_t)caret_x + 1),
                          (int16_t)(ly2 - 1)};
            if (cr.y1 <= cr.y2) egui_draw_rect(buf, stride, tile, &bclip, cr, fg);
            if (rel < ln_len) {
                ta_paint_line_chunks(ctx, buf, stride, tile, &bclip, ta->buf + ln.start + rel,
                                     (uint16_t)(ln_len - rel), egui__clamp_i16((int32_t)cx + ime_w),
                                     (int16_t)ly1, fs, fg);
            }
            caret_drawn = true;
#endif
        } else {
            if (ln_len > 0u) {
                ta_paint_line_chunks(ctx, buf, stride, tile, &bclip, ta->buf + ln.start, ln_len,
                                     line_x0, (int16_t)ly1, fs, fg);
            }
            if (line_caret) {
                uint16_t rel = (uint16_t)(ta->caret - ln.start);
                int16_t cx = egui__clamp_i16((int32_t)line_x0 +
                                             egui__caret_x(ctx, ta->buf + ln.start, rel, fs));
                GuiRect cr = {cx, (int16_t)(ly1 + 1), egui__clamp_i16((int32_t)cx + 1),
                              (int16_t)(ly2 - 1)};
                if (cr.y1 <= cr.y2) egui_draw_rect(buf, stride, tile, &bclip, cr, fg);
                caret_drawn = true;
            }
        }
    }

    GuiRect sb_tr, sb_th;
    int32_t sb_ms = 0;
    if (egui_scrollbar_rects(ctx, idx, &sb_tr, &sb_th, &sb_ms)) {
        egui__paint_scrollbar_box(ctx, idx, buf, stride, tile, clip, sb_tr, sb_th, 0u);
    }
}

/* ----- Public API ----- */

/*
 * Bind a mutable UTF-8 buffer to the textarea node.
 *
 * @param buf  caller-owned, NUL-terminated buffer of cap bytes. The
 *             widget treats it as the source of truth; every edit
 *             updates it in place.
 * @param cap  total capacity of buf in bytes, including the NUL slot.
 * @param placeholder  optional hint painted when the buffer is empty.
 *
 * On a fresh binding the flags and on_change callback are cleared. The
 * caret and selection anchor are placed at end-of-text, the scroll is
 * reset, and the node is invalidated.
 *
 * @return true on success, false when the node is not an alive
 *         TAG_TEXTAREA, buf is 0, cap is 0, or the slot table
 *         (EGUI_MAX_TEXTAREAS) is full.
 */
bool egui_textarea_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap, const char *placeholder)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_TEXTAREA || !buf || cap == 0u) {
        return false;
    }
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    bool fresh = (ta == (GuiTextAreaSlot *)0);
    if (fresh) {
        for (uint16_t i = 0u; i < EGUI_MAX_TEXTAREAS; i++) {
            if (ctx->textareas[i].node == EGUI_NULL_IDX) {
                ta = &ctx->textareas[i];
                break;
            }
        }
    }
    if (!ta) return false;

    // Ensure the buffer is NUL-terminated; trust the caller's length
    // only up to cap - 1 bytes.
    uint16_t len = ta_cstr_len_cap(buf, (uint16_t)(cap - 1u));
    buf[len] = '\0';
    if (fresh) {
        ta->flags = 0u;
        ta->min_rows = 0u;
        ta->max_rows = 0u;
        ta->on_change = (void (*)(GuiIdx, const char *, void *))0;
        ta->on_submit = (void (*)(GuiIdx, const char *, void *))0;
    }
    ta->node = idx;
    ta->buf = buf;
    ta->cap = cap;
    ta->len = len;
    ta->caret = len;
    ta->sel_anchor = len;
    ta->scroll_y = 0;
    ta->scroll_x = 0;
    ta->preferred_x = -1;
    ta->placeholder = placeholder;
    ta_history_clear(ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Replace the entire buffer with text (stripping '\r', as in
 * egui__textarea_text). The caret and selection are moved to end-of-text,
 * the scroll is reset.
 *
 * @param text  0 or empty clears the buffer.
 */
void egui_textarea_set_text(GuiCtx *ctx, GuiIdx idx, const char *text)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf || ta->cap == 0u) return;
    if (!text) text = "";
    uint16_t avail = (uint16_t)(ta->cap - 1u);
    uint16_t raw_len = ta_cstr_len_cap(text, 0xFFFEu);
    uint16_t wp = 0u;
    uint16_t p = 0u;
    while (p < raw_len) {
        if (text[p] == '\r') {
            p++;
            continue;
        }
        uint16_t nxt = egui__utf8_next(text, raw_len, p);
        uint16_t clen = (uint16_t)(nxt - p);
        if ((uint32_t)wp + clen > avail) break;
        ta_bytes_copy(ta->buf + wp, text + p, clen);
        wp = (uint16_t)(wp + clen);
        p = nxt;
    }
    ta->buf[wp] = '\0';
    ta->len = wp;
    ta->caret = wp;
    ta->sel_anchor = wp;
    ta->scroll_y = 0;
    ta->scroll_x = 0;
    ta->preferred_x = -1;
    ta_history_clear(ta);
    ta_maybe_relayout(ctx, ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
}

/*
 * Return the buffer bound to the node, or "" when no slot is bound. The
 * caller owns the memory; the pointer is valid until the next bind or
 * free.
 */
const char *egui_textarea_get_text(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return (ta && ta->buf) ? ta->buf : "";
}

/*
 * Set the widget flags (NOWRAP, READONLY, PASSWORD, ...). A real change
 * re-syncs the scroll (wrapping on/off changes line layout) and
 * invalidates the node.
 */
void egui_textarea_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || ta->flags == flags) return;
    ta->flags = flags;
    ta->preferred_x = -1;
    ta_maybe_relayout(ctx, ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
}

void egui_textarea_set_auto_grow(GuiCtx *ctx, GuiIdx idx, bool enable, uint8_t min_rows,
                                 uint8_t max_rows)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta) return;
    if (enable)
        ta->flags |= EGUI_TEXTAREA_AUTO_GROW;
    else
        ta->flags = (uint8_t)(ta->flags & (uint8_t)~EGUI_TEXTAREA_AUTO_GROW);
    ta->min_rows = min_rows;
    ta->max_rows = max_rows;
    ta_sync_scroll(ctx, idx, ta);
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
}

bool egui__textarea_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st, int32_t avail_w,
                            int32_t *out_w, int32_t *out_h)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    if (!ta || !ta->buf || (ta->flags & EGUI_TEXTAREA_AUTO_GROW) == 0u) return false;
    int32_t min_w = EGUI_DESKTOP ? 220 : 140;
    int32_t w = (avail_w > 0) ? avail_w : min_w;
    if (w < min_w && avail_w <= 0) w = min_w;
    int32_t frame = (st ? ((int32_t)st->border_w + (int32_t)st->pad) * 2 : 0);
    int32_t cw = w - frame;
    if (cw < 40) cw = 40;
    uint8_t fs = ta_eff_font(ta, st ? st->font_size : 14u);
    int16_t lh = ta_eff_lh(ctx, fs);
    int16_t step = (int16_t)(lh + 2);
    GuiRect body = {0, 0, (int16_t)(cw - 1), 100};
    int32_t total_lines = 1;
    ta_measure_lines(ctx, ta, body, fs, &total_lines, (int32_t *)0, (TaLine *)0);
    int32_t min_r = (ta->min_rows > 0u) ? (int32_t)ta->min_rows : 2;
    int32_t max_r = (ta->max_rows > 0u) ? (int32_t)ta->max_rows : 6;
    if (max_r < min_r) max_r = min_r;
    if (total_lines < min_r) total_lines = min_r;
    if (total_lines > max_r) total_lines = max_r;
    if (out_w) *out_w = cw;
    if (out_h) *out_h = total_lines * (int32_t)step + 8;
    return true;
}

/*
 * Return the current flag byte; 0 when no slot is bound to idx.
 */
uint8_t egui_textarea_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return ta ? ta->flags : 0u;
}

/*
 * Move the caret to byte_pos (selection collapsed). The position is
 * clamped to the buffer length; when it lands in the middle of a
 * multi-byte UTF-8 sequence it is walked back to the previous codepoint
 * boundary. The viewport is re-synced and the node invalidated.
 */
void egui_textarea_set_caret(GuiCtx *ctx, GuiIdx idx, uint16_t byte_pos)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf) return;
    if (byte_pos > ta->len) byte_pos = ta->len;
    if (byte_pos < ta->len && (((uint8_t)ta->buf[byte_pos] & 0xC0u) == 0x80u)) {
        byte_pos = egui__utf8_prev(ta->buf, byte_pos);
    }
    ta->caret = byte_pos;
    ta->sel_anchor = byte_pos;
    ta->preferred_x = -1;
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
}

/*
 * Return the current caret byte offset; 0 when no slot is bound to idx.
 */
uint16_t egui_textarea_get_caret(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return ta ? ta->caret : 0u;
}

/*
 * Report the active selection as [start, end) byte offsets.
 *
 * @return true when a non-degenerate selection exists; start/end may be
 *         0 to skip either.
 */
bool egui_textarea_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    if (!ta || ta->caret == ta->sel_anchor) return false;
    uint16_t a = ta->sel_anchor < ta->caret ? ta->sel_anchor : ta->caret;
    uint16_t b = ta->sel_anchor > ta->caret ? ta->sel_anchor : ta->caret;
    if (start) *start = a;
    if (end) *end = b;
    return true;
}

/*
 * Set the scroll offset in px, clamped to [0, max_scroll] of the current
 * viewport. No-op when unchanged; otherwise invalidates the node.
 */
void egui_textarea_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta) return;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_textarea_viewport(ctx, idx, &body, &max_s)) max_s = 0;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > max_s) scroll_y = max_s;
    if (ta->scroll_y == scroll_y) return;
    ta->scroll_y = scroll_y;
    egui_invalidate_node(ctx, idx);
}

/*
 * Return the current scroll offset in px; 0 when no slot is bound to idx.
 */
int32_t egui_textarea_get_scroll(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return ta ? ta->scroll_y : 0;
}

void egui_textarea_set_scroll_x(GuiCtx *ctx, GuiIdx idx, int16_t scroll_x)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta) return;
    if ((ta->flags & EGUI_TEXTAREA_NOWRAP) == 0u) {
        if (ta->scroll_x != 0) {
            ta->scroll_x = 0;
            egui_invalidate_node(ctx, idx);
        }
        return;
    }
    GuiRect body;
    int32_t max_sy = 0;
    int16_t max_sx = 0;
    if (egui_textarea_viewport(ctx, idx, &body, &max_sy)) {
        CssComputed st;
        egui_resolve_style(ctx, &ctx->nodes[idx], &st);
        uint8_t fs = ta_eff_font(ta, st.font_size);
        max_sx = ta_max_scroll_x(ctx, ta, body, fs, max_sy);
    }
    if (scroll_x < 0) scroll_x = 0;
    if (scroll_x > max_sx) scroll_x = max_sx;
    if (ta->scroll_x == scroll_x) return;
    ta->scroll_x = scroll_x;
    egui_invalidate_node(ctx, idx);
}

int16_t egui_textarea_get_scroll_x(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return ta ? ta->scroll_x : 0;
}

/*
 * Install (or clear, with 0) the on_change callback, fired after every
 * buffer mutation (key edit, IME commit, set_text, selection delete).
 */
void egui_textarea_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, const char *text, void *user))
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta) return;
    ta->on_change = on_change;
}

/*
 * Install (or clear, with 0) the on_submit callback, invoked when Enter
 * triggers submission (EGUI_TEXTAREA_ENTER_SUBMIT without Shift, or Ctrl+Enter).
 */
void egui_textarea_set_on_submit(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_submit)(GuiIdx node, const char *text, void *user))
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta) return;
    ta->on_submit = on_submit;
}

/*
 * Report the body rect (interior after border + padding) and the max
 * scroll offset. The max is computed as (total visual lines * line step -
 * body height) in 64-bit, clamped to INT32.
 *
 * @return false when the slot is unbound, the node has no area, or an
 *         ancestor is hidden; out_* may be 0 to skip.
 */
bool egui_textarea_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                            int32_t *out_max_scroll)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    if (!ta) return false;
    const GuiNode *n = &ctx->nodes[idx];
    if (n->w <= 0 || n->h <= 0 || egui__ancestor_hidden_in_overlay(ctx, idx)) return false;

    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t bw = st.border_w ? (int16_t)st.border_w : 1;
    int16_t inset = (int16_t)(st.pad + bw);
    int16_t x1 = (int16_t)(n->x + inset);
    int16_t y1 = (int16_t)(n->y + inset);
    int16_t x2 = (int16_t)(n->x + n->w - 1 - inset);
    int16_t y2 = (int16_t)(n->y + n->h - 1 - inset);
    if (x1 > x2 || y1 > y2) return false;

    GuiRect body = {x1, y1, x2, y2};
    uint8_t fs = ta_eff_font(ta, st.font_size);
    int16_t lh = ta_eff_lh(ctx, fs);
    int16_t step = (int16_t)(lh + 2);
    int32_t total_lines = 0;
    ta_measure_lines(ctx, ta, body, fs, &total_lines, (int32_t *)0, (TaLine *)0);
    int64_t total_h = (int64_t)total_lines * (int64_t)step;
    int32_t body_h = (int32_t)y2 - y1 + 1;
    int64_t max_s = (total_h > body_h) ? (total_h - body_h) : 0;
    if (max_s > 0x7FFFFFFF) max_s = 0x7FFFFFFF;

    if (out_body) *out_body = body;
    if (out_max_scroll) *out_max_scroll = (int32_t)max_s;
    return true;
}

/*
 * Return true when the textarea scroll position is at (or within 2 px of)
 * the bottom of the viewport, or when the viewport is non-scrollable/unlaid.
 */
bool egui_textarea_is_at_bottom(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    if (!ta) return true;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_textarea_viewport(ctx, idx, &body, &max_s) || max_s <= 0) return true;
    return ta->scroll_y >= max_s - 2;
}

/*
 * Scroll the textarea to the bottom of its current content.
 */
void egui_textarea_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta) return;
    GuiRect body;
    int32_t max_s = 0;
    if (!egui_textarea_viewport(ctx, idx, &body, &max_s)) max_s = 0;
    if (max_s < 0) max_s = 0;
    if (ta->scroll_y == max_s) return;
    ta->scroll_y = max_s;
    egui_invalidate_node(ctx, idx);
}

/*
 * Programmatically append UTF-8 text to the end of the buffer (permitted
 * even when EGUI_TEXTAREA_READONLY is set, for streaming AI output).
 * Strips '\r' and preserves UTF-8 codepoint boundaries within cap - 1.
 *
 * When follow_bottom is true and the viewport was already pinned to the
 * bottom before the append, scroll_y advances to stay at the bottom; when
 * scrolled up, scroll_y stays put (clamped to valid bounds).
 */
bool egui_textarea_append(GuiCtx *ctx, GuiIdx idx, const char *utf8, bool follow_bottom)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf || ta->cap == 0u || !utf8 || !utf8[0]) return false;

    bool was_at_bottom = follow_bottom ? egui_textarea_is_at_bottom(ctx, idx) : false;
    uint16_t avail = (uint16_t)(ta->cap - 1u);
    uint16_t raw_len = ta_cstr_len_cap(utf8, 0xFFFEu);
    uint16_t wp = ta->len;
    uint16_t p = 0u;
    while (p < raw_len) {
        if (utf8[p] == '\r') {
            p++;
            continue;
        }
        uint16_t nxt = egui__utf8_next(utf8, raw_len, p);
        uint16_t clen = (uint16_t)(nxt - p);
        if ((uint32_t)wp + clen > avail) break;
        ta_bytes_copy(ta->buf + wp, utf8 + p, clen);
        wp = (uint16_t)(wp + clen);
        p = nxt;
    }
    if (wp == ta->len) return false;

    ta->buf[wp] = '\0';
    ta->len = wp;
    ta_history_clear(ta);

    GuiRect body;
    int32_t max_s = 0;
    if (egui_textarea_viewport(ctx, idx, &body, &max_s)) {
        if (follow_bottom && was_at_bottom) {
            ta->scroll_y = max_s;
        } else {
            if (ta->scroll_y > max_s) ta->scroll_y = max_s;
            if (ta->scroll_y < 0) ta->scroll_y = 0;
        }
    }
    ta_maybe_relayout(ctx, ta);
    egui_invalidate_node(ctx, idx);
    return true;
}

/*
 * Undo the most recent recorded edit in the textarea.
 * Returns false when unbound, read-only, or at the start of history.
 */
bool egui_textarea_undo(GuiCtx *ctx, GuiIdx idx)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    return ta_apply_history(ctx, idx, ta, false);
}

/*
 * Redo the next recorded edit in the textarea.
 * Returns false when unbound, read-only, or at the end of history.
 */
bool egui_textarea_redo(GuiCtx *ctx, GuiIdx idx)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    return ta_apply_history(ctx, idx, ta, true);
}

/*
 * Return true when an undo step is currently available and the textarea is editable.
 */
bool egui_textarea_can_undo(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return ta != (const GuiTextAreaSlot *)0 && (ta->flags & EGUI_TEXTAREA_READONLY) == 0u &&
           ta->undo_cursor > 0u;
}

/*
 * Return true when a redo step is currently available and the textarea is editable.
 */
bool egui_textarea_can_redo(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiTextAreaSlot *ta = find_ta_slot_c(ctx, idx);
    return ta != (const GuiTextAreaSlot *)0 && (ta->flags & EGUI_TEXTAREA_READONLY) == 0u &&
           ta->undo_cursor < ta->undo_count;
}

/*
 * Clear the textarea's undo/redo history buffer.
 */
void egui_textarea_clear_history(GuiCtx *ctx, GuiIdx idx)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    ta_history_clear(ta);
}

/*
 * Replace byte range [start, end) in a textarea buffer with sanitized UTF-8
 * text as a single undoable edit step. Moves the caret to the end of the
 * inserted text, clears any selection, syncs scroll, invalidates, and fires
 * on_change.
 */
bool egui_textarea_replace_range(GuiCtx *ctx, GuiIdx idx, uint16_t start, uint16_t end,
                                 const char *utf8)
{
    GuiTextAreaSlot *ta = find_ta_slot(ctx, idx);
    if (!ta || !ta->buf || ta->cap == 0u || (ta->flags & EGUI_TEXTAREA_READONLY) != 0u) {
        return false;
    }
    if (start > end || end > ta->len) return false;
    const char *src = utf8 ? utf8 : "";
    uint16_t old_len = (uint16_t)(end - start);
    uint16_t base_len = (uint16_t)(ta->len - old_len);
    uint16_t avail = (uint16_t)((ta->cap - 1u > base_len) ? (ta->cap - 1u - base_len) : 0u);
    uint16_t raw_len = ta_cstr_len_cap(src, 0xFFFEu);
    uint16_t ins_len = 0u;
    uint16_t p = 0u;
    while (p < raw_len) {
        if (src[p] == '\r') {
            p++;
            continue;
        }
        uint16_t nxt = egui__utf8_next(src, raw_len, p);
        uint16_t clen = (uint16_t)(nxt - p);
        if ((uint32_t)ins_len + clen > avail) break;
        ins_len = (uint16_t)(ins_len + clen);
        p = nxt;
    }
    if (old_len == 0u && ins_len == 0u) return false;

#if EGUI_DESKTOP
    if (ctx && ctx->focused_node == idx) egui__ime_clear(ctx);
#endif
    GuiTextAreaUndoOp *op = ta_history_begin(ta, start, old_len, ins_len, ta->caret, ta->sel_anchor,
                                             (uint16_t)(start + ins_len));
    uint16_t tail = (uint16_t)(ta->len - end);
    ta_bytes_move(ta->buf + start + ins_len, ta->buf + end, (uint16_t)(tail + 1u));
    uint16_t wp = 0u;
    p = 0u;
    while (p < raw_len && wp < ins_len) {
        if (src[p] == '\r') {
            p++;
            continue;
        }
        uint16_t nxt = egui__utf8_next(src, raw_len, p);
        uint16_t clen = (uint16_t)(nxt - p);
        if (wp + clen > ins_len) break;
        ta_bytes_copy(ta->buf + start + wp, src + p, clen);
        wp = (uint16_t)(wp + clen);
        p = nxt;
    }
    ta->len = (uint16_t)(base_len + wp);
    ta->buf[ta->len] = '\0';
    ta->caret = (uint16_t)(start + wp);
    ta->sel_anchor = ta->caret;
    ta->preferred_x = -1;
    ta_history_store_new(ta, op);
    ta_maybe_relayout(ctx, ta);
    ta_sync_scroll(ctx, idx, ta);
    egui_invalidate_node(ctx, idx);
    if (ta->on_change) ta->on_change(idx, ta->buf, ctx->user_data);
    return true;
}

#else
typedef int egui_disabled_tu_textarea_t;
#endif /* EGUI_USE_TEXTAREA */
