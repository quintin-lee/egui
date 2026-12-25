/*
 * egui_docview_blocks.c - unified diff & GFM table block renderers and hit
 *                         testers for TAG_DOCVIEW (pure C11, zero malloc).
 */
#include "widgets/egui_docview_internal.h"

#if EGUI_USE_DOCVIEW

/** Classification of a single line inside a unified diff block. */
typedef enum {
    DV_DIFF_CTX = 0,
    DV_DIFF_ADD = 1,
    DV_DIFF_DEL = 2,
    DV_DIFF_HUNK = 3,
    DV_DIFF_META = 4
} DvDiffLineKind;

/** Classify a unified diff line as context, addition, deletion, hunk header, or file meta. */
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

/** Extract starting `old_ln` and `new_ln` integers from a unified diff `@@ -a,b +c,d @@` line. */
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

/** Count added (`+`) and deleted (`-`) lines inside unified diff text, ignoring headers/meta. */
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

/** Compute dual line-number gutter width (`0` when narrow `< 80px`, capped at `cw / 3`). */
int16_t egui__dv_diff_gutter_w(const GuiCtx *ctx, int16_t cw, uint8_t hdr_fs)
{
    if (cw < 80) return 0;
    int32_t dig_w = egui__dv_slice_width(ctx, "0", 0u, 1u, hdr_fs);
    if (dig_w < 5) dig_w = 5;
    int32_t gw = EGUI_DESKTOP ? (dig_w * 7 + 12) : (dig_w * 5 + 8);
    if (gw > cw / 3) gw = cw / 3;
    return dv_clamp_i16(gw);
}

