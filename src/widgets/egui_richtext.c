/*
 * egui_richtext.c - inline rich text spans (TAG_RICHTEXT), zero-alloc MessageBox
 *                   overlay, and platform-agnostic file-dialog callback hook.
 *
 * The file is organized into four sections:
 *
 *  1. RichText   -- per-node slots (ctx->richtexts[]) holding a borrowed array
 *                   of GuiRichSpan records plus a small walker (rt_walk) that
 *                   both measures and paints the spans with wrapping, and a
 *                   hit-tester that resolves hover/click positions to link ids.
 *
 *  2. MessageBox -- a modal overlay driven entirely from ctx->msgbox (no node,
 *                   no allocation). egui_msgbox_open() snapshots caller-owned
 *                   strings, and every event handler (touch / move / key /
 *                   paint) works on that fixed state. Closing the box hands
 *                   the result back through the on_result callback.
 *
 *  3. File Dialog Hook -- one user-supplied callback (GuiFileDialogFn) lets
 *     the application back egui_open_file_dialog() with a native or custom
 *     picker; no file-system I/O happens inside the library.
 *
 *  4. Lifecycle    -- egui__richtext_init/free() for the slot table and the
 *                     msgbox state; called from egui_init / egui_free.
 */
#include "core/egui_internal.h"

#if EGUI_USE_RICHTEXT

/* ================================================================ RichText */

/*
 * Clear a rich-text slot to its unbound state: no node, no spans, no
 * hover link, no callback.
 */
static void rt_reset(GuiRichTextSlot *s)
{
    s->node = EGUI_NULL_IDX;
    s->spans = (const GuiRichSpan *)0;
    s->count = 0u;
    s->flags = 0u;
    s->hover_link_id = -1;
    s->sel_anchor = 0u;
    s->sel_caret = 0u;
    s->on_link = (void (*)(GuiIdx, uint16_t, void *))0;
}

/* Compute the flattened byte length of all spans, counting EGUI_RICH_NEWLINE
 * boundaries (after span 0) as 1 byte ('\n') each. */
static uint32_t rt_total_len(const GuiRichTextSlot *s)
{
    if (!s || !s->spans || s->count == 0u) return 0u;
    uint32_t total = 0u;
    for (uint16_t si = 0u; si < s->count; si++) {
        const GuiRichSpan *sp = &s->spans[si];
        if ((sp->flags & EGUI_RICH_NEWLINE) != 0u && si > 0u) total++;
        const char *p = sp->text;
        if (!p) continue;
        while (*p) {
            total++;
            p++;
        }
    }
    return total;
}

/* Return ordered, clamped selection bounds [out_a, out_b]. */
static void rt_sel_bounds(const GuiRichTextSlot *s, uint32_t *out_a, uint32_t *out_b)
{
    uint32_t total = rt_total_len(s);
    uint32_t a = s ? s->sel_anchor : 0u;
    uint32_t b = s ? s->sel_caret : 0u;
    if (a > total) a = total;
    if (b > total) b = total;
    if (a > b) {
        uint32_t t = a;
        a = b;
        b = t;
    }
    *out_a = a;
    *out_b = b;
}

/* Measure pixel width of the first `rel` bytes within `str`. */
static int16_t rt_prefix_w(const GuiCtx *ctx, const char *str, uint16_t rel, uint8_t font_size)
{
    int32_t w = 0;
    uint16_t off = 0u;
    while (off < rel && str[off]) {
        uint16_t clen = 0u;
        int16_t cw = egui__cp_width(ctx, str + off, &clen, font_size);
        if (clen == 0u) clen = 1u;
        if ((uint32_t)off + clen > rel) break;
        w += cw;
        off = (uint16_t)(off + clen);
    }
    if (w > 32767) w = 32767;
    return (int16_t)w;
}

/*
 * Find the rich-text slot bound to node idx.
 *
 * @param ctx  context; the node must be alive and tagged TAG_RICHTEXT.
 * @param idx  node index.
 * @return pointer into ctx->richtexts[], or 0 when unbound.
 */
EGUI_DECLARE_SLOT(rt, GuiRichTextSlot, richtexts, TAG_RICHTEXT, EGUI_MAX_RICHTEXTS, rt_reset)

/*
 * rt_walk() operating modes:
 *  - RT_WALK_MEASURE: only compute total width/height, no output, no hit.
 *  - RT_WALK_PAINT:   emit pixel output for every visible span chunk.
 *  - RT_WALK_HIT:     stop at the first link chunk that contains the probe
 *                     point (hx, hy) and report its link id.
 */
typedef enum {
    RT_WALK_MEASURE = 0,
    RT_WALK_PAINT = 1,
    RT_WALK_HIT = 2,
    RT_WALK_HIT_OFFSET = 3
} RtWalkMode;

#define RT_CODE_PAD 3

/** Return the translucent pill background color used behind inline code spans. */
static GuiColor rt_code_bg(void)
{
    return EGUI_COL(0x64, 0x74, 0x8B, 0x22);
}

/* Draw the 3px chamfered left cap for an EGUI_RICH_CODE line segment and
 * advance cur_x by RT_CODE_PAD. No-op draw outside RT_WALK_PAINT. */
static void rt_code_open_line(RtWalkMode mode, GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t sx, int16_t sy, int32_t *cur_x, int32_t cur_y,
                              int16_t lh, bool *code_in_line)
{
    if (*code_in_line) return;
    if (mode == RT_WALK_PAINT && clip) {
        int64_t cx64 = (int64_t)sx + *cur_x;
        int64_t y1_64 = (int64_t)sy + cur_y;
        int64_t y2_64 = y1_64 + lh - 1;
        if (y2_64 + 1 >= (int64_t)clip->y1 && y1_64 - 1 <= (int64_t)clip->y2 &&
            cx64 + 2 >= (int64_t)clip->x1 && cx64 <= (int64_t)clip->x2) {
            int16_t cx = egui__clamp_i16((int32_t)cx64);
            int16_t y1 = egui__clamp_i16((int32_t)y1_64);
            int16_t y2 = egui__clamp_i16((int32_t)y2_64);
            GuiColor bg = rt_code_bg();
            egui_draw_rect(buf, stride, tile, clip, (GuiRect) { cx, y1, cx, y2 }, bg);
            egui_draw_rect(buf, stride, tile, clip,
                           (GuiRect) { egui__clamp_i16((int32_t)cx + 1),
                                       egui__clamp_i16((int32_t)y1 - 1),
                                       egui__clamp_i16((int32_t)cx + 2),
                                       egui__clamp_i16((int32_t)y2 + 1) },
                           bg);
        }
    }
    *cur_x += RT_CODE_PAD;
    *code_in_line = true;
}

/* Draw the 3px chamfered right cap for an EGUI_RICH_CODE line segment and
 * advance cur_x by RT_CODE_PAD. No-op draw outside RT_WALK_PAINT. */
static void rt_code_close_line(RtWalkMode mode, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip,
                               int16_t sx, int16_t sy, int32_t *cur_x, int32_t cur_y,
                               int16_t lh, bool *code_in_line)
{
    if (!*code_in_line) return;
    if (mode == RT_WALK_PAINT && clip) {
        int64_t cx64 = (int64_t)sx + *cur_x;
        int64_t y1_64 = (int64_t)sy + cur_y;
        int64_t y2_64 = y1_64 + lh - 1;
        if (y2_64 + 1 >= (int64_t)clip->y1 && y1_64 - 1 <= (int64_t)clip->y2 &&
            cx64 + 2 >= (int64_t)clip->x1 && cx64 <= (int64_t)clip->x2) {
            int16_t cx = egui__clamp_i16((int32_t)cx64);
            int16_t y1 = egui__clamp_i16((int32_t)y1_64);
            int16_t y2 = egui__clamp_i16((int32_t)y2_64);
            GuiColor bg = rt_code_bg();
            egui_draw_rect(buf, stride, tile, clip,
                           (GuiRect) { cx, egui__clamp_i16((int32_t)y1 - 1),
                                       egui__clamp_i16((int32_t)cx + 1),
                                       egui__clamp_i16((int32_t)y2 + 1) },
                           bg);
            egui_draw_rect(buf, stride, tile, clip,
                           (GuiRect) { egui__clamp_i16((int32_t)cx + 2), y1,
                                       egui__clamp_i16((int32_t)cx + 2), y2 }, bg);
        }
    }
    *cur_x += RT_CODE_PAD;
    *code_in_line = false;
}

