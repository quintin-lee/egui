/*
 * egui_docview_internal.h - internal shared types, inline helpers, and
 *                           cross-TU declarations for TAG_DOCVIEW.
 */
#ifndef EGUI_DOCVIEW_INTERNAL_H
#define EGUI_DOCVIEW_INTERNAL_H

#include "core/egui_internal.h"
#include <string.h>

#define DV_DOC_GAP     (EGUI_DESKTOP ? 8 : 6)
#define DV_MIN_COL_W   24
#define DV_MAX_INT32   2147483000
#define DV_CODE_PAD    3
#define DV_MD_MAX_DEPTH 4u
#define DV_MD_MAX_SPAN  1024u

#define DV_RUN_BOLD   0x01u
#define DV_RUN_ITALIC 0x02u
#define DV_RUN_CODE   0x04u
#define DV_RUN_STRIKE 0x08u
#define DV_RUN_LINK   0x10u

typedef struct {
    uint32_t link_s;
    uint32_t url_off;
    uint32_t url_len;
    uint32_t lbl_off;
    uint32_t lbl_len;
} DvLinkInfo;

typedef struct {
    uint32_t off;
    uint32_t len;
    DvLinkInfo link;
    uint8_t style;
} DvInlineRun;

typedef enum {
    DV_WALK_MEASURE = 0,
    DV_WALK_PAINT   = 1,
    DV_WALK_HIT     = 2
} DvWalkMode;

typedef struct {
    int32_t total_h;
    int16_t box_x1_rel;
    int16_t box_x2_rel;
    int16_t text_x_rel;
    int32_t text_y_rel;
    int16_t text_w;
    int32_t text_h;
    uint8_t text_fs;
    bool text_bold;
    bool has_text;
    bool collapsed;
    int32_t hdr_h;
    int16_t copy_x1_rel;
    int32_t copy_y1_rel;
    int16_t copy_x2_rel;
    int32_t copy_y2_rel;
    bool has_copy;
    uint8_t action_count;
    int16_t action_x1_rel[EGUI_DOC_MAX_ACTIONS];
    int16_t action_x2_rel[EGUI_DOC_MAX_ACTIONS];
    int32_t action_y1_rel;
    int32_t action_y2_rel;
    int16_t img_x_rel;
    int32_t img_y_rel;
    int16_t img_w;
    int16_t img_h;
} DvBlockMetrics;
/* Word-wrapping walker shared across measure, paint, and hit-test. */
typedef struct {
    int32_t total_h;
    int16_t max_line_w;
    uint32_t hit_off;
    bool hit_is_link;
    DvLinkInfo hit_link;
} DvWalkRes;
typedef void (*DvRunEmitFn)(const DvInlineRun *run, void *user);
#define DV_TABLE_MAX_COLS 12u

typedef enum {
    DV_ALIGN_LEFT = 0,
    DV_ALIGN_CENTER = 1,
    DV_ALIGN_RIGHT = 2
} DvColAlign;

static inline int16_t dv_clamp_i16(int64_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

static inline uint32_t dv_slice_len(const char *p, uint32_t len)
{
    if (!p) return 0u;
    if (len > 0u) return len;
    return (uint32_t)strlen(p);
}

static inline uint16_t dv_title_len(const char *p, uint16_t len)
{
    if (!p) return 0u;
    if (len > 0u) return len;
    size_t n = strlen(p);
    return (n > 65535u) ? 65535u : (uint16_t)n;
}

static inline uint8_t dv_utf8_char_len(uint8_t b)
{
    if (b < 0x80u) return 1u;
    if ((b & 0xE0u) == 0xC0u) return 2u;
    if ((b & 0xF0u) == 0xE0u) return 3u;
    if ((b & 0xF8u) == 0xF0u) return 4u;
    return 1u;
}

static inline bool dv_is_dark_color(GuiColor c)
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

static inline uint32_t md_line_end(const char *src, uint32_t len, uint32_t pos, uint32_t *out_next)
{
    uint32_t p = pos;
    while (p < len && src[p] != '\n' && src[p] != '\r') p++;
    uint32_t next = p;
    if (next < len && src[next] == '\r') next++;
    if (next < len && src[next] == '\n') next++;
    *out_next = next;
    return p;
}

static inline uint32_t md_skip_hs(const char *src, uint32_t pos, uint32_t end)
{
    while (pos < end && (src[pos] == ' ' || src[pos] == '\t')) pos++;
    return pos;
}

static inline uint32_t md_trim_right(const char *src, uint32_t start, uint32_t end)
{
    while (end > start && (src[end - 1u] == ' ' || src[end - 1u] == '\t')) end--;
    return end;
}

static inline uint32_t dv_fmt_u32(uint32_t v, char *buf, uint32_t cap)
{
    if (!buf || cap <= 1u) {
        if (buf && cap == 1u) buf[0] = '\0';
        return 0u;
    }
    char tmp[12];
    uint32_t n = 0u;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v > 0u && n < (uint32_t)sizeof(tmp));
    uint32_t out_n = (n < cap - 1u) ? n : (cap - 1u);
    for (uint32_t i = 0u; i < out_n; i++) {
        buf[i] = tmp[n - 1u - i];
    }
    buf[out_n] = '\0';
    return out_n;
}