/** Right-align and paint an unsigned decimal line number flush against `right_x`. */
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

    GuiColor diff_sel_bg = EGUI_COL(0x38u, 0xBDu, 0xF8u, 0x66u);
    GuiColor div_c = EGUI_COL(0x1Eu, 0x29u, 0x3Bu);
    GuiColor ln_fg = EGUI_COL(0x64u, 0x74u, 0x8Bu);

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
                row_bg = EGUI_COL(0x12u, 0x31u, 0x24u);
                gut_bg = EGUI_COL(0x0Fu, 0x2Au, 0x1Eu);
                bar_c = EGUI_COL(0x22u, 0xC5u, 0x5Eu);
                line_fg = EGUI_COL(0xBBu, 0xF7u, 0xD0u);
                has_bar = true;
            } else if (kind == DV_DIFF_DEL) {
                row_bg = EGUI_COL(0x35u, 0x16u, 0x1Bu);
                gut_bg = EGUI_COL(0x2Du, 0x13u, 0x17u);
                bar_c = EGUI_COL(0xEFu, 0x44u, 0x44u);
                line_fg = EGUI_COL(0xFEu, 0xCAu, 0xCAu);
                has_bar = true;
            } else if (kind == DV_DIFF_HUNK) {
                row_bg = EGUI_COL(0x17u, 0x25u, 0x54u);
                gut_bg = EGUI_COL(0x14u, 0x1Fu, 0x45u);
                line_fg = EGUI_COL(0x93u, 0xC5u, 0xFDu);
            } else if (kind == DV_DIFF_META) {
                row_bg = EGUI_COL(0x16u, 0x20u, 0x32u);
                gut_bg = EGUI_COL(0x16u, 0x20u, 0x32u);
                line_fg = EGUI_COL(0x94u, 0xA3u, 0xB8u);
            } else {
                row_bg = EGUI_COL(0x0Fu, 0x17u, 0x2Au);
                gut_bg = EGUI_COL(0x0Fu, 0x17u, 0x2Au);
                line_fg = EGUI_COL(0xE2u, 0xE8u, 0xF0u);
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

/** Return true if `s[a..b)` contains any unescaped `|` pipe separator. */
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

/**
 * Split one GFM pipe table row `[ls, le)` into trimmed cell slices `out_cs[]..out_ce[]`
 * (up to `DV_TABLE_MAX_COLS`), ignoring escaped `\|` pipes and optional outer border pipes.
 */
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

/**
 * Parse a GFM alignment separator row (`| :--- | :---: | ---: |`) into per-column alignment enum
 * values and column count; returns false if any cell contains non-dash/colon tokens.
 */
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

/**
 * Compute proportional/clamped GFM table column widths fitting within `cw`, measuring natural
 * cell widths across all rows and parsing separator row alignments.
 */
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
                uint8_t hfs = fs;
#if EGUI_DESKTOP
                if (ctx && ctx->font_backend) hfs = (uint8_t)(fs | EGUI_FONT_BOLD);
#endif
                uint32_t cs[DV_TABLE_MAX_COLS], ce[DV_TABLE_MAX_COLS];
                uint32_t nc = egui__dv_table_split_row(text, pos, le, cs, ce);
                if (nc > 0u) lay->ncols = nc;
                for (uint32_t c = 0u; c < lay->ncols && c < nc; c++) {
                    int32_t w = egui__dv_slice_width(ctx, text, cs[c], ce[c], hfs) +
                                (int32_t)lay->pad_x * 2 + 2;
#if EGUI_DESKTOP
                    if (!ctx || !ctx->font_backend) w += 2;
#else
                    w += 2;
#endif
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

    GuiColor hdr_bg = is_dark ? EGUI_COL(0x1Eu, 0x29u, 0x3Bu) : EGUI_COL(0xF1u, 0xF5u, 0xF9u);
    GuiColor even_bg = is_dark ? EGUI_COL(0x0Fu, 0x17u, 0x2Au) : EGUI_COL(0xFFu, 0xFFu, 0xFFu);
    GuiColor odd_bg = is_dark ? EGUI_COL(0x16u, 0x20u, 0x32u) : EGUI_COL(0xF8u, 0xFAu, 0xFCu);
    GuiColor grid_c = is_dark ? EGUI_COL(0x33u, 0x41u, 0x55u) : EGUI_COL(0xCBu, 0xD5u, 0xE1u);
    GuiColor hdr_fg = is_dark ? EGUI_COL(0xF8u, 0xFAu, 0xFCu) : EGUI_COL(0x0Fu, 0x17u, 0x2Au);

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
                    uint8_t cfs = fs;
                    int32_t bold_pad = is_hdr ? 2 : 0;
#if EGUI_DESKTOP
                    if (is_hdr && ctx && ctx->font_backend) {
                        cfs = (uint8_t)(fs | EGUI_FONT_BOLD);
                        bold_pad = 0;
                    }
#endif
                    int32_t sw = egui__dv_slice_width(ctx, text, cs[hit_c], ce[hit_c], cfs) +
                                 bold_pad;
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
                        uint8_t cfs = fs;
                        int32_t bold_pad = is_hdr ? 2 : 0;
#if EGUI_DESKTOP
                        if (is_hdr && ctx && ctx->font_backend) {
                            cfs = (uint8_t)(fs | EGUI_FONT_BOLD);
                            bold_pad = 0;
                        }
#endif
                        int32_t sw = egui__dv_slice_width(ctx, text, cs[c], ce[c], cfs) +
                                     bold_pad;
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

/* ================================================================ Syntax Highlighting (EGUI_DOC_CODE) */

static bool dv_ci_eq_lit(const char *s, uint32_t len, const char *lit)
{
    uint32_t i = 0u;
    while (lit[i] != '\0') {
        if (i >= len) return false;
        char a = s[i];
        char b = lit[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (a != b) return false;
        i++;
    }
    return i == len;
}

/** Exact byte-for-byte equality test between `s[0..len)` and NUL-terminated `lit`. */
static bool dv_eq_lit(const char *s, uint32_t len, const char *lit)
{
    uint32_t i = 0u;
    while (lit[i] != '\0') {
        if (i >= len || s[i] != lit[i]) return false;
        i++;
    }
    return i == len;
}

/**
 * Infer syntax-highlighting lexer profile from a fenced code block's title/info string
 * (first whitespace-delimited token, case-insensitive).
 */
DvSyntaxLang egui__dv_detect_lang(const char *title, uint16_t title_len)
{
    if (!title) return DV_LANG_NONE;
    uint32_t len = (title_len > 0u) ? (uint32_t)title_len : (uint32_t)strlen(title);
    /* Trim trailing whitespace or info-string args (e.g. "c title=..."). */
    uint32_t tok_end = 0u;
    while (tok_end < len && title[tok_end] != ' ' && title[tok_end] != '\t') tok_end++;
    if (tok_end == 0u) return DV_LANG_NONE;

    if (dv_ci_eq_lit(title, tok_end, "c") || dv_ci_eq_lit(title, tok_end, "cpp") ||
        dv_ci_eq_lit(title, tok_end, "c++") || dv_ci_eq_lit(title, tok_end, "h") ||
        dv_ci_eq_lit(title, tok_end, "hpp") || dv_ci_eq_lit(title, tok_end, "css")) {
        return DV_LANG_C;
    }
    if (dv_ci_eq_lit(title, tok_end, "py") || dv_ci_eq_lit(title, tok_end, "python")) {
        return DV_LANG_PY;
    }
    if (dv_ci_eq_lit(title, tok_end, "js") || dv_ci_eq_lit(title, tok_end, "ts") ||
        dv_ci_eq_lit(title, tok_end, "javascript") || dv_ci_eq_lit(title, tok_end, "typescript")) {
        return DV_LANG_JS;
    }
    if (dv_ci_eq_lit(title, tok_end, "json")) {
        return DV_LANG_JSON;
    }
    if (dv_ci_eq_lit(title, tok_end, "sh") || dv_ci_eq_lit(title, tok_end, "bash") ||
        dv_ci_eq_lit(title, tok_end, "zsh") || dv_ci_eq_lit(title, tok_end, "shell")) {
        return DV_LANG_SH;
    }
    if (dv_ci_eq_lit(title, tok_end, "rs") || dv_ci_eq_lit(title, tok_end, "rust")) {
        return DV_LANG_RUST;
    }
    return DV_LANG_NONE;
}

/** Return true for identifier starting characters `[A-Za-z_]`. */
static bool dv_is_ident_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

/** Return true for identifier continuation characters `[A-Za-z0-9_]`. */
static bool dv_is_ident_char(char c)
{
    return dv_is_ident_start(c) || (c >= '0' && c <= '9');
}

/** Check whether identifier token `tok[0..len)` is a reserved keyword for `lang`. */
static bool dv_is_keyword(DvSyntaxLang lang, const char *tok, uint32_t len)
{
    static const char *const kw_common[] = {
        "if", "else", "for", "while", "do", "switch", "case", "default",
        "break", "continue", "return", "true", "false", "null", "NULL"
    };
    static const char *const kw_c[] = {
        "const", "static", "extern", "inline", "struct", "typedef", "enum",
        "union", "sizeof", "void", "char", "short", "int", "long", "float",
        "double", "signed", "unsigned", "bool", "auto", "volatile", "goto"
    };
    static const char *const kw_py[] = {
        "def", "class", "import", "from", "as", "pass", "raise", "try",
        "except", "finally", "with", "yield", "lambda", "async", "await",
        "and", "or", "not", "in", "is", "None", "True", "False", "elif"
    };
    static const char *const kw_js[] = {
        "function", "const", "let", "var", "class", "extends", "import",
        "export", "from", "async", "await", "new", "this", "super", "try",
        "catch", "finally", "throw", "typeof", "undefined", "interface", "type"
    };
    static const char *const kw_rust[] = {
        "fn", "let", "mut", "pub", "struct", "enum", "impl", "trait", "use",
        "mod", "match", "loop", "where", "as", "in", "ref", "move", "async",
        "await", "self", "Self", "crate", "unsafe", "type", "const", "static"
    };
    static const char *const kw_sh[] = {
        "then", "elif", "fi", "esac", "in", "function", "local", "export",
        "unset", "readonly", "echo", "exit", "cd"
    };

    for (uint32_t i = 0u; i < (uint32_t)(sizeof(kw_common) / sizeof(kw_common[0])); i++) {
        if (dv_eq_lit(tok, len, kw_common[i])) return true;
    }
    const char *const *extra = (const char *const *)0;
    uint32_t extra_n = 0u;
    if (lang == DV_LANG_C) {
        extra = kw_c;
        extra_n = (uint32_t)(sizeof(kw_c) / sizeof(kw_c[0]));
    } else if (lang == DV_LANG_PY) {
        extra = kw_py;
        extra_n = (uint32_t)(sizeof(kw_py) / sizeof(kw_py[0]));
    } else if (lang == DV_LANG_JS) {
        extra = kw_js;
        extra_n = (uint32_t)(sizeof(kw_js) / sizeof(kw_js[0]));
    } else if (lang == DV_LANG_RUST) {
        extra = kw_rust;
        extra_n = (uint32_t)(sizeof(kw_rust) / sizeof(kw_rust[0]));
    } else if (lang == DV_LANG_SH) {
        extra = kw_sh;
        extra_n = (uint32_t)(sizeof(kw_sh) / sizeof(kw_sh[0]));
    }
    for (uint32_t i = 0u; i < extra_n; i++) {
        if (dv_eq_lit(tok, len, extra[i])) return true;
    }
    return false;
}

/** Heuristic check identifying PascalCase or C/Rust fixed-width primitive type tokens. */
static bool dv_is_type_token(DvSyntaxLang lang, const char *tok, uint32_t len)
{
    if (len == 0u) return false;
    if (tok[0] >= 'A' && tok[0] <= 'Z') return true;
    if (lang == DV_LANG_C || lang == DV_LANG_RUST) {
        if (len >= 2u && tok[len - 2u] == '_' && tok[len - 1u] == 't') return true;
        if (dv_eq_lit(tok, len, "u8") || dv_eq_lit(tok, len, "u16") ||
            dv_eq_lit(tok, len, "u32") || dv_eq_lit(tok, len, "u64") ||
            dv_eq_lit(tok, len, "i8") || dv_eq_lit(tok, len, "i16") ||
            dv_eq_lit(tok, len, "i32") || dv_eq_lit(tok, len, "i64") ||
            dv_eq_lit(tok, len, "usize") || dv_eq_lit(tok, len, "isize") ||
            dv_eq_lit(tok, len, "size_t")) {
            return true;
        }
    }
    return false;
}

void egui__dv_paint_code_line(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t x0, int16_t ly,
                              const char *line, uint32_t len, uint8_t fs,
                              GuiColor def_fg, DvSyntaxLang lang,
                              bool *io_in_block_comment)
{
    if (!ctx || !line || len == 0u) return;
    GuiColor c_kw   = EGUI_COL(0xC0u, 0x84u, 0xFCu); /* purple */
    GuiColor c_type = EGUI_COL(0x38u, 0xBDu, 0xF8u); /* cyan */
    GuiColor c_str  = EGUI_COL(0x4Au, 0xDEu, 0x80u); /* green */
    GuiColor c_num  = EGUI_COL(0xFBu, 0x92u, 0x3Cu); /* orange */
    GuiColor c_cmt  = EGUI_COL(0x64u, 0x74u, 0x8Bu); /* muted slate */
    GuiColor c_prep = EGUI_COL(0xF4u, 0x72u, 0xB6u); /* pink */

    bool c_like = (lang == DV_LANG_C || lang == DV_LANG_JS || lang == DV_LANG_RUST);
    bool hash_cmt = (lang == DV_LANG_PY || lang == DV_LANG_SH);
    int32_t pen_x = (int32_t)x0;
    uint32_t pos = 0u;
    bool in_blk = io_in_block_comment ? *io_in_block_comment : false;

    while (pos < len) {
        uint32_t start = pos;
        GuiColor col = def_fg;

        if (in_blk) {
            while (pos < len) {
                if (pos + 1u < len && line[pos] == '*' && line[pos + 1u] == '/') {
                    pos += 2u;
                    in_blk = false;
                    break;
                }
                pos++;
            }
            col = c_cmt;
        } else if ((c_like && pos + 1u < len && line[pos] == '/' && line[pos + 1u] == '/') ||
                   (hash_cmt && line[pos] == '#')) {
            pos = len;
            col = c_cmt;
        } else if (c_like && pos + 1u < len && line[pos] == '/' && line[pos + 1u] == '*') {
            pos += 2u;
            in_blk = true;
            while (pos < len) {
                if (pos + 1u < len && line[pos] == '*' && line[pos + 1u] == '/') {
                    pos += 2u;
                    in_blk = false;
                    break;
                }
                pos++;
            }
            col = c_cmt;
        } else if (lang == DV_LANG_C && line[pos] == '#') {
            pos++;
            while (pos < len && (dv_is_ident_char(line[pos]) || line[pos] == ' ')) {
                if (line[pos] == ' ') break;
                pos++;
            }
            col = c_prep;
        } else if (line[pos] == '"' || line[pos] == '\'' ||
                   (lang == DV_LANG_JS && line[pos] == '`')) {
            char q = line[pos++];
            while (pos < len) {
                if (line[pos] == '\\' && pos + 1u < len) {
                    pos += 2u;
                    continue;
                }
                if (line[pos] == q) {
                    pos++;
                    break;
                }
                pos++;
            }
            col = c_str;
        } else if ((line[pos] >= '0' && line[pos] <= '9')) {
            while (pos < len && (dv_is_ident_char(line[pos]) || line[pos] == '.')) {
                pos++;
            }
            col = c_num;
        } else if (dv_is_ident_start(line[pos])) {
            while (pos < len && dv_is_ident_char(line[pos])) pos++;
            uint32_t tlen = pos - start;
            if (dv_is_keyword(lang, line + start, tlen)) col = c_kw;
            else if (dv_is_type_token(lang, line + start, tlen)) col = c_type;
        } else {
            pos++;
            while (pos < len && !in_blk && !dv_is_ident_start(line[pos]) &&
                   !(line[pos] >= '0' && line[pos] <= '9') &&
                   line[pos] != '"' && line[pos] != '\'' && line[pos] != '#' &&
                   !(c_like && line[pos] == '/')) {
                if (lang == DV_LANG_JS && line[pos] == '`') break;
                pos++;
            }
        }

        uint32_t slen = pos - start;
        if (slen > 0u) {
            int32_t sw = egui__dv_slice_width(ctx, line, start, pos, fs);
            egui__dv_paint_slice(ctx, buf, stride, tile, clip, dv_clamp_i16(pen_x), ly,
                                 line + start, slen, fs, col, false);
            pen_x += sw;
        }
    }

    if (io_in_block_comment) *io_in_block_comment = in_blk;
}

DvWalkRes egui__dv_code_walk_ex(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                                DvWalkMode mode, const char *text, uint32_t text_len,
                                uint8_t fs, int16_t max_w,
                                GuiColor fg, DvSyntaxLang lang,
                                bool has_sel, uint32_t sel_a, uint32_t sel_b,
                                GuiColor sel_bg, GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip,
                                int16_t x0, int64_t y0_64,
                                int16_t hit_x, int64_t hit_y64)
{
    if (mode != DV_WALK_PAINT || lang == DV_LANG_NONE || !text || text_len == 0u) {
        return egui__dv_text_walk_ex(ctx, s, bi, mode, text, text_len, fs, max_w, false, fg,
                                     has_sel, sel_a, sel_b, sel_bg, buf, stride,
                                     tile, clip, x0, y0_64, hit_x, hit_y64);
    }

    DvWalkRes res;
    memset(&res, 0, sizeof(res));
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    if (max_w < 8) max_w = 8;

    int32_t line_idx = 0;
    uint32_t off = 0u;
    bool in_blk = false;

    while (off <= text_len) {
        uint32_t line_start = off;
        uint32_t line_end = off;
        uint32_t next_off = text_len + 1u;
        int32_t line_w = 0;
        uint32_t last_space_end = 0u;
        bool has_space = false;
        bool forced_nl = false;

        while (line_end < text_len) {
            char ch = text[line_end];
            if (ch == '\r') {
                forced_nl = true;
                next_off = line_end + 1u;
                if (next_off < text_len && text[next_off] == '\n') next_off++;
                break;
            }
            if (ch == '\n') {
                forced_nl = true;
                next_off = line_end + 1u;
                break;
            }
            uint16_t clen = 0u;
            int16_t cw = egui__dv_cp_width_bounded(ctx, text, text_len, line_end, &clen, fs);
            if (clen == 0u) break;
            if (line_end > line_start && line_w + cw > max_w) {
                if (has_space && last_space_end > line_start) {
                    uint32_t vis_end = last_space_end;
                    while (vis_end > line_start && text[vis_end - 1u] == ' ') vis_end--;
                    next_off = last_space_end;
                    line_end = vis_end;
                } else {
                    next_off = line_end;
                }
                break;
            }
            line_w += cw;
            line_end += clen;
            if (ch == ' ') {
                last_space_end = line_end;
                has_space = true;
            }
        }
        if (line_end == text_len && !forced_nl) next_off = text_len + 1u;

        int64_t ly64 = y0_64 + (int64_t)line_idx * lh;
        bool visible = (ly64 + lh - 1 >= (int64_t)clip->y1 && ly64 <= (int64_t)clip->y2);
        if (visible) {
            int16_t ly = dv_clamp_i16(ly64);
            int16_t ly2 = dv_clamp_i16(ly64 + lh - 1);
            if (s && s->search_len > 0u && line_end > line_start) {
                egui__dv_paint_search_range(ctx, s, bi, text, text_len, line_start, line_end,
                                            fs, x0, ly, ly2, buf, stride, tile, clip);
            }
            if (has_sel) {
                bool covers_nl = (next_off <= text_len && sel_a < next_off && sel_b >= next_off);
                uint32_t sa = (sel_a > line_start) ? sel_a : line_start;
                uint32_t sb = (sel_b < line_end) ? sel_b : line_end;
                if (sa < sb) {
                    int32_t x1_off = egui__dv_slice_width(ctx, text, line_start, sa, fs);
                    int32_t x2_off = x1_off + egui__dv_slice_width(ctx, text, sa, sb, fs);
                    if (covers_nl) x2_off += 4;
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x2_off - 1), ly2 };
                    GuiRect sc;
                    if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                } else if (covers_nl) {
                    int32_t x1_off = egui__dv_slice_width(ctx, text, line_start, line_end, fs);
                    GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                   dv_clamp_i16((int64_t)x0 + x1_off + 3), ly2 };
                    GuiRect sc;
                    if (egui__rect_intersect(sr, *clip, &sc)) {
                        egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                    }
                }
            }
            if (line_end > line_start) {
                egui__dv_paint_code_line(ctx, buf, stride, tile, clip, x0, ly,
                                         text + line_start, line_end - line_start, fs,
                                         fg, lang, &in_blk);
            }
        } else if (line_end > line_start &&
                   (lang == DV_LANG_C || lang == DV_LANG_JS || lang == DV_LANG_RUST)) {
            /* Track block-comment state across off-screen lines, skipping strings and // comments. */
            char q = '\0';
            for (uint32_t p = line_start; p < line_end; p++) {
                char c = text[p];
                if (in_blk) {
                    if (c == '*' && p + 1u < line_end && text[p + 1u] == '/') {
                        in_blk = false;
                        p++;
                    }
                    continue;
                }
                if (q != '\0') {
                    if (c == '\\' && p + 1u < line_end) p++;
                    else if (c == q) q = '\0';
                    continue;
                }
                if (c == '"' || c == '\'') {
                    q = c;
                } else if (c == '/' && p + 1u < line_end) {
                    if (text[p + 1u] == '/') break;
                    if (text[p + 1u] == '*') {
                        in_blk = true;
                        p++;
                    }
                }
            }
        }

        line_idx++;
        if (next_off > text_len) break;
        off = (next_off <= off) ? (line_end + 1u) : next_off;
        if (off == text_len && forced_nl) {
            line_idx++;
            break;
        }
    }

    res.total_h = (line_idx > 0) ? (int32_t)line_idx * lh : lh;
    return res;
}