static void rt_paint_chunk_direct(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip,
                                  const GuiRichSpan *sp, int16_t sx, int16_t sy,
                                  int16_t cur_x, int16_t cur_y, const char *str,
                                  uint16_t byte_len, int16_t chunk_w, int16_t adv_w,
                                  int16_t lh, uint8_t font_size, GuiColor base_fg,
                                  int32_t hover_link_id, uint32_t chunk_off,
                                  uint32_t sel_a, uint32_t sel_b, GuiColor sel_col)
{
    if (byte_len == 0u || adv_w <= 0 || !clip) return;
    int32_t x1_32 = (int32_t)sx + cur_x;
    int32_t y1_32 = (int32_t)sy + cur_y;
    int16_t bold_extra = (adv_w > chunk_w) ? (int16_t)(adv_w - chunk_w) : 0;
    int32_t x2_32 = x1_32 + adv_w - 1;
    int32_t y2_32 = y1_32 + lh - 1;
    int32_t clip_y1 = (sp->flags & EGUI_RICH_CODE) ? (y1_32 - 1) : y1_32;
    int32_t clip_y2 = (sp->flags & EGUI_RICH_CODE) ? (y2_32 + 1) : y2_32;
    if (clip_y2 < clip->y1 || clip_y1 > clip->y2 || x2_32 < clip->x1 || x1_32 > clip->x2) return;
    int16_t x1 = egui__clamp_i16(x1_32);
    int16_t y1 = egui__clamp_i16(y1_32);
    int16_t x2 = egui__clamp_i16(x2_32);
    int16_t y2 = egui__clamp_i16(y2_32);

    if (sp->flags & EGUI_RICH_CODE) {
        egui_draw_rect(buf, stride, tile, clip,
                       (GuiRect) { x1, (int16_t)(y1 - 1), x2, (int16_t)(y2 + 1) },
                       rt_code_bg());
    }

    if (sel_a < sel_b && (uint32_t)chunk_off + byte_len > sel_a && chunk_off < sel_b) {
        uint32_t oa = (sel_a > chunk_off) ? sel_a : chunk_off;
        uint32_t ob = (sel_b < chunk_off + byte_len) ? sel_b : (chunk_off + byte_len);
        if (oa < ob) {
            uint16_t rel_a = (uint16_t)(oa - chunk_off);
            uint16_t rel_b = (uint16_t)(ob - chunk_off);
            int16_t sx1 = (int16_t)(x1 + rt_prefix_w(ctx, str, rel_a, font_size));
            int16_t sx2 = (int16_t)(x1 + rt_prefix_w(ctx, str, rel_b, font_size) - 1);
            if (ob == chunk_off + byte_len && bold_extra > 0) {
                sx2 = (int16_t)(sx2 + bold_extra);
            }
            if (sx1 <= sx2) {
                egui_draw_rect(buf, stride, tile, clip,
                               (GuiRect) { sx1, y1, sx2, y2 }, sel_col);
            }
        }
    }

    // Resolve the foreground color.
    bool is_link = (sp->flags & EGUI_RICH_LINK) != 0u;
    bool is_hov_link = is_link && (hover_link_id == (int32_t)sp->link_id);
    GuiColor fg = base_fg;
    if (sp->flags & EGUI_RICH_HAS_COLOR) {
        fg = sp->color;
    } else if (is_link) {
        fg = is_hov_link ? EGUI_COL(0x1D, 0x4E, 0xD8) : EGUI_COL(0x25, 0x63, 0xEB);
    }

    // Paint the chunk in codepoint-aligned sub-chunks of at most 127 bytes.
    // This keeps egui__paint_str_at happy with a fixed 128-byte buffer and
    // avoids splitting multi-byte UTF-8 sequences.
    char tmp[128];
    uint16_t off = 0u;
    int16_t pen_x = x1;
    while (off < byte_len) {
        uint16_t ncopy = 0u;
        int16_t part_w = 0;
        while (off + ncopy < byte_len) {
            uint16_t clen = 0u;
            int16_t cw = egui__cp_width(ctx, str + off + ncopy, &clen, font_size);
            if (clen == 0u) clen = 1u;
            if (off + ncopy + clen > byte_len) break;
            if (ncopy + clen >= (uint16_t)sizeof(tmp)) break;
            for (uint16_t k = 0u; k < clen; k++) tmp[ncopy + k] = str[off + ncopy + k];
            ncopy = (uint16_t)(ncopy + clen);
            part_w = (int16_t)(part_w + cw);
        }
        if (ncopy == 0u) break;
        tmp[ncopy] = '\0';
        egui__paint_str_at(ctx, buf, stride, tile, clip, pen_x, y1, tmp, font_size, fg);
        // Bold fake: repaint shifted right by 1 px.
        if (bold_extra > 0) {
            egui__paint_str_at(ctx, buf, stride, tile, clip, (int16_t)(pen_x + 1), y1,
                               tmp, font_size, fg);
        }
        pen_x = (int16_t)(pen_x + part_w);
        off = (uint16_t)(off + ncopy);
    }

    // Underline or link hover: a 1-px line 2 px above the line bottom.
    if ((sp->flags & EGUI_RICH_UNDERLINE) != 0u || is_hov_link) {
        int16_t uy = (int16_t)(y1 + lh - 2);
        if (uy < y1) uy = y1;
        egui_draw_rect(buf, stride, tile, clip, (GuiRect) { x1, uy, x2, uy }, fg);
    }

    // Strikethrough: a 1-px horizontal line through the vertical center.
    if ((sp->flags & EGUI_RICH_STRIKE) != 0u) {
        int16_t sy_mid = (int16_t)(y1 + lh / 2);
        egui_draw_rect(buf, stride, tile, clip, (GuiRect) { x1, sy_mid, x2, sy_mid }, fg);
    }
}

/* Update hit-offset state for one emitted text chunk on RT_WALK_HIT_OFFSET. */
static void rt_hit_chunk_offset(const GuiCtx *ctx, int16_t sx, int16_t sy,
                                int32_t cur_x, int32_t cur_y, int16_t line_step,
                                const char *str, uint16_t byte_len, uint8_t font_size,
                                uint32_t chunk_off, int16_t hx, int16_t hy,
                                bool *hit_found, uint32_t *best_off)
{
    int32_t y1 = (int32_t)sy + cur_y;
    if (hy < y1 || hy >= y1 + (int32_t)line_step) return;
    if (!*hit_found) {
        *hit_found = true;
        *best_off = chunk_off;
    }
    int32_t px_x = (int32_t)sx + cur_x;
    uint16_t off = 0u;
    while (off < byte_len) {
        uint16_t clen = 0u;
        int16_t cw = egui__cp_width(ctx, str + off, &clen, font_size);
        if (clen == 0u) clen = 1u;
        if ((uint32_t)off + clen > byte_len) break;
        if ((int32_t)hx >= px_x + (int32_t)(cw / 2)) {
            *best_off = chunk_off + off + clen;
        }
        px_x += cw;
        off = (uint16_t)(off + clen);
    }
}

/*
 * Single-pass layout / paint / hit-test of a rich-text block.
 */
