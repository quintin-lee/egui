/*
 * egui_docview_blocks.c - unified diff & GFM table block renderers and hit
 *                         testers for TAG_DOCVIEW (pure C11, zero malloc).
 */
#include "widgets/egui_docview_internal.h"

typedef enum {
    DV_DIFF_CTX = 0,
    DV_DIFF_ADD = 1,
    DV_DIFF_DEL = 2,
    DV_DIFF_HUNK = 3,
    DV_DIFF_META = 4
} DvDiffLineKind;

static DvDiffLineKind dv_diff_classify(const char *s, uint32_t len)
{
    if (!s || len == 0u) return DV_DIFF_CTX;
    if (dv_starts_lit(s, len, "@@", 2u)) return DV_DIFF_HUNK;
    if (dv_starts_lit(s, len, "--- ", 4u) || dv_starts_lit(s, len, "+++ ", 4u) ||
        dv_starts_lit(s, len, "diff ", 5u) || dv_starts_lit(s, len, "index ", 6u) ||
        dv_starts_lit(s, len, "new file", 8u) || dv_starts_lit(s, len, "deleted file", 12u)) {
        return DV_DIFF_META;
    }
    if (s[0] == '+') return DV_DIFF_ADD;
    if (s[0] == '-') return DV_DIFF_DEL;
    return DV_DIFF_CTX;
}

static bool dv_diff_parse_hunk(const char *s, uint32_t len, uint32_t *old_ln, uint32_t *new_ln)
{
    if (!dv_starts_lit(s, len, "@@", 2u)) return false;
    uint32_t p = 2u;
    while (p < len && s[p] != '-') p++;
    if (p >= len) return false;
    p++;
    uint32_t ov = 0u;
    bool has_o = false;
    while (p < len && s[p] >= '0' && s[p] <= '9') {
        has_o = true;
        if (ov < 10000000u) ov = ov * 10u + (uint32_t)(s[p] - '0');
        p++;
    }
    while (p < len && s[p] != '+') p++;
    if (p >= len) return false;
    p++;
    uint32_t nv = 0u;
    bool has_n = false;
    while (p < len && s[p] >= '0' && s[p] <= '9') {
        has_n = true;
        if (nv < 10000000u) nv = nv * 10u + (uint32_t)(s[p] - '0');
        p++;
    }
    if (has_o && old_ln) *old_ln = ov;
    if (has_n && new_ln) *new_ln = nv;
    return has_o || has_n;
}

void egui__dv_diff_stats(const char *text, uint32_t len, uint32_t *out_add, uint32_t *out_del)
{
    uint32_t add_c = 0u, del_c = 0u;
    uint32_t pos = 0u;
    while (text && pos < len) {
        uint32_t next = 0u;
        uint32_t le = md_line_end(text, len, pos, &next);
        DvDiffLineKind k = dv_diff_classify(text + pos, le - pos);
        if (k == DV_DIFF_ADD) add_c++;
        else if (k == DV_DIFF_DEL) del_c++;
        pos = next;
    }
    if (out_add) *out_add = add_c;
    if (out_del) *out_del = del_c;
}

int16_t egui__dv_diff_gutter_w(const GuiCtx *ctx, int16_t cw, uint8_t hdr_fs)
{
    if (cw < 80) return 0;
    int32_t dig_w = egui__dv_slice_width(ctx, "0", 0u, 1u, hdr_fs);
    if (dig_w < 5) dig_w = 5;
    int32_t gw = EGUI_DESKTOP ? (dig_w * 7 + 12) : (dig_w * 5 + 8);
    if (gw > cw / 3) gw = cw / 3;
    return dv_clamp_i16(gw);
}

static void dv_paint_num_right(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip,
                               int16_t right_x, int16_t pen_y, uint32_t num,
                               uint8_t fs, GuiColor color)
{
    char nb[16];
    uint32_t nl = dv_fmt_u32(num, nb, (uint32_t)sizeof(nb));
    if (nl == 0u) return;
    int32_t nw = egui__dv_slice_width(ctx, nb, 0u, nl, fs);
    int16_t nx = dv_clamp_i16((int64_t)right_x - nw);
    egui__dv_paint_slice(ctx, buf, stride, tile, clip, nx, pen_y, nb, nl, fs, color, false);
}