DvWalkRes egui__dv_code_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t text_len,
                             uint8_t fs, int16_t max_w,
                             GuiColor fg, DvSyntaxLang lang,
                             bool has_sel, uint32_t sel_a, uint32_t sel_b,
                             GuiColor sel_bg, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t x0, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64)
{
    return egui__dv_code_walk_ex(ctx, NULL, UINT32_MAX, mode, text, text_len,
                                 fs, max_w, fg, lang, has_sel, sel_a, sel_b, sel_bg,
                                 buf, stride, tile, clip, x0, y0_64, hit_x, hit_y64);
}

/* ================================================================ ANSI SGR Color Walker */

static GuiColor dv_ansi_palette(uint8_t code, bool bright, bool is_dark_bg)
{
    static const uint32_t dark_std[8] = {
        0xFF475569u, 0xFFF87171u, 0xFF4ADE80u, 0xFFFBBF24u,
        0xFF60A5FAu, 0xFFC084FCu, 0xFF22D3EEu, 0xFFE2E8F0u
    };
    static const uint32_t dark_bri[8] = {
        0xFF94A3B8u, 0xFFFCA5A5u, 0xFF86EFACu, 0xFFFDE047u,
        0xFF93C5FDu, 0xFFD8B4FEu, 0xFF67E8F9u, 0xFFF8FAFCu
    };
    static const uint32_t light_std[8] = {
        0xFF1E293Bu, 0xFFDC2626u, 0xFF16A34Au, 0xFFD97706u,
        0xFF2563EBu, 0xFF9333EAu, 0xFF0891B2u, 0xFF475569u
    };
    static const uint32_t light_bri[8] = {
        0xFF64748Bu, 0xFFEF4444u, 0xFF22C55Eu, 0xFFF59E0Bu,
        0xFF3B82F6u, 0xFFA855F7u, 0xFF06B6D4u, 0xFF0F172Au
    };
    uint8_t idx = (uint8_t)(code & 7u);
    uint32_t argb = is_dark_bg ? (bright ? dark_bri[idx] : dark_std[idx])
                               : (bright ? light_bri[idx] : light_std[idx]);
#if EGUI_COLOR_DEPTH == 32
    return (GuiColor)argb;
#else
    uint16_t r = (uint16_t)((argb >> 19) & 0x1Fu);
    uint16_t g = (uint16_t)((argb >> 10) & 0x3Fu);
    uint16_t b = (uint16_t)((argb >> 3) & 0x1Fu);
    return (GuiColor)((r << 11) | (g << 5) | b);
#endif
}

