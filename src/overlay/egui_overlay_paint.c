/*
 * egui_overlay_paint.c - menu, menubar, modal backdrop/overlay, tooltip,
 *                        and toast painters.
 */
#include "core/egui_internal.h"

#if EGUI_USE_MENU

/*
 * paint_menu - render every open menu level (menubar drop-downs, including
 * nested submenus up to the max submenu depth).
 *
 * ctx: context; the open menu stack lives in ctx->menu.
 * tile: tile being rendered; every rect is intersected with the tile.
 * buf, stride: tile buffer and row pitch.
 *
 * Per level: the frame is a rounded (r=8) near-white box with a 1 px grey
 * edge.  Rows are 26 px (desktop) / 20 px otherwise; separators are 9 px.
 * Gutter L widens to 22 px when any item is checkable, gutter R to 18 px
 * when any item has a submenu.  A row highlights (rounded, light blue) when
 * hovered or when it is the open submenu's parent; a checked item gets a
 * 2-segment check mark, a shortcut is right-aligned at 12 px in the muted
 * color, the label is left-aligned at 13 px (muted when disabled), and a
 * submenu gets a ">" chevron drawn with two 1 px segments.
 */
void egui__menu_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    uint8_t depth = egui_menu_depth(ctx);
    if (depth == 0u) return;

    GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFAFFFFFFu : EGUI_COLOR_WHITE);
    GuiColor edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFCBD5E1u : 0x8C71u);
    GuiColor fg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : EGUI_COLOR_BLACK);
    GuiColor muted = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF94A3B8u : 0x8410u);
    GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor hi_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor sep_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);

    for (uint8_t lv = 0u; lv < depth; lv++) {
        GuiRect mr;
        if (!egui_menu_level_rect(ctx, lv, &mr)) continue;
        GuiRect mclip;
        if (!egui__rect_intersect(mr, tile, &mclip)) continue;

        const GuiMenuItem *items = (lv == 0u) ? ctx->menu.items : ctx->menu.sub[lv - 1u].items;
        uint16_t count = (lv == 0u) ? ctx->menu.count : ctx->menu.sub[lv - 1u].count;
        int16_t hover_item = (lv == 0u) ? ctx->menu.hover_item : ctx->menu.sub[lv - 1u].hover_item;
        uint16_t sc = (lv == 0u) ? ctx->menu.scroll_item : ctx->menu.sub[lv - 1u].scroll_item;
        if (!items || count == 0u) continue;
        if (sc >= count) sc = 0u;

        bool any_check = false;
        bool any_sub = false;
        int32_t total_h = 0;
        for (uint16_t i = 0u; i < count; i++) {
            total_h += (items[i].flags & EGUI_MENU_SEPARATOR) ? 9 : EGUI_LAYOUT_ROW_H;
            if (items[i].flags & EGUI_MENU_CHECKED) any_check = true;
            if (items[i].submenu && items[i].submenu_count > 0u) any_sub = true;
        }
        int32_t inner_h = (int32_t)mr.y2 - mr.y1 + 1 - 8;
        bool has_sb = (total_h > inner_h && inner_h > 0);
        int16_t right_pad = has_sb ? 8 : 4;
        int16_t gutter_l = any_check ? 22 : 10;
        int16_t gutter_r = any_sub ? 18 : 10;

        egui__draw_box_with_border(buf, stride, &tile, &mclip, mr, 8, bg, true, 1, edge);

        int16_t cy = (int16_t)(mr.y1 + 4);
        int16_t y_lim = (int16_t)(mr.y2 - 3);
        uint16_t drawn = 0u;
        for (uint16_t i = sc; i < count; i++) {
            const GuiMenuItem *it = &items[i];
            bool is_sep = (it->flags & EGUI_MENU_SEPARATOR) != 0u;
            int16_t ih = is_sep ? 9 : EGUI_LAYOUT_ROW_H;
            if (cy >= y_lim) break;
            int16_t row_y2 = (int16_t)(cy + ih - 1);
            if (row_y2 > y_lim) break;
            GuiRect row = { (int16_t)(mr.x1 + 4), cy, (int16_t)(mr.x2 - right_pad), row_y2 };
            cy = (int16_t)(cy + ih);
            drawn++;
            GuiRect rclip;
            if (!egui__rect_intersect(row, mclip, &rclip)) continue;

            if (is_sep) {
                int16_t sy = (int16_t)((row.y1 + row.y2) / 2);
                GuiRect line = { (int16_t)(row.x1 + 6), sy, (int16_t)(row.x2 - 6), sy };
                egui_draw_rect(buf, stride, &tile, &rclip, line, sep_c);
                continue;
            }
            bool disabled = (it->flags & EGUI_MENU_DISABLED) != 0u;
            bool sub_parent = ((uint8_t)(lv + 1u) < depth && ctx->menu.sub[lv].parent_item == i);
            if (!disabled && ((int16_t)i == hover_item || sub_parent)) {
                egui__draw_box_with_border(buf, stride, &tile, &rclip, row, 4, hi_c, true, 0, hi_c);
            }
            if ((it->flags & EGUI_MENU_CHECKED) != 0u) {
                int16_t mid_y = (int16_t)((row.y1 + row.y2) / 2);
                int16_t cx0 = (int16_t)(row.x1 + 6);
                GuiColor cc = disabled ? muted : accent;
                egui_draw_line(buf, stride, &tile, &rclip, cx0, mid_y,
                               (int16_t)(cx0 + 3), (int16_t)(mid_y + 3), 1, cc);
                egui_draw_line(buf, stride, &tile, &rclip, (int16_t)(cx0 + 3),
                               (int16_t)(mid_y + 3), (int16_t)(cx0 + 8), (int16_t)(mid_y - 3), 1,
                               cc);
            }
            int16_t sc_w = 0;
            if (it->shortcut && it->shortcut[0]) {
                int16_t dummy_h = 0;
                egui_measure_text(ctx, it->shortcut, 12, &sc_w, &dummy_h);
                GuiRect sb = { (int16_t)(row.x2 - gutter_r - sc_w), row.y1,
                               (int16_t)(row.x2 - gutter_r), row.y2 };
                if (sb.x1 > row.x1 + gutter_l && sb.x1 <= sb.x2) {
                    egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, sb, it->shortcut,
                                           12, muted, TEXT_ALIGN_RIGHT);
                }
            }
            if (it->label && it->label[0]) {
                int16_t lx2 = (int16_t)(row.x2 - gutter_r - (sc_w > 0 ? sc_w + 8 : 0));
                GuiRect tb = { (int16_t)(row.x1 + gutter_l), row.y1, lx2, row.y2 };
                if (tb.x1 <= tb.x2) {
                    egui_paint_str_in_rect(ctx, buf, stride, &tile, &rclip, tb, it->label,
                                           13, disabled ? muted : fg, TEXT_ALIGN_LEFT);
                }
            }
            if (it->submenu && it->submenu_count > 0u) {
                int16_t mid_y = (int16_t)((row.y1 + row.y2) / 2);
                int16_t ax = (int16_t)(row.x2 - 11);
                GuiColor ac = disabled ? muted : fg;
                egui_draw_line(buf, stride, &tile, &rclip, ax, (int16_t)(mid_y - 3),
                               (int16_t)(ax + 3), mid_y, 1, ac);
                egui_draw_line(buf, stride, &tile, &rclip, (int16_t)(ax + 3), mid_y,
                               ax, (int16_t)(mid_y + 3), 1, ac);
            }
        }
        if (has_sb && count > drawn) {
            int16_t tr_x1 = (int16_t)(mr.x2 - 5);
            int16_t tr_y1 = (int16_t)(mr.y1 + 4);
            int16_t tr_y2 = (int16_t)(mr.y2 - 4);
            int32_t tr_h = (int32_t)tr_y2 - tr_y1 + 1;
            if (tr_h > 8) {
                int32_t th_h = (tr_h * inner_h) / total_h;
                if (th_h < 8) th_h = 8;
                int32_t sum_b = 0;
                uint16_t max_sc_u = count;
                while (max_sc_u > 0u) {
                    int16_t ih_b = (items[max_sc_u - 1u].flags & EGUI_MENU_SEPARATOR)
                                       ? 9
                                       : EGUI_LAYOUT_ROW_H;
                    if (sum_b + ih_b > inner_h && max_sc_u < count) break;
                    sum_b += ih_b;
                    max_sc_u--;
                }
                int32_t max_sc = (int32_t)max_sc_u;
                if (max_sc < 1) max_sc = 1;
                int32_t sc_c = (int32_t)sc;
                if (sc_c > max_sc) sc_c = max_sc;
                int32_t th_y1 = tr_y1 + ((tr_h - th_h) * sc_c) / max_sc;
                GuiRect thumb = { tr_x1, (int16_t)th_y1, (int16_t)(tr_x1 + 2),
                                  (int16_t)(th_y1 + th_h - 1) };
                egui_draw_rect(buf, stride, &tile, &mclip, thumb, muted);
            }
        }
    }
}