static void rt_walk(const GuiCtx *ctx, const GuiRichTextSlot *s, uint8_t font_size,
                    int16_t sx, int16_t sy, int16_t max_w, RtWalkMode mode,
                    GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    GuiColor base_fg, uint32_t sel_a, uint32_t sel_b, GuiColor sel_col,
                    int16_t hx, int16_t hy,
                    int16_t *out_w, int16_t *out_h, int32_t *out_hit_link,
                    uint32_t *out_hit_off)
{
    if (out_hit_link) *out_hit_link = -1;
    if (out_hit_off) *out_hit_off = 0u;
    int16_t lh = egui_font_line_height(ctx, font_size);
    if (lh <= 0) lh = 12;
    int16_t line_step = (int16_t)(lh + 3);
    int32_t cur_x = 0, cur_y = 0, max_line_w = 0;
    uint32_t cur_off = 0u;
    bool has_content = false;
    bool hit_found = false;
    uint32_t best_off = 0u;

    if (!s || !s->spans || s->count == 0u) {
        if (out_w) *out_w = 0;
        if (out_h) *out_h = lh;
        return;
    }

    for (uint16_t si = 0u; si < s->count; si++) {
        if (mode == RT_WALK_PAINT && clip && (int64_t)sy + cur_y > (int64_t)clip->y2) break;
        const GuiRichSpan *sp = &s->spans[si];
        bool is_code = (sp->flags & EGUI_RICH_CODE) != 0u;
        bool code_in_line = false;
        uint8_t sp_fs = ((sp->flags & (EGUI_RICH_MONO | EGUI_RICH_CODE)) != 0u)
                            ? (uint8_t)(font_size | EGUI_FONT_MONO)
                            : font_size;

        if ((sp->flags & EGUI_RICH_NEWLINE) != 0u && (cur_x > 0 || si > 0u)) {
            has_content = true;
            if (mode == RT_WALK_PAINT && clip && sel_a < sel_b && cur_off >= sel_a && cur_off < sel_b) {
                int64_t sy_off = (int64_t)sy + cur_y;
                if (sy_off + lh - 1 >= (int64_t)clip->y1 && sy_off <= (int64_t)clip->y2) {
                    int16_t sx1 = egui__clamp_i16((int32_t)((int64_t)sx + cur_x));
                    int16_t sy1 = egui__clamp_i16((int32_t)sy_off);
                    GuiRect nsr = { sx1, sy1, egui__clamp_i16((int32_t)sx1 + 3),
                                    egui__clamp_i16((int32_t)sy1 + lh - 1) };
                    egui_draw_rect(buf, stride, tile, clip, nsr, sel_col);
                }
            } else if (mode == RT_WALK_HIT_OFFSET && !hit_found &&
                       (int32_t)hy >= (int32_t)sy + cur_y &&
                       (int32_t)hy < (int32_t)sy + cur_y + (int32_t)line_step) {
                hit_found = true;
                best_off = cur_off;
            }
            if (si > 0u) cur_off++;
            if (cur_x > max_line_w) max_line_w = cur_x;
            cur_x = 0;
            cur_y += line_step;
        }
        const char *p = sp->text;
        if (!p) continue;
        while (*p) {
            if (mode == RT_WALK_PAINT && clip && (int64_t)sy + cur_y > (int64_t)clip->y2) {
                if (code_in_line) {
                    rt_code_close_line(mode, buf, stride, tile, clip, sx, sy,
                                       &cur_x, cur_y, lh, &code_in_line);
                }
                si = s->count;
                break;
            }
            has_content = true;
            if (*p == '\n') {
                if (code_in_line) {
                    rt_code_close_line(mode, buf, stride, tile, clip, sx, sy,
                                       &cur_x, cur_y, lh, &code_in_line);
                }
                if (mode == RT_WALK_PAINT && clip && sel_a < sel_b && cur_off >= sel_a && cur_off < sel_b) {
                    int64_t sy_off = (int64_t)sy + cur_y;
                    if (sy_off + lh - 1 >= (int64_t)clip->y1 && sy_off <= (int64_t)clip->y2) {
                        int16_t sx1 = egui__clamp_i16((int32_t)((int64_t)sx + cur_x));
                        int16_t sy1 = egui__clamp_i16((int32_t)sy_off);
                        GuiRect nsr = { sx1, sy1, egui__clamp_i16((int32_t)sx1 + 3),
                                        egui__clamp_i16((int32_t)sy1 + lh - 1) };
                        egui_draw_rect(buf, stride, tile, clip, nsr, sel_col);
                    }
                } else if (mode == RT_WALK_HIT_OFFSET && !hit_found &&
                           (int32_t)hy >= (int32_t)sy + cur_y &&
                           (int32_t)hy < (int32_t)sy + cur_y + (int32_t)line_step) {
                    hit_found = true;
                    best_off = cur_off;
                }
                if (cur_x > max_line_w) max_line_w = cur_x;
                cur_x = 0;
                cur_y += line_step;
                cur_off++;
                p++;
                continue;
            }
            if (*p == ' ') {
                uint16_t clen = 0u;
                int16_t sw = egui__cp_width(ctx, p, &clen, sp_fs);
                if (clen == 0u) clen = 1u;
                int32_t open_pad = (is_code && !code_in_line) ? RT_CODE_PAD : 0;
                if (max_w > 0 && cur_x > 0 && cur_x + open_pad + sw > max_w) {
                    if (code_in_line) {
                        rt_code_close_line(mode, buf, stride, tile, clip, sx, sy,
                                           &cur_x, cur_y, lh, &code_in_line);
                    }
                    if (cur_x > max_line_w) max_line_w = cur_x;
                    cur_x = 0;
                    cur_y += line_step;
                    cur_off += clen;
                    p += clen;
                    continue;
                }
                if (is_code && !code_in_line) {
                    rt_code_open_line(mode, buf, stride, tile, clip, sx, sy,
                                      &cur_x, cur_y, lh, &code_in_line);
                }
                if (mode == RT_WALK_HIT && (sp->flags & EGUI_RICH_LINK) != 0u) {
                    int16_t x1 = (int16_t)(sx + cur_x);
                    int16_t y1 = (int16_t)(sy + cur_y);
                    if (hx >= x1 && hx < x1 + sw && hy >= y1 && hy < y1 + lh) {
                        if (out_hit_link) *out_hit_link = (int32_t)sp->link_id;
                        return;
                    }
                } else if (mode == RT_WALK_HIT_OFFSET) {
                    rt_hit_chunk_offset(ctx, sx, sy, cur_x, cur_y, line_step,
                                        p, clen, sp_fs, cur_off, hx, hy,
                                        &hit_found, &best_off);
                } else if (mode == RT_WALK_PAINT) {
                    rt_paint_chunk_direct(ctx, buf, stride, tile, clip, sp, sx, sy,
                                          (int16_t)cur_x, (int16_t)cur_y, p, clen, sw, sw, lh,
                                          sp_fs, base_fg, s->hover_link_id, cur_off,
                                          sel_a, sel_b, sel_col);
                }
                cur_x += sw;
                cur_off += clen;
                p += clen;
                continue;
            }

            /* contiguous word up to space / newline / NUL */
            const char *w_start = p;
            int32_t ww = 0;
            uint16_t w_bytes = 0u;
            while (w_start[w_bytes] && w_start[w_bytes] != ' ' && w_start[w_bytes] != '\n') {
                uint16_t clen = 0u;
                int16_t cw = egui__cp_width(ctx, w_start + w_bytes, &clen, sp_fs);
                if (clen == 0u) clen = 1u;
                if ((uint32_t)w_bytes + (uint32_t)clen > 65535u) break;
                if (cw > 0 && ww <= 0x7FFFFFFF - (int32_t)cw) ww += cw;
                w_bytes = (uint16_t)(w_bytes + clen);
            }
            if (sp->flags & EGUI_RICH_BOLD) ww += 1;

            int32_t open_pad = (is_code && !code_in_line) ? RT_CODE_PAD : 0;
            int32_t close_pad = is_code ? RT_CODE_PAD : 0;
            if (max_w > 0 && cur_x > 0 && cur_x + open_pad + ww + close_pad > max_w) {
                if (code_in_line) {
                    rt_code_close_line(mode, buf, stride, tile, clip, sx, sy,
                                       &cur_x, cur_y, lh, &code_in_line);
                }
                if (cur_x > max_line_w) max_line_w = cur_x;
                cur_x = 0;
                cur_y += line_step;
                open_pad = is_code ? RT_CODE_PAD : 0;
            }

            if (max_w <= 0 || cur_x + open_pad + ww + close_pad <= max_w) {
                int16_t draw_w = (int16_t)(ww > 32767 ? 32767 : ww);
                if (is_code && !code_in_line) {
                    rt_code_open_line(mode, buf, stride, tile, clip, sx, sy,
                                      &cur_x, cur_y, lh, &code_in_line);
                }
                if (mode == RT_WALK_HIT && (sp->flags & EGUI_RICH_LINK) != 0u) {
                    int32_t x1 = (int32_t)sx + cur_x;
                    int32_t y1 = (int32_t)sy + cur_y;
                    if (hx >= x1 && hx < x1 + draw_w && hy >= y1 && hy < y1 + lh) {
                        if (out_hit_link) *out_hit_link = (int32_t)sp->link_id;
                        return;
                    }
                } else if (mode == RT_WALK_HIT_OFFSET) {
                    rt_hit_chunk_offset(ctx, sx, sy, cur_x, cur_y, line_step,
                                        w_start, w_bytes, sp_fs, cur_off, hx, hy,
                                        &hit_found, &best_off);
                } else if (mode == RT_WALK_PAINT) {
                    int32_t y1 = (int32_t)sy + cur_y;
                    if (clip && y1 <= clip->y2 && y1 + lh - 1 >= clip->y1 &&
                        cur_x <= 32767 && cur_y <= 32767) {
                        int16_t text_w = (sp->flags & EGUI_RICH_BOLD) ? (int16_t)(draw_w - 1) : draw_w;
                        rt_paint_chunk_direct(ctx, buf, stride, tile, clip, sp, sx, sy,
                                              (int16_t)cur_x, (int16_t)cur_y, w_start, w_bytes, text_w,
                                              draw_w, lh, sp_fs, base_fg, s->hover_link_id, cur_off,
                                              sel_a, sel_b, sel_col);
                    }
                }
                cur_x += ww;
                cur_off += w_bytes;
                p += w_bytes;
            } else {
                /* word exceeds max_w: break per codepoint */
                uint16_t pos = 0u;
                while (pos < w_bytes) {
                    uint16_t clen = 0u;
                    int16_t cw = egui__cp_width(ctx, w_start + pos, &clen, sp_fs);
                    if (clen == 0u) clen = 1u;
                    int32_t cp_open = (is_code && !code_in_line) ? RT_CODE_PAD : 0;
                    if (max_w > 0 && cur_x > 0 && cur_x + cp_open + cw > max_w) {
                        if (code_in_line) {
                            rt_code_close_line(mode, buf, stride, tile, clip, sx, sy,
                                               &cur_x, cur_y, lh, &code_in_line);
                        }
                        if (cur_x > max_line_w) max_line_w = cur_x;
                        cur_x = 0;
                        cur_y += line_step;
                    }
                    if (is_code && !code_in_line) {
                        rt_code_open_line(mode, buf, stride, tile, clip, sx, sy,
                                          &cur_x, cur_y, lh, &code_in_line);
                    }
                    int16_t cp_adv = (sp->flags & EGUI_RICH_BOLD) ? (int16_t)(cw + 1) : cw;
                    if (mode == RT_WALK_HIT && (sp->flags & EGUI_RICH_LINK) != 0u) {
                        int32_t x1 = (int32_t)sx + cur_x;
                        int32_t y1 = (int32_t)sy + cur_y;
                        if (hx >= x1 && hx < x1 + cp_adv && hy >= y1 && hy < y1 + lh) {
                            if (out_hit_link) *out_hit_link = (int32_t)sp->link_id;
                            return;
                        }
                    } else if (mode == RT_WALK_HIT_OFFSET) {
                        rt_hit_chunk_offset(ctx, sx, sy, cur_x, cur_y, line_step,
                                            w_start + pos, clen, sp_fs, cur_off + pos, hx, hy,
                                            &hit_found, &best_off);
                    } else if (mode == RT_WALK_PAINT) {
                        int32_t y1 = (int32_t)sy + cur_y;
                        if (clip && y1 <= clip->y2 && y1 + lh - 1 >= clip->y1 &&
                            cur_x <= 32767 && cur_y <= 32767) {
                            rt_paint_chunk_direct(ctx, buf, stride, tile, clip, sp, sx, sy,
                                                  (int16_t)cur_x, (int16_t)cur_y, w_start + pos, clen,
                                                  cw, cp_adv, lh, sp_fs, base_fg, s->hover_link_id,
                                                  cur_off + pos, sel_a, sel_b, sel_col);
                        }
                    }
                    cur_x += cp_adv;
                    pos = (uint16_t)(pos + clen);
                }
                cur_off += w_bytes;
                p += w_bytes;
            }
        }
        if (code_in_line) {
            rt_code_close_line(mode, buf, stride, tile, clip, sx, sy,
                               &cur_x, cur_y, lh, &code_in_line);
        }
    }

    if (cur_x > max_line_w) max_line_w = cur_x;
    int32_t total_h = has_content ? (cur_y + lh) : lh;
    if (max_line_w > 32767) max_line_w = 32767;
    if (total_h > 32767) total_h = 32767;
    if (out_w) *out_w = (int16_t)max_line_w;
    if (out_h) *out_h = (int16_t)total_h;
    if (out_hit_off) {
        if (hy < sy) *out_hit_off = 0u;
        else if (hit_found) *out_hit_off = best_off;
        else *out_hit_off = cur_off;
    }
}