/**
 * Parse one ANSI CSI SGR color/style escape sequence (`ESC [ ... m`) at `pos`, updating
 * `*io_fg` and `*io_bold` (supporting reset `0`, bold `1`/`22`, default fg `39`, 30..37, 90..97).
 */
static bool dv_ansi_parse_sgr(const char *text, uint32_t pos, uint32_t len,
                              uint32_t *out_next, GuiColor *io_fg, bool *io_bold,
                              GuiColor def_fg, bool is_dark_bg)
{
    if (!text || pos + 2u >= len || text[pos] != '\x1b' || text[pos + 1u] != '[') {
        return false;
    }
    uint32_t p = pos + 2u;
    uint32_t lim = pos + 26u;
    if (lim > len) lim = len;
    while (p < lim && ((text[p] >= '0' && text[p] <= '9') || text[p] == ';')) {
        p++;
    }
    if (p >= lim || text[p] != 'm') return false;

    uint32_t seq_end = p + 1u;
    if (p == pos + 2u) {
        if (io_fg) *io_fg = def_fg;
        if (io_bold) *io_bold = false;
        *out_next = seq_end;
        return true;
    }

    uint32_t cur = pos + 2u;
    while (cur < p) {
        uint32_t val = 0u;
        while (cur < p && text[cur] >= '0' && text[cur] <= '9') {
            val = val * 10u + (uint32_t)(text[cur] - '0');
            cur++;
        }
        if (cur < p && text[cur] == ';') cur++;

        if (val == 0u) {
            if (io_fg) *io_fg = def_fg;
            if (io_bold) *io_bold = false;
        } else if (val == 1u) {
            if (io_bold) *io_bold = true;
        } else if (val == 22u) {
            if (io_bold) *io_bold = false;
        } else if (val == 39u) {
            if (io_fg) *io_fg = def_fg;
        } else if (val >= 30u && val <= 37u) {
            if (io_fg) *io_fg = dv_ansi_palette((uint8_t)(val - 30u), false, is_dark_bg);
        } else if (val >= 90u && val <= 97u) {
            if (io_fg) *io_fg = dv_ansi_palette((uint8_t)(val - 90u), true, is_dark_bg);
        }
    }

    *out_next = seq_end;
    return true;
}