/*
 * paint_menubar - render a menubar node: the bar itself and its top-level
 * entries (the open dropdowns are drawn separately by paint_menu).
 *
 * ctx, idx: context and the owning menubar node index (for the menubar
 *      slot lookup).
 * buf, stride, tile, clip, n, st: as paint_image.
 *
 * Layout: bar background (default light 0xFFF8FAFC/0xF7BE) + border; when
 * there is no border a 1 px bottom line (the default edge color) is drawn
 * instead.  Each entry (egui_menubar_item_rect) highlights with a rounded
 * light-blue when open (ctx->menu open for this menubar) or a grey hover
 * bg when ST_HOVERED + matching hover_idx; labels are centered, accent
 * colored while open, default text color otherwise.
 */
void egui__menubar_paint(const GuiCtx *ctx, GuiIdx idx, GuiColor *buf, int16_t stride,
                         const GuiRect *tile, const GuiRect *clip, const GuiNode *n,
                         const CssComputed *st)
{
    GuiRect nb = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    GuiColor bg = st->has_bg ? st->bg_color
                             : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFF8FAFCu : 0xF7BEu);
    GuiColor edge = st->border_w ? st->border_color
                                 : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
    egui__draw_box_with_border(buf, stride, tile, clip, nb, st->radius, bg, true, st->border_w, edge);
    if (st->border_w == 0) {
        GuiRect line_r = { nb.x1, nb.y2, nb.x2, nb.y2 };
        GuiRect lclip;
        if (egui__rect_intersect(line_r, *clip, &lclip)) {
            egui_draw_rect(buf, stride, tile, &lclip, line_r, edge);
        }
    }

    const GuiMenubarSlot *mb = (const GuiMenubarSlot *)0;
    for (uint16_t i = 0u; i < EGUI_MAX_MENUBARS; i++) {
        if (ctx->menubars[i].node == idx) {
            mb = &ctx->menubars[i];
            break;
        }
    }
    if (!mb || !mb->menus || mb->count == 0u) return;

    GuiColor accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
    GuiColor act_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0x262563EBu : 0xD6BFu);
    GuiColor hov_bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFE2E8F0u : 0xDEFBu);
    GuiColor def_fg = (st->text_color != EGUI_COLOR_WHITE)
                          ? st->text_color
                          : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF0F172Au : 0x0000u);

    for (uint16_t i = 0u; i < mb->count; i++) {
        GuiRect ir;
        if (!egui_menubar_item_rect(ctx, idx, i, &ir)) continue;
        GuiRect iclip;
        if (!egui__rect_intersect(ir, *clip, &iclip)) continue;
        bool is_open = ((int16_t)i == mb->open_idx && egui_menu_is_open(ctx) &&
                        ctx->menu.owner_menubar == idx);
        bool is_hov = ((int16_t)i == mb->hover_idx && (n->state & ST_HOVERED) != 0);
        if (is_open) {
            egui__draw_box_with_border(buf, stride, tile, &iclip, ir, 4, act_bg, true, 0, act_bg);
        } else if (is_hov) {
            egui__draw_box_with_border(buf, stride, tile, &iclip, ir, 4, hov_bg, true, 0, hov_bg);
        }
        if (mb->menus[i].label && mb->menus[i].label[0]) {
            egui_paint_str_in_rect(ctx, buf, stride, tile, &iclip, ir, mb->menus[i].label,
                                   st->font_size, is_open ? accent : def_fg, TEXT_ALIGN_CENTER);
        }
    }
}

