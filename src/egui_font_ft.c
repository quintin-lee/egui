/*
 * egui_font_ft.c - PC desktop FreeType2 + Fontconfig UTF-8 font renderer.
 * Supports multi-size glyphs, ASCII + CJK fallback, and 8-bit AA alpha blending.
 */
#include "egui_ft.h"

#if EGUI_DESKTOP && defined(EGUI_USE_FREETYPE)

#include <ft2build.h>
#include FT_FREETYPE_H

#ifdef EGUI_HAVE_FONTCONFIG
#include <fontconfig/fontconfig.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FT_CACHE_BUCKETS 512u
#define FT_CACHE_WAYS    2u

typedef struct {
    uint32_t cp;
    uint8_t size;
    bool valid;
    uint8_t lru;
    uint8_t *alpha;
    uint16_t w;
    uint16_t h;
    int16_t left;
    int16_t top;
    int16_t advance;
} FtGlyphEntry;

struct EguiFtEngine {
    FT_Library ft;
    FT_Face primary;
    FT_Face cjk;
    uint8_t primary_px;
    uint8_t cjk_px;
    char *primary_path;
    char *cjk_path;
    FtGlyphEntry cache[FT_CACHE_BUCKETS * FT_CACHE_WAYS];
    GuiFontBackend backend;
};