/** Measure visible pixel width of `text[start..end)` skipping embedded ANSI SGR escapes. */
static int32_t dv_ansi_slice_width(const GuiCtx *ctx, const char *text,
                                   uint32_t start, uint32_t end, uint8_t fs,
                                   bool *io_bold)
{
    int32_t w = 0;
    uint32_t p = start;
    while (p < end) {
        uint32_t next_sgr = 0u;
        if (text[p] == '\x1b' &&
            dv_ansi_parse_sgr(text, p, end, &next_sgr, (GuiColor *)0, io_bold, 0u, false)) {
            p = next_sgr;
            continue;
        }
        uint8_t rfs = fs;
#if EGUI_DESKTOP
        if (io_bold && *io_bold && ctx && ctx->font_backend) rfs = (uint8_t)(fs | EGUI_FONT_BOLD);
#endif
        uint32_t run_s = p;
        while (p < end && text[p] != '\x1b') p++;
        if (p > run_s) w += egui__dv_slice_width(ctx, text, run_s, p, rfs);
        if (p < end && text[p] == '\x1b') {
            if (!dv_ansi_parse_sgr(text, p, end, &next_sgr, (GuiColor *)0, io_bold, 0u, false)) {
                uint16_t clen = 0u;
                w += egui__dv_cp_width_bounded(ctx, text, end, p, &clen, rfs);
                p += (clen > 0u) ? clen : 1u;
            }
        }
    }
    return w;
}