#endif /* EGUI_USE_MENU */

/*
 * egui__paint_backdrop - fill a tile with the modal/dim backdrop.
 *
 * tile: tile being rendered (the fill spans the whole tile in local coords).
 * buf, stride: tile buffer and row pitch.
 *
 * 32-bit: blends 0x780F172A (dark blue-grey, ~47% alpha) over the whole
 * tile.  16-bit: writes an opaque dark pixel row by row (the depth has no
 * alpha channel).
 */
void egui__paint_backdrop(GuiRect tile, GuiColor *buf, int16_t stride)
{
#if EGUI_COLOR_DEPTH == 32
    egui_draw_rect(buf, stride, &tile, &tile, tile, 0x780F172Au);
#else
#if EGUI_DESKTOP
    if (egui__gpu_backend() || egui__dpi_active()) {
        egui_draw_rect(buf, stride, &tile, &tile, tile, EGUI_COLOR_BLACK);
        return;
    }
#endif
    if (!buf || stride <= 0 || tile.x1 > tile.x2 || tile.y1 > tile.y2) return;
    int32_t tw = (int32_t)tile.x2 - (int32_t)tile.x1 + 1;
    int32_t th = (int32_t)tile.y2 - (int32_t)tile.y1 + 1;
    if (tw > stride) tw = stride;
    for (int32_t y = 0; y < th; y++) {
        GuiColor *row = buf + y * (int32_t)stride;
        for (int32_t x = 0; x < tw; x++) row[x] = (uint16_t)((row[x] >> 1) & 0x7BEFu);
    }
#endif
}