DvWalkRes egui__dv_diff_walk(const GuiCtx *ctx, DvWalkMode mode,
                              const char *text, uint32_t tlen,
                              uint8_t code_fs, uint8_t hdr_fs,
                              int16_t cw, bool has_sel,
                              uint32_t sel_a, uint32_t sel_b,
                              GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t card_x1, int64_t y0_64,
                              int16_t hit_x, int64_t hit_y64)
{
    DvWalkRes res;
    memset(&res, 0, sizeof(res));
    int16_t code_lh = egui_font_line_height(ctx, code_fs);
    if (code_lh <= 0) code_lh = 14;
    int16_t hdr_lh = egui_font_line_height(ctx, hdr_fs);
    if (hdr_lh <= 0) hdr_lh = 12;

    int16_t gutter_w = egui__dv_diff_gutter_w(ctx, cw, hdr_fs);
    int16_t pad_x = EGUI_DESKTOP ? 8 : 5;
    int32_t tw_i = (int32_t)cw - 1 - (int32_t)gutter_w - (int32_t)pad_x * 2;
    if (tw_i < 8) tw_i = 8;
    int16_t text_w = dv_clamp_i16(tw_i);
    int16_t text_x0 = dv_clamp_i16((int64_t)card_x1 + gutter_w + pad_x);

    if (!text || tlen == 0u) {
        res.total_h = code_lh;
        return res;
    }

    GuiColor diff_sel_bg = dv_col(0x6638BDF8u, 0x35FFu);
    GuiColor div_c = dv_col(0xFF1E293Bu, 0x1947u);
    GuiColor ln_fg = dv_col(0xFF64748Bu, 0x632Cu);

    uint32_t old_ln = 1u;
    uint32_t new_ln = 1u;
    uint32_t pos = 0u;
    int64_t cur_y64 = y0_64;
    int32_t total_h = 0;
    bool hit_found = false;

    while (pos < tlen) {
        uint32_t next = 0u;
        uint32_t le = md_line_end(text, tlen, pos, &next);
        uint32_t llen = le - pos;
        DvDiffLineKind kind = dv_diff_classify(text + pos, llen);
        uint32_t show_old = 0u;
        uint32_t show_new = 0u;
        if (kind == DV_DIFF_HUNK) {
            dv_diff_parse_hunk(text + pos, llen, &old_ln, &new_ln);
        } else if (kind == DV_DIFF_ADD) {
            show_new = new_ln++;
        } else if (kind == DV_DIFF_DEL) {
            show_old = old_ln++;
        } else if (kind == DV_DIFF_CTX) {
            show_old = old_ln++;
            show_new = new_ln++;
        }

        DvWalkRes lwr = egui__dv_text_walk(ctx, DV_WALK_MEASURE, text + pos, llen, code_fs, text_w,
                                     false, 0u, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                     (const GuiRect *)0, (const GuiRect *)0, 0, 0, 0, 0);
        int32_t row_h = lwr.total_h;

        if (mode == DV_WALK_HIT && !hit_found && hit_y64 < cur_y64 + row_h) {
            DvWalkRes hwr = egui__dv_text_walk(ctx, DV_WALK_HIT, text + pos, llen, code_fs, text_w,
                                         false, 0u, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                         (const GuiRect *)0, (const GuiRect *)0,
                                         text_x0, cur_y64, hit_x, hit_y64);
            res.hit_off = pos + hwr.hit_off;
            hit_found = true;
            break;
        }

        if (mode == DV_WALK_PAINT &&
            cur_y64 + row_h - 1 >= (int64_t)clip->y1 && cur_y64 <= (int64_t)clip->y2) {
            GuiColor row_bg, gut_bg, bar_c = 0u, line_fg;
            bool has_bar = false;
            if (kind == DV_DIFF_ADD) {
                row_bg = dv_col(0xFF123124u, 0x1184u);
                gut_bg = dv_col(0xFF0F2A1Eu, 0x0943u);
                bar_c = dv_col(0xFF22C55Eu, 0x262Bu);
                line_fg = dv_col(0xFFBBF7D0u, 0xBFBAu);
                has_bar = true;
            } else if (kind == DV_DIFF_DEL) {
                row_bg = dv_col(0xFF35161Bu, 0x30A3u);
                gut_bg = dv_col(0xFF2D1317u, 0x2882u);
                bar_c = dv_col(0xFFEF4444u, 0xEA28u);
                line_fg = dv_col(0xFFFECACAu, 0xFE59u);
                has_bar = true;
            } else if (kind == DV_DIFF_HUNK) {
                row_bg = dv_col(0xFF172554u, 0x112Au);
                gut_bg = dv_col(0xFF141F45u, 0x10E8u);
                line_fg = dv_col(0xFF93C5FDu, 0x963Fu);
            } else if (kind == DV_DIFF_META) {
                row_bg = dv_col(0xFF162032u, 0x1106u);
                gut_bg = dv_col(0xFF162032u, 0x1106u);
                line_fg = dv_col(0xFF94A3B8u, 0x9517u);
            } else {
                row_bg = dv_col(0xFF0F172Au, 0x0841u);
                gut_bg = dv_col(0xFF0F172Au, 0x0841u);
                line_fg = dv_col(0xFFE2E8F0u, 0xE73Cu);
            }

            int16_t ry1 = dv_clamp_i16(cur_y64);
            int16_t ry2 = dv_clamp_i16(cur_y64 + row_h - 1);
            GuiRect rr = { dv_clamp_i16((int64_t)card_x1 + 1), ry1,
                           dv_clamp_i16((int64_t)card_x1 + cw - 2), ry2 };
            GuiRect rc;
            if (egui__rect_intersect(rr, *clip, &rc)) {
                egui_draw_rect(buf, stride, tile, &rc, rr, row_bg);
            }

            if (gutter_w > 0) {
                GuiRect gr = { rr.x1, ry1, dv_clamp_i16((int64_t)card_x1 + gutter_w - 1), ry2 };
                GuiRect gc;
                if (egui__rect_intersect(gr, *clip, &gc)) {
                    egui_draw_rect(buf, stride, tile, &gc, gr, gut_bg);
                }
                GuiRect dr = { dv_clamp_i16((int64_t)card_x1 + gutter_w), ry1,
                               dv_clamp_i16((int64_t)card_x1 + gutter_w), ry2 };
                GuiRect dc;
                if (egui__rect_intersect(dr, *clip, &dc)) {
                    egui_draw_rect(buf, stride, tile, &dc, dr, div_c);
                }
                int64_t ny64 = cur_y64 + ((code_lh > hdr_lh) ? ((code_lh - hdr_lh) / 2) : 0);
                if (ny64 + hdr_lh - 1 >= (int64_t)clip->y1 && ny64 <= (int64_t)clip->y2) {
                    int16_t ny = dv_clamp_i16(ny64);
                    if (EGUI_DESKTOP && gutter_w >= 44) {
                        int16_t half = (int16_t)((gutter_w - 2) / 2);
                        if (show_old > 0u) {
                            dv_paint_num_right(ctx, buf, stride, tile, clip,
                                               dv_clamp_i16((int64_t)card_x1 + half - 1),
                                               ny, show_old, hdr_fs, ln_fg);
                        }
                        if (show_new > 0u) {
                            dv_paint_num_right(ctx, buf, stride, tile, clip,
                                               dv_clamp_i16((int64_t)card_x1 + gutter_w - 4),
                                               ny, show_new, hdr_fs, ln_fg);
                        }
                    } else {
                        uint32_t single_ln = (show_new > 0u) ? show_new : show_old;
                        if (single_ln > 0u) {
                            dv_paint_num_right(ctx, buf, stride, tile, clip,
                                               dv_clamp_i16((int64_t)card_x1 + gutter_w - 4),
                                               ny, single_ln, hdr_fs, ln_fg);
                        }
                    }
                }
            }

            if (has_bar) {
                GuiRect br = { rr.x1, ry1, dv_clamp_i16((int64_t)rr.x1 + 2), ry2 };
                GuiRect bc;
                if (egui__rect_intersect(br, *clip, &bc)) {
                    egui_draw_rect(buf, stride, tile, &bc, br, bar_c);
                }
            }

            bool line_sel = has_sel && sel_a < next && sel_b > pos;
            uint32_t lsa = (sel_a > pos) ? (sel_a - pos) : 0u;
            uint32_t lsb = (sel_b < le) ? (sel_b - pos) : llen;
            if (lsb <= lsa) line_sel = false;

            (void)egui__dv_text_walk(ctx, DV_WALK_PAINT, text + pos, llen, code_fs, text_w, false,
                               line_fg, line_sel, lsa, lsb, diff_sel_bg, buf, stride, tile, clip,
                               text_x0, cur_y64, 0, 0);
        }

        cur_y64 += row_h;
        total_h += row_h;
        pos = next;
    }

    if (mode == DV_WALK_HIT && !hit_found) {
        res.hit_off = tlen;
    }
    res.total_h = (total_h > 0) ? total_h : code_lh;
    return res;
}