DvWalkRes egui__dv_ansi_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t text_len,
                             uint8_t fs, int16_t max_w,
                             GuiColor fg, bool is_dark_bg,
                             bool has_sel, uint32_t sel_a, uint32_t sel_b,
                             GuiColor sel_bg, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t x0, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64)
{
    DvWalkRes res;
    memset(&res, 0, sizeof(res));
    if (!ctx) return res;
    int16_t lh = egui_font_line_height(ctx, fs);
    if (lh <= 0) lh = 14;
    if (max_w < 8) max_w = 8;

    if (!text || text_len == 0u) {
        res.total_h = lh;
        return res;
    }

    int32_t target_line = -1;
    if (mode == DV_WALK_HIT) {
        if (hit_y64 < y0_64) target_line = 0;
        else target_line = (int32_t)((hit_y64 - y0_64) / lh);
    }

    int32_t line_idx = 0;
    uint32_t off = 0u;
    bool hit_found = false;
    GuiColor cur_fg = fg;
    bool cur_bold = false;

    while (off <= text_len) {
        uint32_t line_start = off;
        uint32_t line_end = off;
        uint32_t next_off = text_len + 1u;
        int32_t line_w = 0;
        uint32_t last_space_end = 0u;
        bool has_space = false;
        bool forced_nl = false;
        bool wrap_bold = cur_bold;

        while (line_end < text_len) {
            uint32_t sgr_next = 0u;
            if (text[line_end] == '\x1b' &&
                dv_ansi_parse_sgr(text, line_end, text_len, &sgr_next,
                                  (GuiColor *)0, &wrap_bold, fg, is_dark_bg)) {
                line_end = sgr_next;
                continue;
            }
            char ch = text[line_end];
            if (ch == '\r') {
                forced_nl = true;
                next_off = line_end + 1u;
                if (next_off < text_len && text[next_off] == '\n') next_off++;
                break;
            }
            if (ch == '\n') {
                forced_nl = true;
                next_off = line_end + 1u;
                break;
            }
            uint16_t clen = 0u;
            uint8_t mfs = fs;
#if EGUI_DESKTOP
            if (wrap_bold && ctx->font_backend) mfs = (uint8_t)(fs | EGUI_FONT_BOLD);
#endif
            int16_t cw = egui__dv_cp_width_bounded(ctx, text, text_len, line_end, &clen, mfs);
            if (clen == 0u) break;
            if (line_w > 0 && line_w + cw > max_w) {
                if (has_space && last_space_end > line_start) {
                    uint32_t vis_end = last_space_end;
                    while (vis_end > line_start && text[vis_end - 1u] == ' ') vis_end--;
                    next_off = last_space_end;
                    line_end = vis_end;
                } else {
                    next_off = line_end;
                }
                break;
            }
            line_w += cw;
            line_end += clen;
            if (ch == ' ') {
                last_space_end = line_end;
                has_space = true;
            }
        }
        if (line_w > res.max_line_w) {
            res.max_line_w = (line_w > 32767) ? 32767 : (int16_t)line_w;
        }
        if (line_end == text_len && !forced_nl) next_off = text_len + 1u;

        int64_t ly64 = y0_64 + (int64_t)line_idx * lh;
        if (mode == DV_WALK_PAINT) {
            bool visible = (ly64 + lh - 1 >= (int64_t)clip->y1 && ly64 <= (int64_t)clip->y2);
            if (visible) {
                int16_t ly = dv_clamp_i16(ly64);
                int16_t ly2 = dv_clamp_i16(ly64 + lh - 1);
                if (has_sel) {
                    bool covers_nl = (next_off <= text_len && sel_a < next_off && sel_b >= next_off);
                    uint32_t sa = (sel_a > line_start) ? sel_a : line_start;
                    uint32_t sb = (sel_b < line_end) ? sel_b : line_end;
                    if (sa < sb) {
                        bool sel_bold = cur_bold;
                        int32_t x1_off = dv_ansi_slice_width(ctx, text, line_start, sa, fs, &sel_bold);
                        int32_t x2_off = x1_off + dv_ansi_slice_width(ctx, text, sa, sb, fs, &sel_bold);
                        if (covers_nl) x2_off += 4;
                        GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                       dv_clamp_i16((int64_t)x0 + x2_off - 1), ly2 };
                        GuiRect sc;
                        if (sr.x2 >= sr.x1 && egui__rect_intersect(sr, *clip, &sc)) {
                            egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                        }
                    } else if (covers_nl) {
                        bool sel_bold = cur_bold;
                        int32_t x1_off = dv_ansi_slice_width(ctx, text, line_start, line_end, fs, &sel_bold);
                        GuiRect sr = { dv_clamp_i16((int64_t)x0 + x1_off), ly,
                                       dv_clamp_i16((int64_t)x0 + x1_off + 3), ly2 };
                        GuiRect sc;
                        if (egui__rect_intersect(sr, *clip, &sc)) {
                            egui_draw_rect(buf, stride, tile, &sc, sr, sel_bg);
                        }
                    }
                }
                GuiColor line_fg = cur_fg;
                bool line_bold = cur_bold;
                int32_t pen_x = (int32_t)x0;
                uint32_t p = line_start;
                while (p < line_end) {
                    uint32_t sgr_next = 0u;
                    if (text[p] == '\x1b' &&
                        dv_ansi_parse_sgr(text, p, line_end, &sgr_next,
                                          &line_fg, &line_bold, fg, is_dark_bg)) {
                        p = sgr_next;
                        continue;
                    }
                    uint32_t run_s = p;
                    while (p < line_end) {
                        if (text[p] == '\x1b' &&
                            dv_ansi_parse_sgr(text, p, line_end, &sgr_next,
                                              (GuiColor *)0, (bool *)0, fg, is_dark_bg)) {
                            break;
                        }
                        p++;
                    }
                    if (p > run_s) {
                        uint8_t rfs = fs;
#if EGUI_DESKTOP
                        if (line_bold && ctx->font_backend) rfs = (uint8_t)(fs | EGUI_FONT_BOLD);
#endif
                        int32_t sw = egui__dv_slice_width(ctx, text, run_s, p, rfs);
                        egui__dv_paint_slice(ctx, buf, stride, tile, clip,
                                             dv_clamp_i16(pen_x), ly,
                                             text + run_s, p - run_s, fs, line_fg, line_bold);
                        pen_x += sw;
                    }
                }
            }
        } else if (mode == DV_WALK_HIT && !hit_found && line_idx == target_line) {
            int32_t rel_x = (int32_t)hit_x - x0;
            uint32_t cur = line_start;
            int32_t acc = 0;
            bool hit_bold = cur_bold;
            if (rel_x <= 0) {
                res.hit_off = line_start;
            } else {
                while (cur < line_end) {
                    uint32_t sgr_next = 0u;
                    if (text[cur] == '\x1b' &&
                        dv_ansi_parse_sgr(text, cur, line_end, &sgr_next,
                                          (GuiColor *)0, &hit_bold, fg, is_dark_bg)) {
                        cur = sgr_next;
                        continue;
                    }
                    uint8_t hfs = fs;
#if EGUI_DESKTOP
                    if (hit_bold && ctx->font_backend) hfs = (uint8_t)(fs | EGUI_FONT_BOLD);
#endif
                    uint16_t clen = 0u;
                    int16_t cw = egui__dv_cp_width_bounded(ctx, text, line_end, cur, &clen, hfs);
                    if (clen == 0u) break;
                    if (acc + cw / 2 >= rel_x) break;
                    acc += cw;
                    cur += clen;
                }
                res.hit_off = cur;
            }
            hit_found = true;
            break;
        }

        line_idx++;
        if (next_off > text_len) break;
        uint32_t new_off = (next_off <= off) ? (line_end + 1u) : next_off;
        /* Keep SGR state exact at the next line start across all walk modes. */
        uint32_t sp = line_start;
        while (sp < new_off && sp < text_len) {
            uint32_t sgr_next = 0u;
            if (text[sp] == '\x1b' &&
                dv_ansi_parse_sgr(text, sp, text_len, &sgr_next,
                                  &cur_fg, &cur_bold, fg, is_dark_bg)) {
                sp = sgr_next;
            } else {
                sp++;
            }
        }
        off = new_off;
        if (off == text_len && forced_nl) {
            line_idx++;
            break;
        }
    }

    if (mode == DV_WALK_HIT && !hit_found) res.hit_off = text_len;
    res.total_h = (line_idx > 0) ? (int32_t)line_idx * lh : lh;
    return res;
}