/*
 * paint_modal_overlay - paint a modal dialog's backdrop and the dialog node
 * itself, for a tile.
 *
 * ctx: context; the modal state (open flag + dialog node) lives in
 *      ctx->modal.
 * tile: tile being rendered; the dialog is painted against the whole tile as
 *      its clip (the tile itself provides the windowing).
 * buf, stride: tile buffer and row pitch.
 *
 * No-op when no modal is open.  The dialog node is painted with the tile as
 * clip_bounds so its own content clips correctly; the backdrop goes under
 * it.
 */
void egui__modal_overlay_paint(GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_modal_is_open(ctx)) return;
    uint8_t d = ctx->modal_depth;
    if (d > (uint8_t)EGUI_MODAL_MAX_DEPTH) d = (uint8_t)EGUI_MODAL_MAX_DEPTH;
    for (uint8_t i = 0u; i < d; i++) {
        GuiIdx m = ctx->modal_stack[i].node;
        if (!egui__node_alive(ctx, m) || ctx->nodes[m].tag != TAG_MODAL) continue;
        egui__paint_backdrop(tile, buf, stride);
        const GuiNode *mn = &ctx->nodes[m];
        if (mn->w > 0 && mn->h > 0) {
            CssComputed mst;
            egui_resolve_style(ctx, mn, &mst);
            uint8_t el = mst.elevation > 0u ? mst.elevation : 3u;
            GuiRect mr = { mn->x, mn->y, (int16_t)(mn->x + mn->w - 1), (int16_t)(mn->y + mn->h - 1) };
            egui_draw_shadow_rrect(buf, stride, &tile, &tile, mr, mst.radius, el);
        }
        egui__paint_node(ctx, m, tile, tile, buf, stride);
    }
}