static char *dup_str(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static bool file_exists(const char *p)
{
    if (!p || !p[0]) return false;
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static char *discover_font(const char *fc_query, const char *const *fallbacks, size_t fallback_cnt)
{
#ifdef EGUI_HAVE_FONTCONFIG
    FcConfig *cfg = FcInitLoadConfigAndFonts();
    if (cfg) {
        FcPattern *pat = FcNameParse((const FcChar8 *)fc_query);
        if (pat) {
            FcConfigSubstitute(cfg, pat, FcMatchPattern);
            FcDefaultSubstitute(pat);
            FcResult res = FcResultNoMatch;
            FcPattern *match = FcFontMatch(cfg, pat, &res);
            if (match) {
                FcChar8 *file = NULL;
                if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
                    char *out = dup_str((const char *)file);
                    FcPatternDestroy(match);
                    FcPatternDestroy(pat);
                    FcConfigDestroy(cfg);
                    if (out) return out;
                }
                FcPatternDestroy(match);
            }
            FcPatternDestroy(pat);
        }
        FcConfigDestroy(cfg);
    }
#else
    (void)fc_query;
#endif
    for (size_t i = 0; i < fallback_cnt; i++) {
        if (file_exists(fallbacks[i])) return dup_str(fallbacks[i]);
    }
    return NULL;
}

static uint8_t norm_px(uint8_t font_size)
{
    if (font_size == 0) return 14;
    if (font_size < 8) return 8;
    if (font_size > 96) return 96;
    return font_size;
}

static uint32_t utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    if (!s || !s[0]) return 0;
    uint32_t c0 = s[0];
    if (c0 < 0x80u) {
        *p = (const char *)(s + 1);
        return c0;
    }
    if ((c0 & 0xE0u) == 0xC0u && (s[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((c0 & 0x1Fu) << 6) | (s[1] & 0x3Fu);
        *p = (const char *)(s + 2);
        return cp >= 0x80u ? cp : 0xFFFDu;
    }
    if ((c0 & 0xF0u) == 0xE0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((c0 & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu);
        *p = (const char *)(s + 3);
        return cp >= 0x800u ? cp : 0xFFFDu;
    }
    if ((c0 & 0xF8u) == 0xF0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u &&
        (s[3] & 0xC0u) == 0x80u) {
        uint32_t cp = ((c0 & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
                      ((uint32_t)(s[2] & 0x3Fu) << 6) | (s[3] & 0x3Fu);
        *p = (const char *)(s + 4);
        return cp <= 0x10FFFFu ? cp : 0xFFFDu;
    }
    *p = (const char *)(s + 1);
    return 0xFFFDu;
}

static void ensure_face_px(FT_Face face, uint8_t *cur_px, uint8_t px)
{
    if (!face || *cur_px == px) return;
    if (FT_Set_Pixel_Sizes(face, 0, px) == 0) *cur_px = px;
}

static const FtGlyphEntry *fetch_glyph(EguiFtEngine *eng, uint32_t cp, uint8_t px)
{
    uint32_t b = ((cp * 2654435761u) ^ (uint32_t)px) & (FT_CACHE_BUCKETS - 1u);
    FtGlyphEntry *slot0 = &eng->cache[b * FT_CACHE_WAYS];
    FtGlyphEntry *slot1 = slot0 + 1;

    if (slot0->valid && slot0->cp == cp && slot0->size == px) {
        slot0->lru = 1;
        slot1->lru = 0;
        return slot0;
    }
    if (slot1->valid && slot1->cp == cp && slot1->size == px) {
        slot1->lru = 1;
        slot0->lru = 0;
        return slot1;
    }

    FtGlyphEntry *dst = (!slot0->valid || (slot1->valid && slot0->lru == 0)) ? slot0 : slot1;
    FtGlyphEntry *other = (dst == slot0) ? slot1 : slot0;
    free(dst->alpha);
    memset(dst, 0, sizeof(*dst));
    dst->cp = cp;
    dst->size = px;
    dst->valid = true;
    dst->lru = 1;
    other->lru = 0;

    FT_Face face = eng->primary;
    FT_UInt gi = face ? FT_Get_Char_Index(face, cp) : 0;
    if (gi == 0 && eng->cjk) {
        FT_UInt cgi = FT_Get_Char_Index(eng->cjk, cp);
        if (cgi != 0) {
            face = eng->cjk;
            gi = cgi;
        }
    }
    if (gi == 0 && cp != '?') {
        if (eng->primary) {
            face = eng->primary;
            gi = FT_Get_Char_Index(face, '?');
        } else if (eng->cjk) {
            face = eng->cjk;
            gi = FT_Get_Char_Index(face, '?');
        }
    }
    if (!face) {
        dst->advance = (int16_t)(px / 2);
        return dst;
    }

    if (face == eng->primary) ensure_face_px(face, &eng->primary_px, px);
    else ensure_face_px(face, &eng->cjk_px, px);

    if (FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT | FT_LOAD_TARGET_NORMAL) != 0) {
        dst->advance = (int16_t)(px / 2);
        return dst;
    }
    if (face->glyph->format != FT_GLYPH_FORMAT_BITMAP) {
        if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            dst->advance = (int16_t)(px / 2);
            return dst;
        }
    }

    FT_GlyphSlot gs = face->glyph;
    dst->advance = (int16_t)((gs->advance.x + 32) >> 6);
    if (dst->advance < 0) dst->advance = 0;
    dst->left = (int16_t)gs->bitmap_left;
    dst->top = (int16_t)gs->bitmap_top;

    unsigned int bw = gs->bitmap.width;
    unsigned int bh = gs->bitmap.rows;
    if (bw > 0 && bh > 0 && gs->bitmap.buffer) {
        size_t total = (size_t)bw * (size_t)bh;
        uint8_t *alpha = (uint8_t *)malloc(total);
        if (alpha) {
            int pitch = gs->bitmap.pitch;
            for (unsigned int y = 0; y < bh; y++) {
                const uint8_t *src_row =
                    gs->bitmap.buffer + ((pitch >= 0) ? (size_t)y * (size_t)pitch
                                                      : (size_t)(bh - 1u - y) * (size_t)(-pitch));
                uint8_t *dst_row = alpha + (size_t)y * bw;
                if (gs->bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
                    for (unsigned int x = 0; x < bw; x++) {
                        uint8_t bit =
                            (uint8_t)(((unsigned int)src_row[x >> 3] >> (7u - (x & 7u))) & 1u);
                        dst_row[x] = bit ? 255u : 0u;
                    }
                } else {
                    memcpy(dst_row, src_row, bw);
                }
            }
            dst->alpha = alpha;
            dst->w = (uint16_t)bw;
            dst->h = (uint16_t)bh;
        }
    }
    return dst;
}

static void face_metrics(EguiFtEngine *eng, uint8_t px, int16_t *ascender, int16_t *line_h)
{
    FT_Face ref = eng->primary ? eng->primary : eng->cjk;
    if (!ref) {
        *ascender = (int16_t)px;
        *line_h = (int16_t)(px + 4);
        return;
    }
    if (ref == eng->primary) ensure_face_px(ref, &eng->primary_px, px);
    else ensure_face_px(ref, &eng->cjk_px, px);
    int16_t asc = (int16_t)((ref->size->metrics.ascender + 32) >> 6);
    int16_t lh = (int16_t)((ref->size->metrics.height + 32) >> 6);
    if (asc <= 0) asc = (int16_t)px;
    if (lh < (int16_t)px) lh = (int16_t)(px + 4);
    *ascender = asc;
    *line_h = lh;
}

static int16_t ft_line_height_cb(void *user, uint8_t font_size)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    int16_t asc = 0, lh = 0;
    face_metrics(eng, norm_px(font_size), &asc, &lh);
    return lh;
}

static void ft_measure_cb(void *user, const char *utf8, uint8_t font_size, int16_t *w, int16_t *h)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    uint8_t px = norm_px(font_size);
    int16_t asc = 0, lh = 0;
    face_metrics(eng, px, &asc, &lh);
    int32_t total = 0;
    const char *p = utf8;
    while (p && *p) {
        uint32_t cp = utf8_next(&p);
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px);
        total += g->advance;
    }
    if (total > 32767) total = 32767;
    if (w) *w = (int16_t)total;
    if (h) *h = lh;
}