typedef struct {
    uint32_t ncols;
    bool has_sep;
    DvColAlign align[DV_TABLE_MAX_COLS];
    int16_t col_w[DV_TABLE_MAX_COLS];
    int16_t inner_w;
    int16_t pad_x;
    int16_t pad_y;
} DvTableLayout;

bool egui__dv_table_has_unescaped_pipe(const char *s, uint32_t a, uint32_t b)
{
    for (uint32_t i = a; i < b; i++) {
        if (s[i] == '\\' && i + 1u < b) {
            i++;
            continue;
        }
        if (s[i] == '|') return true;
    }
    return false;
}

uint32_t egui__dv_table_split_row(const char *s, uint32_t ls, uint32_t le,
                                   uint32_t out_cs[DV_TABLE_MAX_COLS],
                                   uint32_t out_ce[DV_TABLE_MAX_COLS])
{
    if (!s || le <= ls) return 0u;
    uint32_t p = md_skip_hs(s, ls, le);
    uint32_t q = md_trim_right(s, p, le);
    if (p >= q) return 0u;
    if (s[p] == '|') p++;
    if (q > p && s[q - 1u] == '|') {
        uint32_t bs = 0u;
        uint32_t k = q - 1u;
        while (k > p && s[k - 1u] == '\\') {
            bs++;
            k--;
        }
        if ((bs & 1u) == 0u) q--;
    }
    if (p >= q) return 0u;

    uint32_t ncols = 0u;
    for (;;) {
        uint32_t cs = p;
        while (p < q) {
            if (s[p] == '\\' && p + 1u < q) {
                p += 2u;
                continue;
            }
            if (s[p] == '|') break;
            p++;
        }
        uint32_t ce = p;
        uint32_t ts = md_skip_hs(s, cs, ce);
        uint32_t te = md_trim_right(s, ts, ce);
        if (ncols < DV_TABLE_MAX_COLS) {
            out_cs[ncols] = ts;
            out_ce[ncols] = te;
            ncols++;
        }
        if (p >= q) break;
        p++; /* skip '|' */
    }
    return ncols;
}

