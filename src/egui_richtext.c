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
#include "egui_internal.h"

/*
 * Resolve one of two color representations to the active GuiColor type.
 *
 * 32-bit builds (EGUI_COLOR_DEPTH == 32) keep the ARGB value verbatim;
 * 16-bit builds use the pre-computed RGB565 approximation.
 * Callers pass BOTH forms so a single color literal works at either
 * compile-time depth.
 *
 * @param argb   0xAARRGGBB value used in 32-bit color mode.
 * @param rgb565 0xRRRGGGBB-approximation used in 16-bit color mode.
 * @return the matching GuiColor value.
 */
static GuiColor rt_col(uint32_t argb, uint16_t rgb565)
{
#if EGUI_COLOR_DEPTH == 32
    (void)rgb565;
    return (GuiColor)argb;
#else
    (void)argb;
    return (GuiColor)rgb565;
#endif
}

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
    s->hover_link_id = -1;
    s->on_link = (void (*)(GuiIdx, uint16_t, void *))0;
}

/*
 * Find the rich-text slot bound to node idx.
 *
 * @param ctx  context; the node must be alive and tagged TAG_RICHTEXT.
 * @param idx  node index.
 * @return pointer into ctx->richtexts[], or 0 when unbound.
 */
static GuiRichTextSlot *find_rt(GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_RICHTEXT) {
        return (GuiRichTextSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) {
        if (ctx->richtexts[i].node == idx) return &ctx->richtexts[i];
    }
    return (GuiRichTextSlot *)0;
}

/*
 * Const variant of find_rt() for read-only callers (measure, paint,
 * hit tests). Same liveness/tag checks, returns a const pointer.
 */
static const GuiRichTextSlot *find_rt_c(const GuiCtx *ctx, GuiIdx idx)
{
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_RICHTEXT) {
        return (const GuiRichTextSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) {
        if (ctx->richtexts[i].node == idx) return &ctx->richtexts[i];
    }
    return (const GuiRichTextSlot *)0;
}

/*
 * Find or lazily allocate the rich-text slot for node idx, resetting it to
 * the unbound state first.
 *
 * @return pointer to the slot, or 0 when the node is not an alive
 *         TAG_RICHTEXT or the slot table (EGUI_MAX_RICHTEXTS) is full.
 */
static GuiRichTextSlot *ensure_rt(GuiCtx *ctx, GuiIdx idx)
{
    GuiRichTextSlot *s = find_rt(ctx, idx);
    if (s) return s;
    if (!egui__node_alive(ctx, idx) || ctx->nodes[idx].tag != TAG_RICHTEXT) {
        return (GuiRichTextSlot *)0;
    }
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) {
        if (ctx->richtexts[i].node == EGUI_NULL_IDX) {
            rt_reset(&ctx->richtexts[i]);
            ctx->richtexts[i].node = idx;
            return &ctx->richtexts[i];
        }
    }
    return (GuiRichTextSlot *)0;
}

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
    RT_WALK_HIT = 2
} RtWalkMode;

/*
 * Emit one contiguous text chunk (str[0..byte_len]) that the walker has
 * already positioned at (sx+cur_x, sy+cur_y).
 *
 * Colors:
 *  - EGUI_RICH_HAS_COLOR: use sp->color.
 *  - Links without a color: hover link is highlighted, otherwise blue.
 *  - Everything else: base_fg.
 *
 * Bold is faked by re-painting the chunk one pixel to the right; the extra
 * pixel is folded into chunk_w for the underline rect. Underline is drawn
 * 2 px above the bottom of the line (or on hover for links).
 *
 * No-op when the chunk is empty, zero-width, or fully outside clip.
 *
 * @param ctx  context (font metrics via egui__cp_width / egui__paint_str_at).
 * @param buf  destination framebuffer.
 * @param stride  pixels per row of buf.
 * @param tile  visible region of buf.
 * @param clip  additional clip on top of tile.
 * @param sp    span owning this chunk (color/flags source).
 * @param sx/sy  span block origin; cur_x/cur_y are offsets within it.
 * @param str   UTF-8 text to paint.
 * @param byte_len  length of str in bytes.
 * @param chunk_w  total width the chunk should occupy (includes bold extra).
 * @param lh     line height in px.
 * @param font_size  glyph size in px.
 * @param base_fg  fallback foreground for spans without EGUI_RICH_HAS_COLOR.
 * @param hover_link_id  the span's link_id when it is currently hovered, else -1.
 */