/* ----- Public API ----- */

/*
 * Bind the span array to the node (borrowed, not copied). The hover link
 * is reset; the node is invalidated and a relayout is requested so the
 * new text size takes effect.
 *
 * @param spans  span array; may be 0 to clear the block (count must be 0).
 * @param count  number of spans.
 * @return true on success, false when the node is not an alive richtext or
 *         the slot table (EGUI_MAX_RICHTEXTS) is full.
 */
bool egui_richtext_set_spans(GuiCtx *ctx, GuiIdx idx, const GuiRichSpan *spans, uint16_t count)
{
    GuiRichTextSlot *s = ensure_rt(ctx, idx);
    if (!s) return false;
    s->spans = spans;
    s->count = spans ? count : 0u;
    s->hover_link_id = -1;
    s->sel_anchor = 0u;
    s->sel_caret = 0u;
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
}

/** Set rich-text behavior flags (e.g. EGUI_RICHTEXT_SELECTABLE); clearing clears selection. */
void egui_richtext_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags)
{
    GuiRichTextSlot *s = ensure_rt(ctx, idx);
    if (!s || s->flags == flags) return;
    s->flags = flags;
    if (!(flags & EGUI_RICHTEXT_SELECTABLE)) {
        s->sel_anchor = 0u;
        s->sel_caret = 0u;
    }
    egui_invalidate_node(ctx, idx);
}

/** Return the active rich-text flag bitmask, or 0 if no slot is bound. */
uint8_t egui_richtext_get_flags(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    return s ? s->flags : 0u;
}

/** Retrieve normalized UTF-8 byte offsets [start, end) when a non-empty selection exists. */
bool egui_richtext_get_selection(const GuiCtx *ctx, GuiIdx idx,
                                 uint32_t *out_start, uint32_t *out_end)
{
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    if (!s) return false;
    uint32_t a = 0u, b = 0u;
    rt_sel_bounds(s, &a, &b);
    if (a >= b) return false;
    if (out_start) *out_start = a;
    if (out_end) *out_end = b;
    return true;
}

/** Programmatically set selection anchor and caret byte offsets (clamped to total text). */
void egui_richtext_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start, uint32_t end)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s) return;
    uint32_t total = rt_total_len(s);
    if (start > total) start = total;
    if (end > total) end = total;
    if (s->sel_anchor != start || s->sel_caret != end) {
        s->sel_anchor = start;
        s->sel_caret = end;
        egui_invalidate_node(ctx, idx);
    }
}