bool egui__dv_table_parse_sep(const char *s, uint32_t ls, uint32_t le,
                               DvColAlign out_align[DV_TABLE_MAX_COLS],
                               uint32_t *out_ncols)
{
    if (!s || le <= ls || !egui__dv_table_has_unescaped_pipe(s, ls, le)) return false;
    uint32_t cs[DV_TABLE_MAX_COLS];
    uint32_t ce[DV_TABLE_MAX_COLS];
    uint32_t ncols = egui__dv_table_split_row(s, ls, le, cs, ce);
    if (ncols == 0u) return false;
    for (uint32_t c = 0u; c < ncols; c++) {
        uint32_t a = cs[c];
        uint32_t b = ce[c];
        if (a >= b) return false;
        bool left_c = (s[a] == ':');
        if (left_c) a++;
        bool right_c = (a < b && s[b - 1u] == ':');
        if (right_c) b--;
        uint32_t dashes = 0u;
        for (uint32_t p = a; p < b; p++) {
            if (s[p] != '-') return false;
            dashes++;
        }
        if (dashes == 0u) return false;
        if (out_align) {
            if (left_c && right_c) out_align[c] = DV_ALIGN_CENTER;
            else if (right_c) out_align[c] = DV_ALIGN_RIGHT;
            else out_align[c] = DV_ALIGN_LEFT;
        }
    }
    if (out_ncols) *out_ncols = ncols;
    return true;
}