static int16_t ft_caret_x_cb(void *user, const char *utf8, uint16_t byte_pos, uint8_t font_size)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    if (!utf8 || byte_pos == 0) return 0;
    uint8_t px = norm_px(font_size);
    int32_t total = 0;
    const char *p = utf8;
    const char *end = utf8 + byte_pos;
    while (*p && p < end) {
        const char *prev = p;
        uint32_t cp = utf8_next(&p);
        if (p > end) {
            (void)prev;
            break;
        }
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px);
        total += g->advance;
    }
    if (total > 32767) total = 32767;
    return (int16_t)total;
}

static uint16_t ft_hit_byte_cb(void *user, const char *utf8, int16_t target_x, uint8_t font_size)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    if (!utf8 || target_x <= 0) return 0;
    uint8_t px = norm_px(font_size);
    int32_t cur_x = 0;
    const char *p = utf8;
    while (*p) {
        const char *char_start = p;
        uint32_t cp = utf8_next(&p);
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px);
        if (target_x < cur_x + g->advance / 2) return (uint16_t)(char_start - utf8);
        cur_x += g->advance;
    }
    return (uint16_t)(p - utf8);
}

static GuiColor blend_text_px(GuiColor dst, GuiColor src, uint8_t cov)
{
    uint32_t src_a = (src >> 24) & 0xFFu;
    uint32_t eff_a = (src_a * (uint32_t)cov + 127u) / 255u;
    if (eff_a == 0u) return dst;
    if (eff_a >= 255u) return src | 0xFF000000u;
    uint32_t inv_a = 255u - eff_a;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    uint32_t r = (sr * eff_a + dr * inv_a + 127u) / 255u;
    uint32_t g = (sg * eff_a + dg * inv_a + 127u) / 255u;
    uint32_t b = (sb * eff_a + db * inv_a + 127u) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void ft_paint_cb(void *user, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                        const char *utf8, uint8_t font_size, GuiColor color)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    if (!buf || !tile || !clip || !utf8 || !utf8[0]) return;
    if (((color >> 24) & 0xFFu) == 0u) return;

    uint8_t px = norm_px(font_size);
    int16_t asc = 0, lh = 0;
    face_metrics(eng, px, &asc, &lh);
    int16_t base_y = (int16_t)(pen_y + asc);
    int32_t cur_x = pen_x;

    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px);
        if (cur_x > clip->x2 + px) break;
        if (g->alpha && g->w > 0 && g->h > 0) {
            int16_t gx1 = (int16_t)(cur_x + g->left);
            int16_t gy1 = (int16_t)(base_y - g->top);
            int16_t gx2 = (int16_t)(gx1 + (int16_t)g->w - 1);
            int16_t gy2 = (int16_t)(gy1 + (int16_t)g->h - 1);
            int16_t rx1 = gx1 > clip->x1 ? gx1 : clip->x1;
            int16_t ry1 = gy1 > clip->y1 ? gy1 : clip->y1;
            int16_t rx2 = gx2 < clip->x2 ? gx2 : clip->x2;
            int16_t ry2 = gy2 < clip->y2 ? gy2 : clip->y2;
            if (rx1 <= rx2 && ry1 <= ry2) {
                for (int16_t sy = ry1; sy <= ry2; sy++) {
                    const uint8_t *arow = g->alpha + (size_t)(sy - gy1) * g->w;
                    GuiColor *drow = buf + (int32_t)(sy - tile->y1) * stride;
                    for (int16_t sx = rx1; sx <= rx2; sx++) {
                        uint8_t cov = arow[sx - gx1];
                        if (cov) drow[sx - tile->x1] = blend_text_px(drow[sx - tile->x1], color, cov);
                    }
                }
            }
        }
        cur_x += g->advance;
    }
}