static void rt_paint_chunk_direct(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip,
                                  const GuiRichSpan *sp, int16_t sx, int16_t sy,
                                  int16_t cur_x, int16_t cur_y, const char *str,
                                  uint16_t byte_len, int16_t chunk_w, int16_t lh,
                                  uint8_t font_size, GuiColor base_fg, int32_t hover_link_id)
{
    if (byte_len == 0u || chunk_w <= 0) return;
    int16_t x1 = (int16_t)(sx + cur_x);
    int16_t y1 = (int16_t)(sy + cur_y);
    int16_t bold_extra = (sp->flags & EGUI_RICH_BOLD) ? 1 : 0;
    int16_t x2 = (int16_t)(x1 + chunk_w + bold_extra - 1);
    int16_t y2 = (int16_t)(y1 + lh - 1);
    if (y2 < clip->y1 || y1 > clip->y2 || x2 < clip->x1 || x1 > clip->x2) return;

    // Resolve the foreground color.
    bool is_link = (sp->flags & EGUI_RICH_LINK) != 0u;
    bool is_hov_link = is_link && (hover_link_id == (int32_t)sp->link_id);
    GuiColor fg = base_fg;
    if (sp->flags & EGUI_RICH_HAS_COLOR) {
        fg = sp->color;
    } else if (is_link) {
        fg = is_hov_link ? rt_col(0xFF1D4ED8u, 0x1A7Bu) : rt_col(0xFF2563EBu, 0x231Du);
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
        if (bold_extra) {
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
}

/*
 * Single-pass layout / paint / hit-test of a rich-text block.
 *
 * The walk emits every visible chunk in order. In RT_WALK_HIT mode it
 * returns early the moment a link chunk contains the probe point and
 * writes the link id to out_hit_link. In all modes it fills out_w /
 * out_h with the total block size (w = max line width, h = num lines *
 * line height).
 *
 * Line breaking: a soft wrap happens at a space when the next word would
 * overflow max_w; hard newlines (sp->flags & EGUI_RICH_NEWLINE and
 * embedded '\n') always wrap. A word wider than max_w is broken per
 * codepoint instead of being pushed whole onto the next line.
 *
 * @param ctx       context.
 * @param s         slot (may be 0; produces empty output with height lh).
 * @param font_size glyph size in px.
 * @param sx/sy     origin of the first line.
 * @param max_w     wrap width in px; <= 0 disables wrapping.
 * @param mode      RT_WALK_MEASURE / RT_WALK_PAINT / RT_WALK_HIT.
 * @param buf/stride/tile/clip  paint destination (PAINT mode only).
 * @param base_fg   fallback foreground for spans without EGUI_RICH_HAS_COLOR.
 * @param hx/hy     probe point (HIT mode only), relative to the node.
 * @param out_w     total width in px.
 * @param out_h     total height in px.
 * @param out_hit_link  the link id under the probe point, or -1.
 */
static void rt_walk(const GuiCtx *ctx, const GuiRichTextSlot *s, uint8_t font_size,
                    int16_t sx, int16_t sy, int16_t max_w, RtWalkMode mode,
                    GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    GuiColor base_fg, int16_t hx, int16_t hy,
                    int16_t *out_w, int16_t *out_h, int32_t *out_hit_link)
{
    if (out_hit_link) *out_hit_link = -1;
    int16_t lh = egui_font_line_height(ctx, font_size);
    if (lh <= 0) lh = 12;
    int16_t line_step = (int16_t)(lh + 3);
    int32_t cur_x = 0, cur_y = 0, max_line_w = 0;
    bool has_content = false;

    if (!s || !s->spans || s->count == 0u) {
        if (out_w) *out_w = 0;
        if (out_h) *out_h = lh;
        return;
    }

    for (uint16_t si = 0u; si < s->count; si++) {
        const GuiRichSpan *sp = &s->spans[si];
        uint8_t sp_fs = (sp->flags & EGUI_RICH_MONO) ? (uint8_t)(font_size | EGUI_FONT_MONO) : font_size;
        if ((sp->flags & EGUI_RICH_NEWLINE) != 0u && (cur_x > 0 || si > 0u)) {
            if (cur_x > max_line_w) max_line_w = cur_x;
            cur_x = 0;
            cur_y += line_step;
        }
        const char *p = sp->text;
        if (!p) continue;
        while (*p) {
            has_content = true;
            if (*p == '\n') {
                if (cur_x > max_line_w) max_line_w = cur_x;
                cur_x = 0;
                cur_y += line_step;
                p++;
                continue;
            }
            if (*p == ' ') {
                uint16_t clen = 0u;
                int16_t sw = egui__cp_width(ctx, p, &clen, sp_fs);
                if (clen == 0u) clen = 1u;
                if (max_w > 0 && cur_x > 0 && cur_x + sw > max_w) {
                    if (cur_x > max_line_w) max_line_w = cur_x;
                    cur_x = 0;
                    cur_y += line_step;
                    p += clen;
                    continue;
                }
                if (mode == RT_WALK_HIT && (sp->flags & EGUI_RICH_LINK) != 0u) {
                    int16_t x1 = (int16_t)(sx + cur_x);
                    int16_t y1 = (int16_t)(sy + cur_y);
                    if (hx >= x1 && hx < x1 + sw && hy >= y1 && hy < y1 + lh) {
                        if (out_hit_link) *out_hit_link = (int32_t)sp->link_id;
                        return;
                    }
                } else if (mode == RT_WALK_PAINT) {
                    rt_paint_chunk_direct(ctx, buf, stride, tile, clip, sp, sx, sy,
                                          (int16_t)cur_x, (int16_t)cur_y, p, clen, sw, lh,
                                          sp_fs, base_fg, s->hover_link_id);
                }
                cur_x += sw;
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
                ww += cw;
                w_bytes = (uint16_t)(w_bytes + clen);
            }
            if (sp->flags & EGUI_RICH_BOLD) ww += 1;

            if (max_w > 0 && cur_x > 0 && cur_x + ww > max_w) {
                if (cur_x > max_line_w) max_line_w = cur_x;
                cur_x = 0;
                cur_y += line_step;
            }

            if (max_w <= 0 || cur_x + ww <= max_w) {
                int16_t draw_w = (int16_t)(ww > 32767 ? 32767 : ww);
                if (mode == RT_WALK_HIT && (sp->flags & EGUI_RICH_LINK) != 0u) {
                    int16_t x1 = (int16_t)(sx + cur_x);
                    int16_t y1 = (int16_t)(sy + cur_y);
                    if (hx >= x1 && hx < x1 + draw_w && hy >= y1 && hy < y1 + lh) {
                        if (out_hit_link) *out_hit_link = (int32_t)sp->link_id;
                        return;
                    }
                } else if (mode == RT_WALK_PAINT) {
                    int16_t text_w = (sp->flags & EGUI_RICH_BOLD) ? (int16_t)(draw_w - 1) : draw_w;
                    rt_paint_chunk_direct(ctx, buf, stride, tile, clip, sp, sx, sy,
                                          (int16_t)cur_x, (int16_t)cur_y, w_start, w_bytes, text_w,
                                          lh, sp_fs, base_fg, s->hover_link_id);
                }
                cur_x += ww;
                p += w_bytes;
            } else {
                /* word exceeds max_w: break per codepoint */
                uint16_t pos = 0u;
                while (pos < w_bytes) {
                    uint16_t clen = 0u;
                    int16_t cw = egui__cp_width(ctx, w_start + pos, &clen, sp_fs);
                    if (clen == 0u) clen = 1u;
                    if (max_w > 0 && cur_x > 0 && cur_x + cw > max_w) {
                        if (cur_x > max_line_w) max_line_w = cur_x;
                        cur_x = 0;
                        cur_y += line_step;
                    }
                    if (mode == RT_WALK_HIT && (sp->flags & EGUI_RICH_LINK) != 0u) {
                        int16_t x1 = (int16_t)(sx + cur_x);
                        int16_t y1 = (int16_t)(sy + cur_y);
                        if (hx >= x1 && hx < x1 + cw && hy >= y1 && hy < y1 + lh) {
                            if (out_hit_link) *out_hit_link = (int32_t)sp->link_id;
                            return;
                        }
                    } else if (mode == RT_WALK_PAINT) {
                        rt_paint_chunk_direct(ctx, buf, stride, tile, clip, sp, sx, sy,
                                              (int16_t)cur_x, (int16_t)cur_y, w_start + pos, clen,
                                              cw, lh, sp_fs, base_fg, s->hover_link_id);
                    }
                    cur_x += cw;
                    pos = (uint16_t)(pos + clen);
                }
                p += w_bytes;
            }
        }
    }

    if (cur_x > max_line_w) max_line_w = cur_x;
    int32_t total_h = has_content ? (cur_y + lh) : lh;
    if (max_line_w > 32767) max_line_w = 32767;
    if (total_h > 32767) total_h = 32767;
    if (out_w) *out_w = (int16_t)max_line_w;
    if (out_h) *out_h = (int16_t)total_h;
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
    egui_request_relayout(ctx);
    egui_invalidate_node(ctx, idx);
    return true;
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
            EGUI_COLOR_BLACK, x, y, (int16_t *)0, (int16_t *)0, &hit_id);
    return hit_id;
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
            EGUI_COLOR_BLACK, 0, 0, &mw, &mh, (int32_t *)0);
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
                           : rt_col(0xFF0F172Au, 0x0841u);
    GuiRect inner = { (int16_t)(n->x + inset), (int16_t)(n->y + inset),
                      (int16_t)(n->x + n->w - 1 - inset), (int16_t)(n->y + n->h - 1 - inset) };
    GuiRect iclip;
    if (!egui__rect_intersect(inner, *clip, &iclip)) return;

    rt_walk(ctx, s, st->font_size, inner.x1, inner.y1, max_w, RT_WALK_PAINT,
            buf, stride, tile, &iclip, base_fg, 0, 0,
            (int16_t *)0, (int16_t *)0, (int32_t *)0);
}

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
    int16_t btn_h = EGUI_DESKTOP ? 28 : 22;
    int16_t box_h = (int16_t)(pad * 2 + hdr_h + 8 + mh + 12 + btn_h);
    if (box_h > sh - 20) box_h = (int16_t)(sh - 20);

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
    if (egui_menu_is_open(ctx)) egui_menu_close(ctx);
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
    GuiRect btns[4];
    if (!mb_geom(ctx, &box, &title_r, &msg_r, btns)) return;
    GuiRect bclip;
    if (!egui__rect_intersect(box, tile, &bclip)) return;

    GuiColor bg = rt_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor bd = rt_col(0xFFCBD5E1u, 0xCE79u);
    GuiColor fg = rt_col(0xFF0F172Au, 0x0841u);
    GuiColor sub_fg = rt_col(0xFF334155u, 0x3186u);
    GuiColor div_c = rt_col(0xFFE2E8F0u, 0xE73Cu);
    GuiColor pri_bg = rt_col(0xFF2563EBu, 0x231Du);
    GuiColor sec_bg = rt_col(0xFFF1F5F9u, 0xF7BEu);
    GuiColor hov_bg = rt_col(0xFFE2E8F0u, 0xE73Cu);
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

    for (uint8_t i = 0u; i < ctx->msgbox.btn_count; i++) {
        uint8_t bid = ctx->msgbox.btn_ids[i];
        bool is_pri = (bid == EGUI_MSGBOX_OK || bid == EGUI_MSGBOX_YES);
        bool is_foc = (ctx->msgbox.focus_btn == i);
        bool is_hov = (ctx->msgbox.hover_btn == (int8_t)i);
        GuiColor bfill = is_pri ? pri_bg : (is_hov ? hov_bg : sec_bg);
        GuiColor bbd = is_foc ? rt_col(0xFF1E40AFu, 0x1236u) : (is_pri ? pri_bg : bd);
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
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) rt_reset(&ctx->richtexts[i]);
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
    for (uint16_t i = 0u; i < EGUI_MAX_RICHTEXTS; i++) {
        if (ctx->richtexts[i].node == idx) rt_reset(&ctx->richtexts[i]);
    }
}