static inline bool dv_starts_lit(const char *s, uint32_t len, const char *lit, uint32_t lit_len)
{
    if (!s || len < lit_len) return false;
    for (uint32_t i = 0u; i < lit_len; i++) {
        if (s[i] != lit[i]) return false;
    }
    return true;
}

/* Core text-slice & plain-text walker (egui_docview.c) */
int16_t egui__dv_cp_width_bounded(const GuiCtx *ctx, const char *text, uint32_t text_len,
                                  uint32_t off, uint16_t *out_clen, uint8_t fs);
int32_t egui__dv_slice_width(const GuiCtx *ctx, const char *text, uint32_t start,
                             uint32_t end, uint8_t fs);
void egui__dv_paint_slice(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                          const GuiRect *tile, const GuiRect *clip,
                          int16_t pen_x, int16_t pen_y,
                          const char *text, uint32_t len, uint8_t fs,
                          GuiColor color, bool bold);
DvWalkRes egui__dv_text_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t text_len,
                             uint8_t fs, int16_t max_w, bool bold,
                             GuiColor fg, bool has_sel,
                             uint32_t sel_a, uint32_t sel_b, GuiColor sel_bg,
                             GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t x0, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64);
DvWalkRes egui__dv_text_walk_ex(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                                DvWalkMode mode, const char *text, uint32_t text_len,
                                uint8_t fs, int16_t max_w, bool bold,
                                GuiColor fg, bool has_sel,
                                uint32_t sel_a, uint32_t sel_b, GuiColor sel_bg,
                                GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip,
                                int16_t x0, int64_t y0_64,
                                int16_t hit_x, int64_t hit_y64);
bool egui__dv_ci_match_at(const char *hay, uint32_t hay_len, uint32_t pos,
                          const char *needle, uint16_t nlen);
void egui__dv_paint_search_range(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                                 const char *text, uint32_t text_len,
                                 uint32_t range_start, uint32_t range_end,
                                 uint8_t fs, int16_t x0, int16_t ly, int16_t ly2,
                                 GuiColor *buf, int16_t stride,
                                 const GuiRect *tile, const GuiRect *clip);

/* Inline Markdown scanner & walker (egui_docview_md.c) */
bool egui__dv_use_inline_md(const GuiDocViewSlot *s, const GuiDocBlock *b);
bool egui__dv_has_md_special(const char *text, uint32_t len);
void egui__dv_md_scan_range(const char *text, uint32_t start, uint32_t end,
                            uint8_t style, const DvLinkInfo *link, uint8_t depth,
                            DvRunEmitFn emit, void *user);
DvWalkRes egui__dv_walk_block_text(const GuiCtx *ctx, const GuiDocViewSlot *s,
                                   const GuiDocBlock *b, DvWalkMode mode,
                                   const char *text, uint32_t text_len,
                                   uint8_t fs, int16_t max_w, bool bold,
                                   GuiColor fg, bool is_dark_bg,
                                   bool hover_link_active, uint32_t hover_link_s,
                                   bool has_sel, uint32_t sel_a, uint32_t sel_b,
                                   GuiColor sel_bg, GuiColor *buf, int16_t stride,
                                   const GuiRect *tile, const GuiRect *clip,
                                   int16_t x0, int64_t y0_64,
                                   int16_t hit_x, int64_t hit_y64);

/* Diff, GFM table, syntax-highlighted code & ANSI walkers (egui_docview_blocks.c) */
typedef enum {
    DV_LANG_NONE = 0,
    DV_LANG_C = 1,
    DV_LANG_PY = 2,
    DV_LANG_JS = 3,
    DV_LANG_JSON = 4,
    DV_LANG_SH = 5,
    DV_LANG_RUST = 6
} DvSyntaxLang;

DvSyntaxLang egui__dv_detect_lang(const char *title, uint16_t title_len);
void egui__dv_paint_code_line(const GuiCtx *ctx, GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t x0, int16_t ly,
                              const char *line, uint32_t len, uint8_t fs,
                              GuiColor def_fg, DvSyntaxLang lang,
                              bool *io_in_block_comment);
DvWalkRes egui__dv_code_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t text_len,
                             uint8_t fs, int16_t max_w,
                             GuiColor fg, DvSyntaxLang lang,
                             bool has_sel, uint32_t sel_a, uint32_t sel_b,
                             GuiColor sel_bg, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t x0, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64);