EguiFtEngine *egui_ft_create(const char *primary_ttf, const char *fallback_cjk_ttf)
{
    static const char *const prim_fallbacks[] = {
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/gnu-free/FreeSans.ttf",
    };
    static const char *const cjk_fallbacks[] = {
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Medium.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc",
    };

    EguiFtEngine *eng = (EguiFtEngine *)calloc(1, sizeof(*eng));
    if (!eng) return NULL;
    if (FT_Init_FreeType(&eng->ft) != 0) {
        free(eng);
        return NULL;
    }

    eng->primary_path = primary_ttf ? dup_str(primary_ttf)
                                    : discover_font("sans-serif", prim_fallbacks,
                                                    sizeof(prim_fallbacks) / sizeof(prim_fallbacks[0]));
    eng->cjk_path = fallback_cjk_ttf
                        ? dup_str(fallback_cjk_ttf)
                        : discover_font(":lang=zh:family=sans-serif", cjk_fallbacks,
                                        sizeof(cjk_fallbacks) / sizeof(cjk_fallbacks[0]));

    if (eng->primary_path && FT_New_Face(eng->ft, eng->primary_path, 0, &eng->primary) != 0) {
        eng->primary = NULL;
    }
    if (eng->cjk_path &&
        (!eng->primary_path || strcmp(eng->cjk_path, eng->primary_path) != 0) &&
        FT_New_Face(eng->ft, eng->cjk_path, 0, &eng->cjk) != 0) {
        eng->cjk = NULL;
    }
    if (!eng->primary && eng->cjk) {
        eng->primary = eng->cjk;
        eng->cjk = NULL;
    }
    if (!eng->primary) {
        egui_ft_destroy(eng);
        return NULL;
    }

    eng->backend.user = eng;
    eng->backend.measure = ft_measure_cb;
    eng->backend.line_height = ft_line_height_cb;
    eng->backend.caret_x = ft_caret_x_cb;
    eng->backend.hit_byte = ft_hit_byte_cb;
    eng->backend.paint = ft_paint_cb;
    return eng;
}

void egui_ft_destroy(EguiFtEngine *eng)
{
    if (!eng) return;
    for (size_t i = 0; i < sizeof(eng->cache) / sizeof(eng->cache[0]); i++) {
        free(eng->cache[i].alpha);
    }
    if (eng->cjk) FT_Done_Face(eng->cjk);
    if (eng->primary) FT_Done_Face(eng->primary);
    if (eng->ft) FT_Done_FreeType(eng->ft);
    free(eng->primary_path);
    free(eng->cjk_path);
    free(eng);
}

const GuiFontBackend *egui_ft_backend(EguiFtEngine *eng)
{
    return eng ? &eng->backend : NULL;
}

#else

EguiFtEngine *egui_ft_create(const char *primary_ttf, const char *fallback_cjk_ttf)
{
    (void)primary_ttf;
    (void)fallback_cjk_ttf;
    return NULL;
}

void egui_ft_destroy(EguiFtEngine *eng)
{
    (void)eng;
}

const GuiFontBackend *egui_ft_backend(EguiFtEngine *eng)
{
    (void)eng;
    return NULL;
}

#endif