static void dv_table_layout_cols(const GuiCtx *ctx, const char *text, uint32_t tlen,
                                 uint8_t fs, int16_t cw, DvTableLayout *lay)
{
    memset(lay, 0, sizeof(*lay));
    lay->pad_x = EGUI_DESKTOP ? 8 : 5;
    lay->pad_y = EGUI_DESKTOP ? 5 : 4;
    int32_t inner_i = (cw > 2) ? ((int32_t)cw - 2) : 4;
    lay->inner_w = dv_clamp_i16(inner_i);
    lay->ncols = 1u;

    if (!text || tlen == 0u) {
        lay->col_w[0] = lay->inner_w;
        return;
    }

    int32_t nat_w[DV_TABLE_MAX_COLS];
    for (uint32_t c = 0u; c < DV_TABLE_MAX_COLS; c++) {
        nat_w[c] = (int32_t)lay->pad_x * 2 + 12;
        lay->align[c] = DV_ALIGN_LEFT;
    }

    uint32_t pos = 0u;
    uint32_t line_no = 0u;
    while (pos < tlen && line_no < 32u) {
        uint32_t next = 0u;
        uint32_t le = md_line_end(text, tlen, pos, &next);
        uint32_t ls = md_skip_hs(text, pos, le);
        if (ls < le) {
            line_no++;
            if (line_no == 1u) {
                uint32_t cs[DV_TABLE_MAX_COLS], ce[DV_TABLE_MAX_COLS];
                uint32_t nc = egui__dv_table_split_row(text, pos, le, cs, ce);
                if (nc > 0u) lay->ncols = nc;
                for (uint32_t c = 0u; c < lay->ncols && c < nc; c++) {
                    int32_t w = egui__dv_slice_width(ctx, text, cs[c], ce[c], fs) + 2 +
                                (int32_t)lay->pad_x * 2 + 2;
                    if (w > nat_w[c]) nat_w[c] = w;
                }
            } else if (line_no == 2u) {
                DvColAlign al[DV_TABLE_MAX_COLS];
                uint32_t sc = 0u;
                if (egui__dv_table_parse_sep(text, pos, le, al, &sc) && sc == lay->ncols) {
                    lay->has_sep = true;
                    for (uint32_t c = 0u; c < sc; c++) lay->align[c] = al[c];
                } else {
                    uint32_t cs[DV_TABLE_MAX_COLS], ce[DV_TABLE_MAX_COLS];
                    uint32_t nc = egui__dv_table_split_row(text, pos, le, cs, ce);
                    for (uint32_t c = 0u; c < lay->ncols && c < nc; c++) {
                        int32_t w = egui__dv_slice_width(ctx, text, cs[c], ce[c], fs) +
                                    (int32_t)lay->pad_x * 2 + 2;
                        if (w > nat_w[c]) nat_w[c] = w;
                    }
                }
            } else {
                uint32_t cs[DV_TABLE_MAX_COLS], ce[DV_TABLE_MAX_COLS];
                uint32_t nc = egui__dv_table_split_row(text, pos, le, cs, ce);
                for (uint32_t c = 0u; c < lay->ncols && c < nc; c++) {
                    int32_t w = egui__dv_slice_width(ctx, text, cs[c], ce[c], fs) +
                                (int32_t)lay->pad_x * 2 + 2;
                    if (w > nat_w[c]) nat_w[c] = w;
                }
            }
        }
        pos = next;
    }

    int32_t sum_nat = 0;
    for (uint32_t c = 0u; c < lay->ncols; c++) sum_nat += nat_w[c];
    int32_t min_cw = (inner_i >= (int32_t)lay->ncols * 24) ? 24 : 8;
    int32_t cw_tmp[DV_TABLE_MAX_COLS];
    int32_t cur_sum = 0;
    for (uint32_t c = 0u; c < lay->ncols; c++) {
        int32_t w = (sum_nat > 0) ? (int32_t)(((int64_t)nat_w[c] * inner_i) / sum_nat)
                                  : (inner_i / (int32_t)lay->ncols);
        if (w < min_cw) w = min_cw;
        cw_tmp[c] = w;
        cur_sum += w;
    }
    while (cur_sum > inner_i) {
        uint32_t best_c = 0u;
        int32_t best_w = -1;
        for (uint32_t c = 0u; c < lay->ncols; c++) {
            if (cw_tmp[c] > best_w) {
                best_w = cw_tmp[c];
                best_c = c;
            }
        }
        if (best_w <= 1) break;
        cw_tmp[best_c]--;
        cur_sum--;
    }
    for (uint32_t c = 0u; cur_sum < inner_i; c = (c + 1u) % lay->ncols) {
        cw_tmp[c]++;
        cur_sum++;
    }
    for (uint32_t c = 0u; c < lay->ncols; c++) {
        lay->col_w[c] = dv_clamp_i16(cw_tmp[c]);
    }
}