/**
 * Copy `src[start..end)` to `dst[0..cap)` stripping valid ANSI SGR escape sequences.
 * Used when copying tool-call output selections to the clipboard.
 */
uint32_t egui__dv_ansi_copy_clean(const char *src, uint32_t start, uint32_t end,
                                  char *dst, uint32_t cap, bool *out_truncated)
{
    if (out_truncated) *out_truncated = false;
    if (!src || !dst || cap == 0u || start >= end) return 0u;
    uint32_t out = 0u;
    uint32_t p = start;
    while (p < end && out < cap) {
        uint32_t sgr_next = 0u;
        if (src[p] == '\x1b' &&
            dv_ansi_parse_sgr(src, p, end, &sgr_next, (GuiColor *)0, (bool *)0, 0u, false)) {
            p = sgr_next;
            continue;
        }
        uint8_t clen = dv_utf8_char_len((uint8_t)src[p]);
        if (clen == 0u) clen = 1u;
        if (p + clen > end) clen = 1u;
        else {
            for (uint8_t k = 1u; k < clen; k++) {
                if (((uint8_t)src[p + k] & 0xC0u) != 0x80u) {
                    clen = 1u;
                    break;
                }
            }
        }
        if (out + clen > cap) {
            if (out_truncated) *out_truncated = true;
            break;
        }
        for (uint8_t k = 0u; k < clen; k++) dst[out + k] = src[p + k];
        out += clen;
        p += clen;
    }
    if (out_truncated && !*out_truncated && p < end) {
        while (p < end) {
            uint32_t sgr_next = 0u;
            if (src[p] == '\x1b' &&
                dv_ansi_parse_sgr(src, p, end, &sgr_next, (GuiColor *)0, (bool *)0, 0u, false)) {
                p = sgr_next;
                continue;
            }
            *out_truncated = true;
            break;
        }
    }
    return out;
}

#else
typedef int egui_disabled_tu_docview_blocks_t;
#endif /* EGUI_USE_DOCVIEW */