/*
 * paint_tooltip - paint the active tooltip for a tile.
 *
 * ctx: context; egui_tooltip_rect gives the tooltip box (false when none),
 *      egui_get_tooltip the text of ctx->tooltip_node.
 * tile: tile being rendered; the tooltip box is intersected with it.
 * buf, stride: tile buffer and row pitch.
 *
 * The tooltip is a dark rounded box (0xF20F172A, 1 px 0xFF334155 edge) with
 * the text white, 12 px, wrapped, 8/5 px inset.
 */
void egui__tooltip_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    GuiRect tr;
    if (!egui_tooltip_rect(ctx, &tr)) return;
    GuiRect tclip;
    if (!egui__rect_intersect(tr, tile, &tclip)) return;
    const char *txt = egui_get_tooltip(ctx, ctx->tooltip_node);
    if (!txt || !txt[0]) return;

    GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xF20F172Au : 0x1082u);
    GuiColor edge = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF334155u : 0x4228u);
    egui__draw_box_with_border(buf, stride, &tile, &tclip, tr, 6, bg, true, 1, edge);
    GuiRect tb = { (int16_t)(tr.x1 + 8), (int16_t)(tr.y1 + 5),
                   (int16_t)(tr.x2 - 8), (int16_t)(tr.y2 - 5) };
    egui_paint_str_wrapped(ctx, buf, stride, &tile, &tclip, tb, txt, 12,
                           EGUI_COLOR_WHITE, TEXT_ALIGN_LEFT);
}

/*
 * paint_toast - paint the active toast notification for a tile.
 *
 * ctx: context; egui_toast_rect gives the toast box (false when none).
 * tile: tile being rendered; the toast is intersected with it.
 * buf, stride: tile buffer and row pitch.
 *
 * The toast is a dark rounded box (0xF21E293B, 8 px radius) whose 1 px edge
 * is the kind's accent color (success/warn/error/info); a 3 px rounded
 * accent bar runs down the left edge, and the message text is white, 13 px,
 * wrapped, left-aligned with 16/8 px inset.
 */
void egui__toast_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    uint8_t n_toasts = egui_toast_count(ctx);
    for (uint8_t idx = 0u; idx < n_toasts; idx++) {
        GuiRect tr;
        if (!egui_toast_rect_at(ctx, idx, &tr)) continue;
        GuiRect tclip;
        if (!egui__rect_intersect(tr, tile, &tclip)) continue;
        const GuiToastState *t = &ctx->toasts[idx];

        GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xF21E293Bu : 0x18E4u);
        GuiColor accent;
        switch ((GuiToastKind)t->kind) {
        case EGUI_TOAST_SUCCESS: accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF16A34Au : 0x1509u); break;
        case EGUI_TOAST_WARN:    accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFD97706u : 0xDBAAu); break;
        case EGUI_TOAST_ERROR:   accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFFDC2626u : 0xD924u); break;
        case EGUI_TOAST_INFO:
        default:                 accent = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF38BDF8u : 0x3DFEu); break;
        }
        GuiColor fg = EGUI_COLOR_WHITE;
#if EGUI_COLOR_DEPTH == 32
        uint32_t fade_a = 255u;
        if (t->elapsed_ms < 160u) {
            fade_a = 64u + ((uint32_t)t->elapsed_ms * 191u) / 160u;
        } else if (t->remaining_ms > 0u && t->remaining_ms < 220u) {
            fade_a = (t->remaining_ms * 255u) / 220u;
        }
        if (fade_a < 255u) {
            uint32_t ba = (((bg >> 24) & 0xFFu) * fade_a) / 255u;
            bg = (bg & 0x00FFFFFFu) | (ba << 24);
            accent = (accent & 0x00FFFFFFu) | (fade_a << 24);
            fg = (fg & 0x00FFFFFFu) | (fade_a << 24);
        }