/** Collapse any active text selection on the rich-text widget. */
void egui_richtext_clear_selection(GuiCtx *ctx, GuiIdx idx)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s) return;
    if (s->sel_anchor != s->sel_caret || s->sel_anchor != 0u) {
        s->sel_anchor = 0u;
        s->sel_caret = 0u;
        egui_invalidate_node(ctx, idx);
    }
}

/** Copy selected rich-text characters (including newlines) into @p out, returning byte count. */
uint16_t egui_richtext_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out, uint16_t cap)
{
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    if (!s || !s->spans || s->count == 0u) return 0u;
    uint32_t sel_a = 0u, sel_b = 0u;
    rt_sel_bounds(s, &sel_a, &sel_b);
    if (sel_a >= sel_b) return 0u;

    uint16_t avail = (uint16_t)(cap - 1u);
    uint16_t wp = 0u;
    uint32_t cur_off = 0u;
    bool truncated = false;
    uint8_t trunc_byte = 0u;

    for (uint16_t si = 0u; si < s->count && !truncated; si++) {
        const GuiRichSpan *sp = &s->spans[si];
        if ((sp->flags & EGUI_RICH_NEWLINE) != 0u && si > 0u) {
            if (cur_off >= sel_b) break;
            if (cur_off >= sel_a) {
                if (wp < avail) {
                    out[wp++] = '\n';
                } else {
                    truncated = true;
                    trunc_byte = (uint8_t)'\n';
                    break;
                }
            }
            cur_off++;
        }
        const char *p = sp->text;
        if (!p) continue;
        while (*p) {
            if (cur_off >= sel_b) break;
            if (cur_off >= sel_a) {
                if (wp < avail) {
                    out[wp++] = *p;
                } else {
                    truncated = true;
                    trunc_byte = (uint8_t)*p;
                    break;
                }
            }
            p++;
            cur_off++;
        }
        if (cur_off >= sel_b) break;
    }

    if (truncated && (trunc_byte & 0xC0u) == 0x80u) {
        while (wp > 0u && (((uint8_t)out[wp - 1u] & 0xC0u) == 0x80u)) {
            wp--;
        }
        if (wp > 0u && (uint8_t)out[wp - 1u] >= 0xC0u) {
            wp--;
        }
    }
    out[wp] = '\0';
    return wp;
}

/*
 * Install (or clear, with 0) the link-click callback, fired from
 * egui__richtext_click() when a link is pressed.
 */
void egui_richtext_set_on_link(GuiCtx *ctx, GuiIdx idx,
                               void (*on_link)(GuiIdx node, uint16_t link_id, void *user))
{
    GuiRichTextSlot *s = ensure_rt(ctx, idx);
    if (s) s->on_link = on_link;
}

/*
 * Hit-test the point (x, y), in node-local coordinates, against the link
 * spans.
 *
 * The point is walked through rt_walk() in RT_WALK_HIT mode, which stops
 * at the first link chunk containing it.
 *
 * @return link_id of the link under the point, or -1 when there is no
 *         link, the point is outside, or the node is not an alive
 *         richtext.
 */
int32_t egui_richtext_hit_link(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_RICHTEXT) return -1;
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    if (!s) return -1;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t max_w = (int16_t)(n->w - inset * 2);
    if (max_w <= 0) return -1;
    int32_t hit_id = -1;
    rt_walk(ctx, s, st.font_size, (int16_t)(n->x + inset), (int16_t)(n->y + inset), max_w,
            RT_WALK_HIT, (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
            EGUI_COLOR_BLACK, 0u, 0u, EGUI_COLOR_BLACK,
            x, y, (int16_t *)0, (int16_t *)0, &hit_id, (uint32_t *)0);
    return hit_id;
}

/** Map a screen coordinate (@p x, @p y) to the closest UTF-8 byte offset in rich text. */
static uint32_t rt_hit_offset(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_RICHTEXT) return 0u;
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    if (!s) return 0u;
    const GuiNode *n = &ctx->nodes[idx];
    CssComputed st;
    egui_resolve_style(ctx, n, &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t max_w = (int16_t)(n->w - inset * 2);
    if (max_w < 0) max_w = 0;
    uint32_t off = 0u;
    rt_walk(ctx, s, st.font_size, (int16_t)(n->x + inset), (int16_t)(n->y + inset), max_w,
            RT_WALK_HIT_OFFSET, (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
            EGUI_COLOR_BLACK, 0u, 0u, EGUI_COLOR_BLACK,
            x, y, (int16_t *)0, (int16_t *)0, (int32_t *)0, &off);
    return off;
}

/*
 * Measure the total size (w, h in px) of the text block when wrapped to
 * avail_w. Used by the layout engine to size the node.
 */
void egui__richtext_measure(const GuiCtx *ctx, GuiIdx idx, const CssComputed *st,
                            int16_t avail_w, int32_t *out_w, int32_t *out_h)
{
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    int16_t mw = 0, mh = 0;
    rt_walk(ctx, s, st->font_size, 0, 0, avail_w, RT_WALK_MEASURE,
            (GuiColor *)0, 0, (const GuiRect *)0, (const GuiRect *)0,
            EGUI_COLOR_BLACK, 0u, 0u, EGUI_COLOR_BLACK,
            0, 0, &mw, &mh, (int32_t *)0, (uint32_t *)0);
    *out_w = mw;
    *out_h = mh;
}

/*
 * Update the hover link under (x, y). The hover state changes (and the
 * node is invalidated) only when the hit result differs from the
 * previous hover, to avoid unnecessary repaints on every mouse move.
 */
void egui__richtext_hover(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s) return;
    int32_t hit = egui_richtext_hit_link(ctx, idx, x, y);
    if (s->hover_link_id != hit) {
        s->hover_link_id = hit;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Drop the hover link state (pointer left the node). Invalidates the
 * node when a link was hovered.
 */
void egui__richtext_clear_hover(GuiCtx *ctx, GuiIdx idx)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (s && s->hover_link_id != -1) {
        s->hover_link_id = -1;
        egui_invalidate_node(ctx, idx);
    }
}

/*
 * Dispatch a click at (x, y): when a link is under the point and
 * on_link is installed, the callback fires with that link's id.
 */
void egui__richtext_click(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s) return;
    if ((s->flags & EGUI_RICHTEXT_SELECTABLE) != 0u && s->sel_anchor != s->sel_caret) {
        return;
    }
    int32_t hit = egui_richtext_hit_link(ctx, idx, x, y);
    if (hit >= 0 && s->on_link) s->on_link(idx, (uint16_t)hit, ctx->user_data);
}

/*
 * True when a link is currently hovered on this node.
 */
bool egui__richtext_has_hover_link(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    return s && s->hover_link_id >= 0;
}

/** Return true when the rich-text node allows mouse/keyboard text selection. */
bool egui__richtext_is_selectable(const GuiCtx *ctx, GuiIdx idx)
{
    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    return s && (s->flags & EGUI_RICHTEXT_SELECTABLE) != 0u;
}

/** Internal pointer-down handler anchoring a new rich-text selection caret. */
void egui__richtext_touch_down(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s || !(s->flags & EGUI_RICHTEXT_SELECTABLE)) return;
    uint32_t pos = rt_hit_offset(ctx, idx, x, y);
    if (s->sel_anchor != pos || s->sel_caret != pos) {
        s->sel_anchor = pos;
        s->sel_caret = pos;
        egui_invalidate_node(ctx, idx);
    }
}

/** Internal pointer-drag handler extending the active rich-text selection caret. */
bool egui__richtext_touch_drag(GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s || !(s->flags & EGUI_RICHTEXT_SELECTABLE)) return false;
    uint32_t pos = rt_hit_offset(ctx, idx, x, y);
    if (s->sel_caret != pos) {
        s->sel_caret = pos;
        egui_invalidate_node(ctx, idx);
    }
    return true;
}