DvWalkRes egui__dv_table_walk(const GuiCtx *ctx, DvWalkMode mode,
                               const char *text, uint32_t tlen,
                               uint8_t fs, int16_t cw, GuiColor fg, bool is_dark,
                               bool has_sel, uint32_t sel_a, uint32_t sel_b,
                               GuiColor sel_bg, GuiColor *buf, int16_t stride,
                               const GuiRect *tile, const GuiRect *clip,
                               int16_t card_x1, int64_t y0_64,
                               int16_t hit_x, int64_t hit_y64)
{
    DvWalkRes res;
    memset(&res, 0, sizeof(res));
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    DvTableLayout lay;
    dv_table_layout_cols(ctx, text, tlen, fs, cw, &lay);

    if (!text || tlen == 0u) {
        res.total_h = (int32_t)lay.pad_y * 2 + lh;
        return res;
    }

    GuiColor hdr_bg = is_dark ? dv_col(0xFF1E293Bu, 0x1947u) : dv_col(0xFFF1F5F9u, 0xF79Eu);
    GuiColor even_bg = is_dark ? dv_col(0xFF0F172Au, 0x0841u) : dv_col(0xFFFFFFFFu, 0xFFFFu);
    GuiColor odd_bg = is_dark ? dv_col(0xFF162032u, 0x1106u) : dv_col(0xFFF8FAFCu, 0xF7DFu);
    GuiColor grid_c = is_dark ? dv_col(0xFF334155u, 0x320Au) : dv_col(0xFFCBD5E1u, 0xCE79u);
    GuiColor hdr_fg = is_dark ? dv_col(0xFFF8FAFCu, 0xF7DFu) : dv_col(0xFF0F172Au, 0x0841u);

    uint32_t pos = 0u;
    uint32_t line_no = 0u;
    uint32_t row_idx = 0u;
    int64_t cur_y64 = y0_64;
    int32_t total_h = 0;
    bool hit_found = false;

    while (pos < tlen) {
        uint32_t next = 0u;
        uint32_t le = md_line_end(text, tlen, pos, &next);
        uint32_t ls = md_skip_hs(text, pos, le);
        if (ls >= le) {
            pos = next;
            continue;
        }
        line_no++;
        if (line_no == 2u && lay.has_sep) {
            pos = next;
            continue;
        }

        uint32_t cs[DV_TABLE_MAX_COLS];
        uint32_t ce[DV_TABLE_MAX_COLS];
        uint32_t rc = egui__dv_table_split_row(text, pos, le, cs, ce);
        bool is_hdr = (row_idx == 0u);
        int32_t max_text_h = lh;
        for (uint32_t c = 0u; c < lay.ncols && c < rc; c++) {
            if (ce[c] <= cs[c]) continue;
            int16_t ciw = dv_clamp_i16((int32_t)lay.col_w[c] - (int32_t)lay.pad_x * 2);
            if (ciw < 4) ciw = 4;
            DvWalkRes cwr = egui__dv_text_walk(ctx, DV_WALK_MEASURE, text + cs[c], ce[c] - cs[c],
                                         fs, ciw, is_hdr, 0u, false, 0u, 0u, 0u,
                                         (GuiColor *)0, 0, (const GuiRect *)0,
                                         (const GuiRect *)0, 0, 0, 0, 0);
            if (cwr.total_h > max_text_h) max_text_h = cwr.total_h;
        }
        int32_t row_h = (int32_t)lay.pad_y * 2 + max_text_h;

        if (mode == DV_WALK_HIT && !hit_found && hit_y64 < cur_y64 + row_h) {
            int32_t col_x = (int32_t)card_x1 + 1;
            uint32_t hit_c = lay.ncols - 1u;
            int16_t hit_col_x = dv_clamp_i16(col_x);
            for (uint32_t c = 0u; c < lay.ncols; c++) {
                if ((int32_t)hit_x < col_x + (int32_t)lay.col_w[c] || c + 1u == lay.ncols) {
                    hit_c = c;
                    hit_col_x = dv_clamp_i16(col_x);
                    break;
                }
                col_x += (int32_t)lay.col_w[c];
            }
            if (hit_c < rc && ce[hit_c] > cs[hit_c]) {
                int16_t ciw = dv_clamp_i16((int32_t)lay.col_w[hit_c] - (int32_t)lay.pad_x * 2);
                if (ciw < 4) ciw = 4;
                int16_t draw_x = dv_clamp_i16((int64_t)hit_col_x + lay.pad_x);
                if (lay.align[hit_c] != DV_ALIGN_LEFT) {
                    int32_t sw = egui__dv_slice_width(ctx, text, cs[hit_c], ce[hit_c], fs) +
                                 (is_hdr ? 2 : 0);
                    if (sw < ciw) {
                        int32_t dx = (lay.align[hit_c] == DV_ALIGN_RIGHT)
                                         ? ((int32_t)ciw - sw)
                                         : (((int32_t)ciw - sw) / 2);
                        draw_x = dv_clamp_i16((int64_t)draw_x + dx);
                    }
                }
                DvWalkRes hwr = egui__dv_text_walk(ctx, DV_WALK_HIT, text + cs[hit_c],
                                             ce[hit_c] - cs[hit_c], fs, ciw, is_hdr,
                                             0u, false, 0u, 0u, 0u, (GuiColor *)0, 0,
                                             (const GuiRect *)0, (const GuiRect *)0,
                                             draw_x, cur_y64 + lay.pad_y, hit_x, hit_y64);
                res.hit_off = cs[hit_c] + hwr.hit_off;
            } else {
                res.hit_off = (hit_c < rc) ? cs[hit_c] : le;
            }
            hit_found = true;
            break;
        }

        if (mode == DV_WALK_PAINT &&
            cur_y64 + row_h - 1 >= (int64_t)clip->y1 && cur_y64 <= (int64_t)clip->y2) {
            GuiColor row_bg = is_hdr ? hdr_bg : (((row_idx & 1u) == 0u) ? even_bg : odd_bg);
            GuiColor row_fg = is_hdr ? hdr_fg : fg;
            int16_t ry1 = dv_clamp_i16(cur_y64);
            int16_t ry2 = dv_clamp_i16(cur_y64 + row_h - 1);
            GuiRect rr = { dv_clamp_i16((int64_t)card_x1 + 1), ry1,
                           dv_clamp_i16((int64_t)card_x1 + lay.inner_w), ry2 };
            GuiRect rc_i;
            if (egui__rect_intersect(rr, *clip, &rc_i)) {
                egui_draw_rect(buf, stride, tile, &rc_i, rr, row_bg);
            }

            int32_t col_x = (int32_t)card_x1 + 1;
            for (uint32_t c = 0u; c < lay.ncols; c++) {
                int16_t cx_a = dv_clamp_i16(col_x);
                int16_t cx_b = dv_clamp_i16((int64_t)col_x + lay.col_w[c] - 1);
                if (c < rc && ce[c] > cs[c]) {
                    int16_t ciw = dv_clamp_i16((int32_t)lay.col_w[c] - (int32_t)lay.pad_x * 2);
                    if (ciw < 4) ciw = 4;
                    int16_t draw_x = dv_clamp_i16((int64_t)cx_a + lay.pad_x);
                    if (lay.align[c] != DV_ALIGN_LEFT) {
                        int32_t sw = egui__dv_slice_width(ctx, text, cs[c], ce[c], fs) +
                                     (is_hdr ? 2 : 0);
                        if (sw < ciw) {
                            int32_t dx = (lay.align[c] == DV_ALIGN_RIGHT)
                                             ? ((int32_t)ciw - sw)
                                             : (((int32_t)ciw - sw) / 2);
                            draw_x = dv_clamp_i16((int64_t)draw_x + dx);
                        }
                    }
                    GuiRect cell_box = { cx_a, ry1,
                                         (c + 1u < lay.ncols) ? dv_clamp_i16((int64_t)cx_b - 1)
                                                              : cx_b,
                                         ry2 };
                    GuiRect cell_clip;
                    if (egui__rect_intersect(cell_box, *clip, &cell_clip)) {
                        bool cell_sel = has_sel && sel_a < ce[c] && sel_b > cs[c];
                        uint32_t csa = (sel_a > cs[c]) ? (sel_a - cs[c]) : 0u;
                        uint32_t csb = (sel_b < ce[c]) ? (sel_b - cs[c]) : (ce[c] - cs[c]);
                        if (csb <= csa) cell_sel = false;
                        (void)egui__dv_text_walk(ctx, DV_WALK_PAINT, text + cs[c], ce[c] - cs[c],
                                           fs, ciw, is_hdr, row_fg, cell_sel, csa, csb, sel_bg,
                                           buf, stride, tile, &cell_clip, draw_x,
                                           cur_y64 + lay.pad_y, 0, 0);
                    }
                }
                if (c + 1u < lay.ncols) {
                    GuiRect vr = { cx_b, ry1, cx_b, ry2 };
                    GuiRect vc;
                    if (egui__rect_intersect(vr, *clip, &vc)) {
                        egui_draw_rect(buf, stride, tile, &vc, vr, grid_c);
                    }
                }
                col_x += (int32_t)lay.col_w[c];
            }

            if (next < tlen) {
                int16_t rule_y1 = (is_hdr && ry2 > ry1) ? (int16_t)(ry2 - 1) : ry2;
                GuiRect hline = { rr.x1, rule_y1, rr.x2, ry2 };
                GuiRect hclip;
                if (egui__rect_intersect(hline, *clip, &hclip)) {
                    egui_draw_rect(buf, stride, tile, &hclip, hline, grid_c);
                }
            }
        }

        cur_y64 += row_h;
        total_h += row_h;
        row_idx++;
        pos = next;
    }

    if (mode == DV_WALK_HIT && !hit_found) {
        res.hit_off = tlen;
    }
    res.total_h = (total_h > 0) ? total_h : ((int32_t)lay.pad_y * 2 + lh);
    return res;
}