#endif
        egui__draw_box_with_border(buf, stride, &tile, &tclip, tr, 8, bg, true, 1, accent);

        GuiRect bar = { (int16_t)(tr.x1 + 5), (int16_t)(tr.y1 + 6),
                        (int16_t)(tr.x1 + 8), (int16_t)(tr.y2 - 6) };
        GuiRect bclip;
        if (egui__rect_intersect(bar, tclip, &bclip)) {
            egui__draw_box_with_border(buf, stride, &tile, &bclip, bar, 2, accent, true, 0, accent);
        }
        GuiRect tb = { (int16_t)(tr.x1 + 16), (int16_t)(tr.y1 + 8),
                       (int16_t)(tr.x2 - 12), (int16_t)(tr.y2 - 8) };
        egui_paint_str_wrapped(ctx, buf, stride, &tile, &tclip, tb, t->text, 13,
                               fg, TEXT_ALIGN_LEFT);
    }
}

void egui__dnd_paint(const GuiCtx *ctx, GuiRect tile, GuiColor *buf, int16_t stride)
{
    if (!egui_dnd_is_active(ctx)) return;

    if (ctx->dnd.accepted && egui__node_alive(ctx, ctx->dnd.target)) {
        const GuiNode *tn = &ctx->nodes[ctx->dnd.target];
        if (tn->w > 0 && tn->h > 0) {
            GuiRect tr = { tn->x, tn->y, (int16_t)(tn->x + tn->w - 1), (int16_t)(tn->y + tn->h - 1) };
            GuiRect tclip;
            if (egui__rect_intersect(tr, tile, &tclip)) {
                GuiColor drop_c = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF2563EBu : 0x1A7Bu);
                egui_draw_rrect_border(buf, stride, &tile, &tclip, tr, 4u, 2u, drop_c);
            }
        }
    }

    const char *lbl = (ctx->dnd.label[0] != '\0') ? ctx->dnd.label : "...";
    uint8_t fs = EGUI_DESKTOP ? 12u : 11u;
    int16_t tw = 0, th = 0;
    egui_measure_text(ctx, lbl, fs, &tw, &th);
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    if (th < lh) th = lh;
    int16_t pw = (int16_t)(tw + 14);
    int16_t ph = (int16_t)(th + 8);

    int16_t sw = ctx->hal.screen_w > 0 ? ctx->hal.screen_w : 320;
    int16_t sh = ctx->hal.screen_h > 0 ? ctx->hal.screen_h : 240;
    int16_t gx = (int16_t)(ctx->dnd.cur_x + 10);
    int16_t gy = (int16_t)(ctx->dnd.cur_y + 10);
    if (gx + pw > sw) gx = (int16_t)(sw - pw);
    if (gy + ph > sh) gy = (int16_t)(sh - ph);
    if (gx < 0) gx = 0;
    if (gy < 0) gy = 0;

    GuiRect gr = { gx, gy, (int16_t)(gx + pw - 1), (int16_t)(gy + ph - 1) };
    GuiRect gclip;
    if (egui__rect_intersect(gr, tile, &gclip)) {
        GuiColor bg = (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xEA1E293Bu : 0x18E4u);
        GuiColor bd = ctx->dnd.accepted
                          ? (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF38BDF8u : 0x3DFEu)
                          : (GuiColor)(EGUI_COLOR_DEPTH == 32 ? 0xFF64748Bu : 0x63ACu);
        egui__draw_box_with_border(buf, stride, &tile, &gclip, gr, 6, bg, true, 1, bd);
        GuiRect tr = { (int16_t)(gx + 7), (int16_t)(gy + 4),
                       (int16_t)(gr.x2 - 7), (int16_t)(gr.y2 - 4) };
        if (tr.x1 <= tr.x2 && tr.y1 <= tr.y2) {
            egui_paint_str_in_rect(ctx, buf, stride, &tile, &gclip, tr, lbl, fs,
                                   EGUI_COLOR_WHITE, TEXT_ALIGN_LEFT);
        }
    }
}