/** Internal key handler supporting select-all and Escape-to-clear on selectable rich text. */
bool egui__richtext_key(GuiCtx *ctx, GuiIdx idx, GuiKey key)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (!s) return false;
    if (key == EGUI_KEY_SELECT_ALL && (s->flags & EGUI_RICHTEXT_SELECTABLE)) {
        uint32_t total = rt_total_len(s);
        if (s->sel_anchor != 0u || s->sel_caret != total) {
            s->sel_anchor = 0u;
            s->sel_caret = total;
            egui_invalidate_node(ctx, idx);
        }
        return true;
    }
    if (key == EGUI_KEY_ESCAPE && s->sel_anchor != s->sel_caret) {
        s->sel_anchor = 0u;
        s->sel_caret = 0u;
        egui_invalidate_node(ctx, idx);
        return true;
    }
    return false;
}

/*
 * Paint the rich-text block: background / border, then every visible
 * chunk via rt_walk() in RT_WALK_PAINT mode, clipped to the interior
 * region (node minus border and padding).
 */
void egui__richtext_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          const GuiNode *n, const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    if (st->has_bg) egui_draw_rrect(buf, stride, tile, clip, nb, st->radius, st->bg_color);
    if (st->border_w) {
        egui_draw_rrect_border(buf, stride, tile, clip, nb, st->radius, st->border_w, st->border_color);
    }

    const GuiRichTextSlot *s = find_rt_c(ctx, idx);
    if (!s) return;
    int16_t inset = (int16_t)(st->pad + st->border_w);
    int16_t max_w = (int16_t)(n->w - inset * 2);
    if (max_w <= 0) return;

    GuiColor base_fg = (st->text_color != EGUI_COLOR_WHITE)
                           ? st->text_color
                           : EGUI_COL(0x0F, 0x17, 0x2A);
    uint32_t sel_a = 0u, sel_b = 0u;
    rt_sel_bounds(s, &sel_a, &sel_b);
    bool focused = ((n->state & ST_FOCUSED) != 0u) && (ctx->focused_node == idx);
    GuiColor sel_col = focused ? EGUI_COL(0x25, 0x63, 0xEB, 0x44) : EGUI_COL(0x64, 0x74, 0x8B, 0x28);
    GuiRect inner = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect iclip;
    if (!egui__rect_intersect(inner, *clip, &iclip)) return;

    rt_walk(ctx, s, st->font_size, inner.x1, inner.y1, max_w, RT_WALK_PAINT,
            buf, stride, tile, &iclip, base_fg, sel_a, sel_b, sel_col, 0, 0,
            (int16_t *)0, (int16_t *)0, (int32_t *)0, (uint32_t *)0);
}

#endif /* EGUI_USE_RICHTEXT */

/* ================================================================ MessageBox */

/*
 * Display label for a message-box button id. OK is the default fallback
 * for unknown ids.
 */
static const char *mb_btn_label(uint8_t id)
{
    switch (id) {
    case EGUI_MSGBOX_YES:    return "Yes";
    case EGUI_MSGBOX_NO:     return "No";
    case EGUI_MSGBOX_CANCEL: return "Cancel";
    case EGUI_MSGBOX_OK:
    default:                 return "OK";
    }
}

/*
 * Compute every rect the message box needs in one pass:
 *  - out_box:   the full window (centered on screen).
 *  - out_title: the title strip below the top padding.
 *  - out_msg:   the body strip between the title divider and the buttons.
 *  - out_btns[]: one rect per button, packed right-to-left with an 8 px
 *                gap, aligned to the bottom padding.
 *
 * Layout invariants:
 *  - box_w is 340 px on desktop, 260 px on mobile, clamped to the screen
 *    minus 32 px and never below 160 px.
 *  - box_h is built from two paddings + header + 8 px gap + message height
 *    + 12 px gap + button height, clamped to the screen minus 20 px.
 *
 * All out_* may be 0 to skip.
 *
 * @return true when the box is open and the screen is large enough;
 *         false otherwise (in which case the out_* values are
 *         undefined).
 */
static bool mb_geom(const GuiCtx *ctx, GuiRect *out_box, GuiRect *out_title,
                    GuiRect *out_msg, GuiRect out_btns[4])
{
    if (!ctx || !ctx->msgbox.open) return false;
    int16_t sw = ctx->hal.screen_w;
    int16_t sh = ctx->hal.screen_h;
    if (sw < 60 || sh < 60) return false;

    // Desktop boxes are wider; both are clamped to the screen minus a
    // 32-px margin and floored at 160 px.
    int16_t max_w = (int16_t)(sw - 32);
    int16_t box_w = EGUI_DESKTOP ? 340 : 260;
    if (box_w > max_w) box_w = max_w;
    if (box_w < 160) box_w = max_w;

    int16_t pad = EGUI_DESKTOP ? 14 : 10;
    int16_t inner_w = (int16_t)(box_w - pad * 2);
    uint8_t fs = EGUI_DESKTOP ? 13u : 12u;
    int16_t lh = egui_font_line_height(ctx, fs);
    int16_t hdr_h = (int16_t)(lh + 8);
    int16_t mw = 0, mh = 0;
    if (ctx->msgbox.message && ctx->msgbox.message[0]) {
        egui_measure_text_wrapped(ctx, ctx->msgbox.message, fs, inner_w, &mw, &mh);
    }
    if (mh < lh) mh = lh;
    // Total height is built from the vertical stack: top/bottom padding,
    // header, 8 px gap, message, 12 px gap, buttons. The result is clamped
    // to the screen minus 20 px so the box never covers the entire
    // display.
    int16_t btn_h = EGUI_LAYOUT_CTRL_MIN_H;
    int32_t box_h32 = (int32_t)pad * 2 + hdr_h + 8 + mh + 12 + btn_h;
    if (box_h32 > sh - 20) box_h32 = sh - 20;
    if (box_h32 < 0) box_h32 = 0;
    int16_t box_h = (int16_t)box_h32;

    int16_t bx1 = (int16_t)((sw - box_w) / 2);
    int16_t by1 = (int16_t)((sh - box_h) / 2);
    GuiRect box = { bx1, by1, (int16_t)(bx1 + box_w - 1), (int16_t)(by1 + box_h - 1) };
    if (out_box) *out_box = box;
    if (out_title) {
        *out_title = (GuiRect) { (int16_t)(box.x1 + pad), (int16_t)(box.y1 + pad),
                                 (int16_t)(box.x2 - pad), (int16_t)(box.y1 + pad + hdr_h - 1) };
    }
    int16_t by_btn2 = (int16_t)(box.y2 - pad);
    int16_t by_btn1 = (int16_t)(by_btn2 - btn_h + 1);
    if (out_msg) {
        *out_msg = (GuiRect) { (int16_t)(box.x1 + pad), (int16_t)(box.y1 + pad + hdr_h + 8),
                               (int16_t)(box.x2 - pad), (int16_t)(by_btn1 - 8) };
    }
    // Buttons are packed right-to-left so the "primary" button (first in
    // btn_ids) sits at the far right; each subsequent button is offset by
    // btn_w + gap.
    if (out_btns) {
        uint8_t cnt = ctx->msgbox.btn_count;
        int16_t btn_w = EGUI_DESKTOP ? 72 : 54;
        int16_t gap = 8;
        int16_t rx2 = (int16_t)(box.x2 - pad);
        for (int16_t i = (int16_t)cnt - 1; i >= 0; i--) {
            int16_t rx1 = (int16_t)(rx2 - btn_w + 1);
            out_btns[i] = (GuiRect) { rx1, by_btn1, rx2, by_btn2 };
            rx2 = (int16_t)(rx1 - 1 - gap);
        }
    }
    return true;
}

/*
 * Commit a result: fire on_result with btn_id, then reset the whole box
 * state (open flag, strings, button mask, focus / hover / press state,
 * touch / pressed-node bookkeeping) and invalidate the entire screen.
 *
 * @param btn_id  the button id that was committed; 0 means "no button"
 *                (used by egui_msgbox_close()).
 */