DvWalkRes egui__dv_code_walk_ex(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                                DvWalkMode mode, const char *text, uint32_t text_len,
                                uint8_t fs, int16_t max_w,
                                GuiColor fg, DvSyntaxLang lang,
                                bool has_sel, uint32_t sel_a, uint32_t sel_b,
                                GuiColor sel_bg, GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip,
                                int16_t x0, int64_t y0_64,
                                int16_t hit_x, int64_t hit_y64);
DvWalkRes egui__dv_ansi_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t text_len,
                             uint8_t fs, int16_t max_w,
                             GuiColor fg, bool is_dark_bg,
                             bool has_sel, uint32_t sel_a, uint32_t sel_b,
                             GuiColor sel_bg, GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t x0, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64);
uint32_t egui__dv_ansi_copy_clean(const char *src, uint32_t start, uint32_t end,
                                  char *dst, uint32_t cap);
void egui__dv_diff_stats(const char *text, uint32_t len, uint32_t *out_add, uint32_t *out_del);
int16_t egui__dv_diff_gutter_w(const GuiCtx *ctx, int16_t cw, uint8_t hdr_fs);
DvWalkRes egui__dv_diff_walk(const GuiCtx *ctx, DvWalkMode mode,
                             const char *text, uint32_t tlen,
                             uint8_t code_fs, uint8_t hdr_fs,
                             int16_t cw, bool has_sel,
                             uint32_t sel_a, uint32_t sel_b,
                             GuiColor *buf, int16_t stride,
                             const GuiRect *tile, const GuiRect *clip,
                             int16_t card_x1, int64_t y0_64,
                             int16_t hit_x, int64_t hit_y64);
bool egui__dv_table_has_unescaped_pipe(const char *s, uint32_t a, uint32_t b);
uint32_t egui__dv_table_split_row(const char *s, uint32_t ls, uint32_t le,
                                  uint32_t out_cs[DV_TABLE_MAX_COLS],
                                  uint32_t out_ce[DV_TABLE_MAX_COLS]);
bool egui__dv_table_parse_sep(const char *s, uint32_t ls, uint32_t le,
                              DvColAlign out_align[DV_TABLE_MAX_COLS],
                              uint32_t *out_ncols);
DvWalkRes egui__dv_table_walk(const GuiCtx *ctx, DvWalkMode mode,
                              const char *text, uint32_t tlen,
                              uint8_t fs, int16_t cw, GuiColor fg, bool is_dark,
                              bool has_sel, uint32_t sel_a, uint32_t sel_b,
                              GuiColor sel_bg, GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip,
                              int16_t card_x1, int64_t y0_64,
                              int16_t hit_x, int64_t hit_y64);

/* Core layout/cache/selection helpers shared with egui_docview_input.c */
GuiDocViewSlot *egui__dv_find_slot(GuiCtx *ctx, GuiIdx idx);
const GuiDocViewSlot *egui__dv_find_slot_c(const GuiCtx *ctx, GuiIdx idx);
GuiDocViewSlot *egui__dv_ensure_slot(GuiCtx *ctx, GuiIdx idx);
bool egui__dv_block_collapsed_raw(const GuiDocViewSlot *s, uint32_t bi);
void egui__dv_set_block_collapsed_raw(GuiDocViewSlot *s, uint32_t bi, bool collapsed);
bool egui__dv_geometry(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                       int16_t *out_cx1, int16_t *out_cw, int16_t *out_pad_y,
                       uint8_t *out_base_fs, CssComputed *out_st);
void egui__dv_block_metrics(const GuiCtx *ctx, const GuiDocViewSlot *s, uint32_t bi,
                            int16_t cw, uint8_t base_fs, DvBlockMetrics *out);
int32_t egui__dv_compute_total_h(const GuiCtx *ctx, const GuiDocViewSlot *s,
                                 int16_t cw, int16_t pad_y, uint8_t base_fs);
void egui__dv_find_start_block(const GuiDocViewSlot *s, int16_t cw, int16_t pad_y,
                               uint8_t base_fs, int32_t target_y,
                               uint32_t *out_bi, int64_t *out_y);
int32_t egui__dv_max_scroll(const GuiCtx *ctx, GuiIdx idx, const GuiDocViewSlot *s,
                            GuiRect *out_body, int32_t *out_total_h);
void egui__dv_sync_scroll(GuiCtx *ctx, GuiIdx idx, GuiDocViewSlot *s, bool pin_if_sticky);
bool egui__dv_has_nonempty_sel(const GuiDocViewSlot *s,
                               uint32_t *out_sb, uint32_t *out_so,
                               uint32_t *out_eb, uint32_t *out_eo);

#endif /* EGUI_DOCVIEW_INTERNAL_H */