static void mb_commit(GuiCtx *ctx, uint8_t btn_id)
{
    if (!ctx || !ctx->msgbox.open) return;
    void (*cb)(uint8_t, void *) = ctx->msgbox.on_result;
    ctx->msgbox.open = false;
    ctx->msgbox.title = (const char *)0;
    ctx->msgbox.message = (const char *)0;
    ctx->msgbox.buttons = 0u;
    ctx->msgbox.btn_count = 0u;
    ctx->msgbox.focus_btn = 0u;
    ctx->msgbox.hover_btn = -1;
    ctx->msgbox.press_btn = -1;
    ctx->msgbox.on_result = (void (*)(uint8_t, void *))0;
    ctx->touch_active = false;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->pressed_node = EGUI_NULL_IDX;
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
    if (cb) cb(btn_id, ctx->user_data);
}

/*
 * Open a message box.
 *
 * Open popups and menus are closed first so the box draws on top. The
 * button mask is ordered (YES, NO, OK, CANCEL); a zero mask defaults to
 * OK. The box is centered on screen (see mb_geom).
 *
 * @param title        header string; 0 or empty hides the title strip.
 * @param message      body string; 0 or empty hides the body.
 * @param buttons_mask bitfield of EGUI_MSGBOX_* ids.
 * @param on_result    callback fired on commit (or 0 for fire-and-forget).
 */
void egui_msgbox_open(GuiCtx *ctx, const char *title, const char *message,
                      uint8_t buttons_mask, void (*on_result)(uint8_t button, void *user))
{
    if (!ctx) return;
    if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
#endif
#if EGUI_USE_OVERLAYS
    if (egui_autocomplete_is_open(ctx)) egui_autocomplete_close(ctx);
    if (egui_cmdpalette_is_open(ctx)) egui_cmdpalette_close(ctx);
#endif
    egui__hide_active_tooltip(ctx);
    egui__cancel_active_drags(ctx);
    egui__clear_hover(ctx);

    if (buttons_mask == 0u) buttons_mask = EGUI_MSGBOX_OK;
    static const uint8_t k_order[4] = {
        EGUI_MSGBOX_YES, EGUI_MSGBOX_NO, EGUI_MSGBOX_OK, EGUI_MSGBOX_CANCEL
    };
    uint8_t cnt = 0u;
    for (uint8_t i = 0u; i < 4u; i++) {
        if (buttons_mask & k_order[i]) ctx->msgbox.btn_ids[cnt++] = k_order[i];
    }
    if (cnt == 0u) {
        ctx->msgbox.btn_ids[0] = EGUI_MSGBOX_OK;
        cnt = 1u;
    }
    ctx->msgbox.open = true;
    ctx->msgbox.title = title;
    ctx->msgbox.message = message;
    ctx->msgbox.buttons = buttons_mask;
    ctx->msgbox.btn_count = cnt;
    ctx->msgbox.focus_btn = 0u;
    ctx->msgbox.hover_btn = -1;
    ctx->msgbox.press_btn = -1;
    ctx->msgbox.on_result = on_result;
    ctx->pressed_node = EGUI_NULL_IDX;
    ctx->touch_node = EGUI_NULL_IDX;
    ctx->touch_active = false;
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}

/*
 * Close the box without a result (equivalent to committing button id 0).
 */
void egui_msgbox_close(GuiCtx *ctx)
{
    mb_commit(ctx, 0u);
}

/*
 * True when a message box is currently open on ctx.
 */
bool egui_msgbox_is_open(const GuiCtx *ctx)
{
    return ctx && ctx->msgbox.open;
}

/*
 * Report the outer window rect of the open box.
 *
 * @return true when the box is open and the screen is large enough;
 *         false otherwise (out_rect undefined).
 */
bool egui_msgbox_rect(const GuiCtx *ctx, GuiRect *out_rect)
{
    return mb_geom(ctx, out_rect, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0);
}

/*
 * Report the screen rect of a specific button in the open box.
 *
 * @return true when the box is open and the button is in the active mask;
 *         false otherwise (out_rect undefined).
 */
bool egui_msgbox_button_rect(const GuiCtx *ctx, uint8_t button, GuiRect *out_rect)
{
    GuiRect btns[4];
    if (!mb_geom(ctx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, btns)) return false;
    for (uint8_t i = 0u; i < ctx->msgbox.btn_count; i++) {
        if (ctx->msgbox.btn_ids[i] == button) {
            if (out_rect) *out_rect = btns[i];
            return true;
        }
    }
    return false;
}

/*
 * Find which button (by position in the btn_ids array) contains the
 * point (x, y); -1 when none.
 */
static int8_t mb_hit_btn(const GuiCtx *ctx, int16_t x, int16_t y)
{
    GuiRect btns[4];
    if (!mb_geom(ctx, (GuiRect *)0, (GuiRect *)0, (GuiRect *)0, btns)) return -1;
    for (uint8_t i = 0u; i < ctx->msgbox.btn_count; i++) {
        if (egui__pt_in_rect(btns[i], x, y)) return (int8_t)i;
    }
    return -1;
}

/*
 * Touch / mouse input for the box.
 *
 * On press: record the pressed button and set focus to it. On release:
 * commit the button when the press and release land on the same button
 * (a drag-away cancels the press). The box is invalidated on state
 * change.
 *
 * @return true when the box is open and consumed the event; false when
 *         no box is open.
 */
bool egui__msgbox_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed)
{
    if (!ctx || !ctx->msgbox.open) return false;
    int8_t hit = mb_hit_btn(ctx, x, y);
    if (pressed) {
        if (!ctx->touch_active) {
            ctx->touch_active = true;
            ctx->touch_node = EGUI_NULL_IDX;
            ctx->msgbox.press_btn = hit;
            ctx->msgbox.hover_btn = hit;
            if (hit >= 0) ctx->msgbox.focus_btn = (uint8_t)hit;
            GuiRect br;
            if (egui_msgbox_rect(ctx, &br)) egui_invalidate(ctx, br);
        }
        return true;
    }
    int8_t pb = ctx->msgbox.press_btn;
    ctx->msgbox.press_btn = -1;
    ctx->touch_active = false;
    ctx->touch_node = EGUI_NULL_IDX;
    if (pb >= 0 && hit == pb && (uint8_t)pb < ctx->msgbox.btn_count) {
        mb_commit(ctx, ctx->msgbox.btn_ids[(uint8_t)pb]);
    } else {
        GuiRect br;
        if (egui_msgbox_rect(ctx, &br)) egui_invalidate(ctx, br);
    }
    return true;
}

/*
 * Pointer move inside the box: update hover_btn only when it changed,
 * invalidating the box rect on the transition.
 *
 * @return true when the box is open and consumed the event.
 */
bool egui__msgbox_move(GuiCtx *ctx, int16_t x, int16_t y)
{
    if (!ctx || !ctx->msgbox.open) return false;
    int8_t nh = mb_hit_btn(ctx, x, y);
    if (ctx->msgbox.hover_btn != nh) {
        ctx->msgbox.hover_btn = nh;
        GuiRect br;
        if (egui_msgbox_rect(ctx, &br)) egui_invalidate(ctx, br);
    }
    return true;
}

/*
 * Keyboard input for the box (pressed edges only):
 *  - LEFT / SHIFT+TAB: focus moves to the previous button (wrapping).
 *  - RIGHT / TAB:      focus moves to the next button (wrapping).
 *  - ENTER / SPACE:    commit the focused button.
 *  - ESCAPE:           commit CANCEL if present, else NO if present,
 *                     else a no-op (id 0).
 *
 * @return true when the box is open and consumed the event.
 */
bool egui__msgbox_key(GuiCtx *ctx, GuiKey key, bool pressed)
{
    if (!ctx || !ctx->msgbox.open) return false;
    if (!pressed) return true;
    uint8_t cnt = ctx->msgbox.btn_count;
    if (cnt == 0u) cnt = 1u;

    if (key == EGUI_KEY_LEFT || key == EGUI_KEY_SHIFT_TAB) {
        ctx->msgbox.focus_btn = (uint8_t)((ctx->msgbox.focus_btn + cnt - 1u) % cnt);
        GuiRect br;
        if (egui_msgbox_rect(ctx, &br)) egui_invalidate(ctx, br);
    } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_TAB) {
        ctx->msgbox.focus_btn = (uint8_t)((ctx->msgbox.focus_btn + 1u) % cnt);
        GuiRect br;
        if (egui_msgbox_rect(ctx, &br)) egui_invalidate(ctx, br);
    } else if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        uint8_t fi = ctx->msgbox.focus_btn < cnt ? ctx->msgbox.focus_btn : 0u;
        mb_commit(ctx, ctx->msgbox.btn_ids[fi]);
    } else if (key == EGUI_KEY_ESCAPE) {
        uint8_t esc_id = 0u;
        if (ctx->msgbox.buttons & EGUI_MSGBOX_CANCEL) esc_id = EGUI_MSGBOX_CANCEL;
        else if (ctx->msgbox.buttons & EGUI_MSGBOX_NO) esc_id = EGUI_MSGBOX_NO;
        mb_commit(ctx, esc_id);
    }
    return true;
}

/*
 * Paint the box: dimmed backdrop, window, title strip, divider, body,
 * and every button.
 *
 * Buttons are painted with their own fill: the primary button (OK /
 * YES) gets a blue fill with white text; secondary buttons get a light
 * gray fill with dark text. The focused button is drawn with a 2-px
 * blue border; the hovered one with a light gray fill.
 */
void egui__msgbox_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!ctx || !ctx->msgbox.open) return;
    egui__paint_backdrop(tile, buf, stride);

    GuiRect box, title_r, msg_r;
    GuiRect btns[4] = { { 0, 0, 0, 0 } };
    if (!mb_geom(ctx, &box, &title_r, &msg_r, btns)) return;
    GuiRect bclip;
    if (!egui__rect_intersect(box, tile, &bclip)) return;

    GuiColor bg = EGUI_COL(0xFF, 0xFF, 0xFF);
    GuiColor bd = EGUI_COL(0xCB, 0xD5, 0xE1);
    GuiColor fg = EGUI_COL(0x0F, 0x17, 0x2A);
    GuiColor sub_fg = EGUI_COL(0x33, 0x41, 0x55);
    GuiColor div_c = EGUI_COL(0xE2, 0xE8, 0xF0);
    GuiColor pri_bg = EGUI_COL(0x25, 0x63, 0xEB);
    GuiColor sec_bg = EGUI_COL(0xF1, 0xF5, 0xF9);
    GuiColor hov_bg = EGUI_COL(0xE2, 0xE8, 0xF0);
    uint8_t fs = EGUI_DESKTOP ? 13u : 12u;

    egui_draw_rrect(buf, stride, &tile, &bclip, box, 8u, bg);
    egui_draw_rrect_border(buf, stride, &tile, &bclip, box, 8u, 1u, bd);

    if (ctx->msgbox.title && ctx->msgbox.title[0]) {
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, title_r, ctx->msgbox.title,
                               (uint8_t)(fs + 1u), fg, TEXT_ALIGN_LEFT);
    }
    int16_t dy = (int16_t)(title_r.y2 + 3);
    egui_draw_rect(buf, stride, &tile, &bclip,
                   (GuiRect) { (int16_t)(box.x1 + 10), dy, (int16_t)(box.x2 - 10), dy }, div_c);

    if (ctx->msgbox.message && ctx->msgbox.message[0]) {
        egui_paint_str_wrapped(ctx, buf, stride, &tile, &bclip, msg_r, ctx->msgbox.message,
                               fs, sub_fg, TEXT_ALIGN_LEFT);
    }

    uint8_t btn_cnt = ctx->msgbox.btn_count > 4u ? 4u : ctx->msgbox.btn_count;
    for (uint8_t i = 0u; i < btn_cnt; i++) {
        uint8_t bid = ctx->msgbox.btn_ids[i];
        bool is_pri = (bid == EGUI_MSGBOX_OK || bid == EGUI_MSGBOX_YES);
        bool is_foc = (ctx->msgbox.focus_btn == i);
        bool is_hov = (ctx->msgbox.hover_btn == (int8_t)i);
        GuiColor bfill = is_pri ? pri_bg : (is_hov ? hov_bg : sec_bg);
        GuiColor bbd = is_foc ? EGUI_COL(0x1E, 0x40, 0xAF) : (is_pri ? pri_bg : bd);
        GuiColor bfg = is_pri ? EGUI_COLOR_WHITE : fg;
        egui_draw_rrect(buf, stride, &tile, &bclip, btns[i], 6u, bfill);
        egui_draw_rrect_border(buf, stride, &tile, &bclip, btns[i], 6u, is_foc ? 2u : 1u, bbd);
        egui_paint_str_in_rect(ctx, buf, stride, &tile, &bclip, btns[i], mb_btn_label(bid),
                               fs, bfg, TEXT_ALIGN_CENTER);
    }
}

/* ============================================================ File Dialog Hook */

/*
 * Install (or clear, with 0) the platform file-dialog handler. The
 * handler is invoked by egui_open_file_dialog() to run the native dialog
 * and fill out_path.
 */
void egui_set_file_dialog_handler(GuiCtx *ctx, GuiFileDialogFn handler, void *user)
{
    if (!ctx) return;
    ctx->file_dialog_fn = handler;
    ctx->file_dialog_user = user;
}

/*
 * Run a native file dialog through the installed handler.
 *
 * @param opts   options (title, filter, initial dir, ...).
 * @param out_path  NUL-terminated destination, out_cap bytes.
 * @param out_cap  capacity of out_path.
 * @return true when the user picked a file; false when cancelled or no
 *         handler is installed. out_path is always NUL-terminated; on
 *         failure it is emptied.
 */
bool egui_open_file_dialog(GuiCtx *ctx, const GuiFileDialogOpts *opts,
                           char *out_path, uint16_t out_cap)
{
    if (!out_path || out_cap == 0u) return false;
    out_path[0] = '\0';
    if (!ctx || !opts || !ctx->file_dialog_fn) return false;
    bool ok = ctx->file_dialog_fn(opts, out_path, out_cap, ctx->file_dialog_user);
    out_path[out_cap - 1u] = '\0';
    if (!ok) out_path[0] = '\0';
    return ok;
}

/* ============================================================ Lifecycle */

/*
 * Initialize every rich-text / message-box / file-dialog field on ctx.
 * Called from the top-level init; safe to re-call.
 */
void egui__richtext_init(GuiCtx *ctx)
{
#if EGUI_USE_RICHTEXT
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) rt_reset(&ctx->richtexts[i]);
#endif
    ctx->msgbox.open = false;
    ctx->msgbox.title = (const char *)0;
    ctx->msgbox.message = (const char *)0;
    ctx->msgbox.buttons = 0u;
    ctx->msgbox.btn_count = 0u;
    ctx->msgbox.focus_btn = 0u;
    ctx->msgbox.hover_btn = -1;
    ctx->msgbox.press_btn = -1;
    ctx->msgbox.on_result = (void (*)(uint8_t, void *))0;
    ctx->file_dialog_fn = (GuiFileDialogFn)0;
    ctx->file_dialog_user = (void *)0;
}

/*
 * Release every rich-text slot bound to node idx. Other slots are left
 * alone; the message-box and file-dialog state are context-wide and are
 * not touched here.
 */
void egui__richtext_free(GuiCtx *ctx, GuiIdx idx)
{
#if EGUI_USE_RICHTEXT
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) {
        if (ctx->richtexts[i].node == idx) rt_reset(&ctx->richtexts[i]);
    }
#else
    (void)ctx;
    (void)idx;
#endif
}
