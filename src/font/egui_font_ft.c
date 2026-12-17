/*
 * egui_font_ft.c - PC desktop FreeType2 + Fontconfig UTF-8 font renderer.
 *
 * Supports multi-size glyphs, ASCII + CJK fallback, and 8-bit AA alpha
 * blending.  This file implements the EguiFontBackend callback vtable
 * (measure, line_height, caret_x, hit_byte, paint) used by egui_font.c
 * when a desktop FreeType engine is attached to a GuiCtx; on embedded or
 * no-FT builds the #else block provides inert stubs so callers can still
 * link unchanged.
 *
 * Architecture:
 *  - One EguiFtEngine owns an FT_Library, two faces (primary + optional
 *    CJK fallback), a small 2-way set-associative LRU glyph cache, and
 *    the backend vtable.
 *  - Each cache entry holds one rendered glyph (8-bit alpha bitmap,
 *    left/top offsets, advance width) for a (codepoint, pixel size)
 *    pair.  Misses render via FreeType and evict the LRU way of the
 *    bucket selected by a (cp, px) hash.
 *  - All pixel sizes are clamped by norm_px to [8, 96]; each face
 *    caches its current pixel size so FreeType only re-hints when the
 *    requested size changes.
 *  - CJK fallback: any codepoint missing from the primary face is
 *    looked up in the CJK face; '?' is the final fallback for
 *    unrenderable codepoints.
 */
#include "egui/ft.h"
#include "core/egui_internal.h"

#if EGUI_DESKTOP && defined(EGUI_USE_FREETYPE)

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H

#ifdef EGUI_HAVE_FONTCONFIG
#include <fontconfig/fontconfig.h>
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Glyph cache geometry.  1024 buckets x 2 ways = 2048 entries.  Each
 * entry carries the rendered bitmap (malloc'd, freed on eviction or
 * destroy) plus metadata.  The bucket index is (cp * 2654435761u ^ px)
 * & 1023 — a Fibonacci hash on the codepoint mixed with the pixel size,
 * so the same char at two sizes lands in different buckets and the
 * cache naturally supports multi-size rendering without thrashing.
 */
#define FT_CACHE_BUCKETS 1024u
#define FT_CACHE_WAYS    2u

/*
 * FtGlyphEntry - one (codepoint, pixel-size) pair's rendered glyph plus
 * bookkeeping for the LRU cache.
 *
 * Fields:
 * - cp: the codepoint this entry was rendered for.
 * - size: pixel size in px (post norm_px clamp).
 * - valid: true when cp/size/alpha/advance belong to a real render; a
 *      zeroed or invalid entry is a cold cache slot.
 * - lru: 1 if this entry was the most recently touched of its bucket's
 *      two ways; 0 means it is the eviction candidate on a miss.  The
 *      two ways of a bucket always have opposite lru values after any
 *      access, which is the invariant fetch_glyph relies on to pick
 *      the eviction target in O(1).
 * - alpha: malloc'd row-major 8-bit coverage bitmap of w x h bytes;
 *      NULL when the glyph has no raster (empty advance-only slot, or
 *      malloc failure).  Owned by this entry; freed on eviction and
 *      on egui_ft_destroy.
 * - w, h: bitmap dimensions in pixels (0 when no bitmap).
 * - left, top: FreeType bitmap_left / bitmap_top — offsets from the pen
 *      (baseline) to the top-left of the bitmap.  Both can be negative
 *      (left) or positive (top, above the baseline).
 * - advance: horizontal advance in pixels ((advance.x + 32) >> 6, the
 *      16.16 fixed-point to px conversion); falls back to px/2 when no
 *      glyph could be rendered, so unrenderable codepoints still
 *      advance the pen and do not stack up at the same x.
 */
typedef struct {
    uint32_t cp;
    uint32_t glyph_idx;
    uint16_t size;
    bool valid;
    uint8_t lru;
    uint8_t face_id; /* 0=none, 1=primary, 2=bold, 3=cjk, 4=mono */
    uint8_t *alpha;
    uint16_t w;
    uint16_t h;
    int16_t left;
    int16_t top;
    int16_t advance;
} FtGlyphEntry;

/*
 * EguiFtEngine - the desktop FreeType engine (public layout in egui_ft.h;
 * fields are internal to this file).
 *
 * - ft: the FreeType library handle (owned).
 * - primary: main face, used for Latin / ASCII / symbols.
 * - cjk: optional CJK fallback face (NULL when no CJK font is available
 *      or when it resolved to the same file as the primary).
 * - primary_px / cjk_px: the pixel size each face is currently set to
 *      (FreeType re-hints on every change, so these track the cached
 *      size so ensure_face_px skips the redundant FT_Set_Pixel_Sizes).
 * - primary_path / cjk_path: malloc'd file paths used to open the
 *      faces (NULL when discovery failed).
 * - cache: the 2-way set-associative glyph cache (FT_CACHE_BUCKETS x
 *      FT_CACHE_WAYS entries, zeroed by calloc).
 * - backend: the GuiFontBackend vtable; its user pointer is set to the
 *      engine itself, so every callback receives the engine as `user`.
 */
struct EguiFtEngine {
    FT_Library ft;
    FT_Face primary;
    FT_Face bold;
    FT_Face cjk;
    FT_Face mono;
    uint16_t primary_px;
    uint16_t bold_px;
    uint16_t cjk_px;
    uint16_t mono_px;
    uint16_t dpi_scale_q8;
    char *primary_path;
    char *bold_path;
    char *cjk_path;
    char *mono_path;
    FT_Long primary_index;
    FT_Long bold_index;
    FT_Long cjk_index;
    FT_Long mono_index;
    FtGlyphEntry cache[FT_CACHE_BUCKETS * FT_CACHE_WAYS];
    GuiFontBackend backend;
};

/*
 * dup_str - malloc'd copy of a NUL-terminated string (NULL-in, NULL-out).
 *
 * s: source string; NULL yields NULL.
 *
 * Used to keep owned copies of font paths so the engine does not alias
 * caller-owned buffers.
 */
static char *dup_str(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

/*
 * file_exists - cheap "can we fopen this path" probe (no stat).
 *
 * p: file path; NULL/empty returns false.
 *
 * Only used on the Fontconfig-less build to pick a usable fallback TTF;
 * the file need not be readable, just openable.
 */
static bool file_exists(const char *p)
{
    if (!p || !p[0]) return false;
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

/** Case-insensitive ASCII string equality helper used when matching Fontconfig family names. */
static bool str_eq_ci(const char *a, const char *b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/*
 * discover_font_indexed - resolve a TTF/TTC path + face index for a font request.
 *
 * fc_query: Fontconfig match string (e.g. "sans-serif" or
 *      ":lang=zh:family=sans-serif") — used only when
 *      EGUI_HAVE_FONTCONFIG is defined.
 * fallbacks, fallback_cnt: an ordered list of well-known absolute TTF
 *      paths to try when Fontconfig is unavailable (or does not match).
 * out_index: optional OUT FreeType face index (e.g. variable font named
 *      instance or TTC subface).
 *
 * Returns a malloc'd path (caller owns, free on destroy) or NULL when
 * nothing could be found.  The Fontconfig path is tried first; the
 * first fallback that exists on disk wins; if neither, NULL.
 */
static char *discover_font_indexed(const char *fc_query, const char *const *fallbacks,
                                   size_t fallback_cnt, FT_Long *out_index)
{
    if (out_index) *out_index = 0;
#ifdef EGUI_HAVE_FONTCONFIG
    if (FcInit()) {
        FcConfig *cfg = FcConfigReference(NULL);
        if (cfg) {
            FcPattern *pat = FcNameParse((const FcChar8 *)fc_query);
            if (pat) {
                FcConfigSubstitute(cfg, pat, FcMatchPattern);
                FcDefaultSubstitute(pat);
                FcResult res = FcResultNoMatch;
                FcPattern *match = FcFontMatch(cfg, pat, &res);
                if (match) {
                    FcChar8 *file = NULL;
                    char *out = NULL;
                    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file &&
                        file_exists((const char *)file)) {
                        int fc_idx = 0;
                        if (out_index &&
                            FcPatternGetInteger(match, FC_INDEX, 0, &fc_idx) == FcResultMatch &&
                            fc_idx > 0) {
                            *out_index = (FT_Long)fc_idx;
                        }
                        out = dup_str((const char *)file);
                    }
                    FcPatternDestroy(match);
                    if (out) {
                        FcPatternDestroy(pat);
                        FcConfigDestroy(cfg);
                        return out;
                    }
                }
                FcPatternDestroy(pat);
            }
            FcConfigDestroy(cfg);
        }
    }
#else
    (void)fc_query;
#endif
    for (size_t i = 0; i < fallback_cnt; i++) {
        if (file_exists(fallbacks[i])) return dup_str(fallbacks[i]);
    }
    return NULL;
}

#ifdef EGUI_HAVE_FONTCONFIG
/**
 * Query Fontconfig in preference order for an exact family match from `families[]`,
 * returning a newly allocated font file path + TTC face index (caller must `free`).
 */
static char *discover_preferred_family(const char *const *families, size_t fam_cnt,
                                       const char *suffix, char *matched_fam, size_t matched_cap,
                                       FT_Long *out_index)
{
    if (matched_fam && matched_cap > 0u) matched_fam[0] = '\0';
    if (out_index) *out_index = 0;
    if (!FcInit()) return NULL;
    FcConfig *cfg = FcConfigReference(NULL);
    if (!cfg) return NULL;

    for (size_t i = 0; i < fam_cnt; i++) {
        char q[128];
        snprintf(q, sizeof(q), "%s%s", families[i], suffix ? suffix : "");
        FcPattern *pat = FcNameParse((const FcChar8 *)q);
        if (!pat) continue;
        FcConfigSubstitute(cfg, pat, FcMatchPattern);
        FcDefaultSubstitute(pat);
        FcResult res = FcResultNoMatch;
        FcPattern *match = FcFontMatch(cfg, pat, &res);
        if (match) {
            FcChar8 *got_fam = NULL;
            FcChar8 *file = NULL;
            if (FcPatternGetString(match, FC_FAMILY, 0, &got_fam) == FcResultMatch && got_fam &&
                str_eq_ci((const char *)got_fam, families[i]) &&
                FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file &&
                file_exists((const char *)file)) {
                int fc_idx = 0;
                if (out_index &&
                    FcPatternGetInteger(match, FC_INDEX, 0, &fc_idx) == FcResultMatch &&
                    fc_idx > 0) {
                    *out_index = (FT_Long)fc_idx;
                }
                if (matched_fam && matched_cap > 0u) {
                    snprintf(matched_fam, matched_cap, "%s", families[i]);
                }
                char *out = dup_str((const char *)file);
                FcPatternDestroy(match);
                FcPatternDestroy(pat);
                FcConfigDestroy(cfg);
                return out;
            }
            FcPatternDestroy(match);
        }
        FcPatternDestroy(pat);
    }
    FcConfigDestroy(cfg);
    return NULL;
}
#endif

/*
 * norm_px - clamp a requested font size into the supported pixel range.
 *
 * font_size: requested size in px.
 *
 * 0 maps to the default 14 px; anything below 8 px is bumped up to 8
 * (FreeType's practical minimum) and anything above 96 is capped at 96
 * (the cache and the tile buffers cannot cope with arbitrarily large
 * glyphs).  Every entry point in this file normalizes before touching a
 * face so the cache key is always a clamped value.
 */
/** Return true if `EGUI_FONT_MONO` modifier bit is set in `font_size`. */
static bool is_mono_size(uint8_t font_size)
{
    return (font_size & EGUI_FONT_MONO) != 0u;
}

/** Return true if `EGUI_FONT_BOLD` modifier bit is set in `font_size`. */
static bool is_bold_size(uint8_t font_size)
{
    return (font_size & EGUI_FONT_BOLD) != 0u;
}

/** Strip modifier bits and clamp point size into `[8, 96]` px (0 maps to 14 px default). */
static uint8_t norm_px(uint8_t font_size)
{
    uint8_t px = (uint8_t)(font_size & EGUI_FONT_SIZE_MASK);
    if (px == 0) return 14;
    if (px < 8) return 8;
    if (px > 96) return 96;
    return px;
}

/*
 * utf8_next - decode one UTF-8 codepoint and advance `*p`.
 *
 * p: IN/OUT pointer to the byte just past the next codepoint to decode
 *      (or the end of the string); on return it points at the byte
 *      past the decoded sequence.
 *
 * Returns the codepoint, or 0 at the end of the string, or U+FFFD (the
 * Unicode replacement character) for any malformed sequence.  Malformed
 * sequences consume only their lead byte so a stray high byte does not
 * skip the rest of the string.  Two-byte sequences that decode below
 * U+0080 and three-byte sequences that decode below U+0800 are also
 * rejected (overlong encodings), as is any four-byte sequence that
 * decodes above U+10FFFF.
 */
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

/*
 * ensure_face_px - set a face's pixel size, only when it actually changed.
 *
 * face: the FT_Face to resize (NULL-safe).
 * cur_px: IN/OUT the pixel size the face is currently set to; on a
 *      successful resize *cur_px is updated to px.
 * px: the desired pixel size.
 *
 * FT_Set_Pixel_Sizes re-hints the face, which is expensive; callers
 * (fetch_glyph / face_metrics) track each face's size through the
 * engine's primary_px / cjk_px fields so the resize is skipped when the
 * size is unchanged.  A failed resize leaves *cur_px alone so the next
 * call retries.
 */
static void ensure_face_px(FT_Face face, uint16_t *cur_px, uint16_t px)
{
    if (!face || *cur_px == px) return;
    if (FT_Set_Pixel_Sizes(face, 0, px) == 0) *cur_px = px;
}

/** Return the engine's Q8 HiDPI scale clamped to `>= 256` (`1.0x`). */
static uint16_t ft_dpi_q8(const EguiFtEngine *eng)
{
    return (eng && eng->dpi_scale_q8 > 256u) ? eng->dpi_scale_q8 : 256u;
}

/** Convert logical font height `px` to physical pixels by Q8 scale `s`, clamped to `[8, 192]`. */
static uint16_t scale_px(uint8_t px, uint16_t s)
{
    if (s <= 256u) return (uint16_t)px;
    uint32_t v = ((uint32_t)px * (uint32_t)s + 128u) >> 8;
    if (v < 8u) v = 8u;
    if (v > 192u) v = 192u;
    return (uint16_t)v;
}

/*
 * fetch_glyph - look up (or render and cache) one glyph.
 *
 * eng: engine; cp: codepoint; px: pixel size (callers pre-clamp via
 *      norm_px).
 *
 * Returns a stable pointer into the engine's cache for (cp, px).  The
 * entry's fields are:
 *  - cp, size: the requested key (always written, even on a render
 *    failure, so a later hit returns the same entry).
 *  - alpha / w / h: the rasterized bitmap (NULL when the glyph has no
 *    ink — e.g. a space — or when rendering / allocation failed).
 *  - left / top: FreeType bitmap offsets relative to the pen baseline.
 *  - advance: horizontal advance in pixels; px/2 when nothing could be
 *    rendered, so unrenderable codepoints still move the pen.
 *
 * Cache lookup: bucket = Fibonacci hash of (cp, px) — the same char at
 * two sizes lives in two different buckets, so switching font sizes
 * does not evict the other size's glyphs.  A 2-way set: each bucket
 * holds two entries with opposite lru flags; a hit marks its entry as
 * the MRU and demotes the other.  A miss picks the entry to evict
 * (the one with lru == 0, preferring the invalid one), frees its
 * bitmap, and re-renders.
 *
 * Render path: the codepoint is looked up in the primary face first,
 * then the CJK face (any missing CJK char), then '?' in whichever face
 * is alive.  Once a glyph index is chosen, the owning face is
 * resized to px (ensure_face_px), the glyph is loaded (hinted, normal
 * mode), and rendered (FT_RENDER_MODE_NORMAL, 8-bit grayscale —
 * FT_GLYPH_FORMAT_BITMAP means FreeType already rasterized during load
 * and the render call is skipped).  The FreeType bitmap is
 * row-major-copied into a malloc'd alpha buffer (MONO bitmaps are
 * unpacked to 0/255, and negative pitch means the rows are stored
 * bottom-up so the copy flips them); w/h/advance are recorded and the
 * entry is returned.
 */
static const FtGlyphEntry *fetch_glyph(EguiFtEngine *eng, uint32_t cp, uint16_t px, bool mono,
                                       bool bold)
{
    uint16_t key_size = (uint16_t)(px | (mono ? 0x8000u : 0u) | (bold ? 0x4000u : 0u));
    uint32_t b = ((cp * 2654435761u) ^ (uint32_t)key_size) & (FT_CACHE_BUCKETS - 1u);
    FtGlyphEntry *slot0 = &eng->cache[b * FT_CACHE_WAYS];
    FtGlyphEntry *slot1 = slot0 + 1;

    // Hit path: a fully-matching (cp, px, mono, bold) entry in either way of this
    // bucket is returned immediately; its way is marked MRU (lru=1) and
    // the other way is demoted (lru=0) so a subsequent miss knows which
    // way to evict.  The opposite-lru invariant is restored on every
    // access, keeping eviction O(1).
    if (slot0->valid && slot0->cp == cp && slot0->size == key_size) {
        slot0->lru = 1;
        slot1->lru = 0;
        return slot0;
    }
    if (slot1->valid && slot1->cp == cp && slot1->size == key_size) {
        slot1->lru = 1;
        slot0->lru = 0;
        return slot1;
    }

    // Miss: pick the eviction target.  Prefer an invalid way; otherwise
    // evict the LRU one (lru == 0).  Free the old bitmap, zero the
    // entry, and stamp the key so a later hit finds the same slot.
    FtGlyphEntry *dst = (!slot0->valid || (slot1->valid && slot0->lru == 0)) ? slot0 : slot1;
    FtGlyphEntry *other = (dst == slot0) ? slot1 : slot0;
    free(dst->alpha);
    memset(dst, 0, sizeof(*dst));
    dst->cp = cp;
    dst->size = key_size;
    dst->valid = true;
    dst->lru = 1;
    other->lru = 0;

    // Resolve the face + glyph index with CJK/mono/bold fallback.
    FT_Face face = NULL;
    FT_UInt gi = 0;
    if (mono && eng->mono) {
        face = eng->mono;
        gi = FT_Get_Char_Index(face, cp);
        if (gi == 0 && eng->cjk) {
            FT_UInt cgi = FT_Get_Char_Index(eng->cjk, cp);
            if (cgi != 0) {
                face = eng->cjk;
                gi = cgi;
            }
        }
        if (gi == 0 && eng->primary) {
            FT_UInt pgi = FT_Get_Char_Index(eng->primary, cp);
            if (pgi != 0) {
                face = eng->primary;
                gi = pgi;
            }
        }
    } else if (bold && eng->bold) {
        face = eng->bold;
        gi = FT_Get_Char_Index(face, cp);
        if (gi == 0 && eng->cjk) {
            FT_UInt cgi = FT_Get_Char_Index(eng->cjk, cp);
            if (cgi != 0) {
                face = eng->cjk;
                gi = cgi;
            }
        }
        if (gi == 0 && eng->primary) {
            FT_UInt pgi = FT_Get_Char_Index(eng->primary, cp);
            if (pgi != 0) {
                face = eng->primary;
                gi = pgi;
            }
        }
    } else {
        face = eng->primary;
        gi = face ? FT_Get_Char_Index(face, cp) : 0;
        if (gi == 0 && eng->cjk) {
            FT_UInt cgi = FT_Get_Char_Index(eng->cjk, cp);
            if (cgi != 0) {
                face = eng->cjk;
                gi = cgi;
            }
        }
    }
    if (gi == 0 && cp != '?') {
        if (mono && eng->mono) {
            face = eng->mono;
            gi = FT_Get_Char_Index(face, '?');
        } else if (bold && eng->bold) {
            face = eng->bold;
            gi = FT_Get_Char_Index(face, '?');
        } else if (eng->primary) {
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

    dst->glyph_idx = (uint32_t)gi;
    dst->face_id = (face == eng->primary) ? 1u
                   : (face == eng->bold)  ? 2u
                   : (face == eng->cjk)   ? 3u
                                          : 4u;

    // Resize the owning face to px only when the cached size differs —
    // re-hinting the whole face on every glyph would be too slow.
    if (face == eng->primary) ensure_face_px(face, &eng->primary_px, px);
    else if (face == eng->bold) ensure_face_px(face, &eng->bold_px, px);
    else if (face == eng->mono) ensure_face_px(face, &eng->mono_px, px);
    else ensure_face_px(face, &eng->cjk_px, px);

    // Load the glyph (hinted) and rasterize to 8-bit grayscale.  Some
    // glyph slots come pre-rasterized (FT_GLYPH_FORMAT_BITMAP), in
    // which case the render call is skipped.
    if (FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) != 0) {
        dst->advance = (int16_t)(px / 2);
        return dst;
    }
    if (bold && face != eng->bold && face->glyph->format != FT_GLYPH_FORMAT_BITMAP) {
        FT_GlyphSlot_Embolden(face->glyph);
    }
    if (face->glyph->format != FT_GLYPH_FORMAT_BITMAP) {
        if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            dst->advance = (int16_t)(px / 2);
            return dst;
        }
    }

    // Record metrics: advance is the FreeType 16.16 fixed-point value
    // rounded to pixels (clamped to >= 0); left/top are the bitmap
    // offsets relative to the pen baseline.
    FT_GlyphSlot gs = face->glyph;
    dst->advance = (int16_t)((gs->advance.x + 32) >> 6);
    if (dst->advance < 0) dst->advance = 0;
    dst->left = (int16_t)gs->bitmap_left;
    dst->top = (int16_t)gs->bitmap_top;

    // Copy the raster into a malloc'd row-major buffer.  MONO bitmaps
    // are unpacked one bit at a time (MSB first) to 0/255; 8-bit
    // grayscale is a straight memcpy.  A negative pitch means FreeType
    // stored the rows bottom-up, so the copy walks the source rows in
    // reverse to produce top-down output.  Spaces (bw or bh == 0) and
    // allocation failures leave alpha NULL; the caller's advance is
    // still valid.
    unsigned int bw = gs->bitmap.width;
    unsigned int bh = gs->bitmap.rows;
    if (bw > 0u && bh > 0u && bw <= 0xFFFFu && bh <= 0xFFFFu &&
        gs->bitmap.buffer && (size_t)bw <= SIZE_MAX / (size_t)bh) {
        size_t total = (size_t)bw * (size_t)bh;
        uint8_t *alpha = (uint8_t *)malloc(total);
        if (alpha) {
            int pitch = gs->bitmap.pitch;
            unsigned int abs_pitch = (pitch >= 0) ? (unsigned int)pitch : -(unsigned int)pitch;
            for (unsigned int y = 0; y < bh; y++) {
                size_t src_row_idx = (pitch >= 0) ? (size_t)y : (size_t)(bh - 1u - y);
                const uint8_t *src_row = gs->bitmap.buffer + src_row_idx * (size_t)abs_pitch;
                uint8_t *dst_row = alpha + (size_t)y * bw;
                if (gs->bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
                    for (unsigned int x = 0; x < bw; x++) {
                        unsigned int byte_idx = x >> 3;
                        uint8_t bit = (uint8_t)((byte_idx < abs_pitch)
                            ? (((unsigned int)src_row[byte_idx] >> (7u - (x & 7u))) & 1u)
                            : 0u);
                        dst_row[x] = bit ? 255u : 0u;
                    }
                } else if (gs->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA) {
                    for (unsigned int x = 0; x < bw; x++) {
                        size_t off = (size_t)x * 4u + 3u;
                        dst_row[x] = (off < (size_t)abs_pitch) ? src_row[off] : 0u;
                    }
                } else {
                    unsigned int copy_w = (abs_pitch < bw) ? abs_pitch : bw;
                    if (copy_w > 0u) memcpy(dst_row, src_row, copy_w);
                    if (copy_w < bw) memset(dst_row + copy_w, 0, (size_t)(bw - copy_w));
                }
            }
            dst->alpha = alpha;
            dst->w = (uint16_t)bw;
            dst->h = (uint16_t)bh;
        }
    }
    return dst;
}

/*
 * face_metrics - ascender and line height of the reference face at `px`.
 *
 * eng: engine; px: pixel size (callers pre-clamp via norm_px).
 * ascender, line_h: OUT metrics in pixels.
 *
 * The reference face is the primary when set, else the CJK face.  A
 * faceless engine (no font could be discovered) estimates ascender = px
 * and line height = px + 4 so callers can still lay out text.  The face
 * is resized to px when the cached size differs (ensure_face_px), and
 * both metrics are clamped to sane minimums (ascender >= px, line
 * height >= px + 4) so a face with degenerate metrics does not
 * produce zero-height lines.
 */
static void face_metrics(EguiFtEngine *eng, uint16_t px, bool mono, bool bold,
                         int16_t *ascender, int16_t *line_h)
{
    FT_Face ref = (mono && eng->mono)
                      ? eng->mono
                      : ((bold && eng->bold) ? eng->bold
                                             : (eng->primary ? eng->primary : eng->cjk));
    if (!ref) {
        *ascender = (int16_t)px;
        *line_h = (int16_t)(px + 4);
        return;
    }
    if (ref == eng->primary) ensure_face_px(ref, &eng->primary_px, px);
    else if (ref == eng->bold) ensure_face_px(ref, &eng->bold_px, px);
    else if (ref == eng->mono) ensure_face_px(ref, &eng->mono_px, px);
    else ensure_face_px(ref, &eng->cjk_px, px);
    int16_t asc = (int16_t)((ref->size->metrics.ascender + 32) >> 6);
    int16_t lh = (int16_t)((ref->size->metrics.height + 32) >> 6);
    if (asc <= 0) asc = (int16_t)px;
    if (lh < (int16_t)px) lh = (int16_t)(px + 4);
    *ascender = asc;
    *line_h = lh;
}

/**
 * Look up FreeType kerning offset in rounded whole physical pixels between adjacent glyphs on
 * the same proportional font face (mono faces always return 0).
 */
static int16_t ft_kern_px(EguiFtEngine *eng, uint8_t prev_fid, uint32_t prev_gi,
                          uint8_t cur_fid, uint32_t cur_gi, uint16_t px)
{
    if (prev_fid == 0u || prev_fid == 4u || prev_fid != cur_fid ||
        prev_gi == 0u || cur_gi == 0u) {
        return 0;
    }
    FT_Face f = (prev_fid == 1u) ? eng->primary
                : (prev_fid == 2u) ? eng->bold
                                   : eng->cjk;
    if (!f || !FT_HAS_KERNING(f)) return 0;
    if (f == eng->primary) ensure_face_px(f, &eng->primary_px, px);
    else if (f == eng->bold) ensure_face_px(f, &eng->bold_px, px);
    else ensure_face_px(f, &eng->cjk_px, px);
    FT_Vector delta;
    if (FT_Get_Kerning(f, prev_gi, cur_gi, FT_KERNING_DEFAULT, &delta) != 0) return 0;
    FT_Pos dx = delta.x;
    int32_t k = (dx >= 0) ? (int32_t)((dx + 32) / 64) : (int32_t)((dx - 32) / 64);
    return (int16_t)k;
}

/** `GuiFontBackend::line_height` callback returning logical line height for `font_size`. */
static int16_t ft_line_height_cb(void *user, uint8_t font_size)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    uint16_t s = ft_dpi_q8(eng);
    uint16_t phys_px = scale_px(norm_px(font_size), s);
    int16_t asc = 0, lh = 0;
    face_metrics(eng, phys_px, is_mono_size(font_size), is_bold_size(font_size), &asc, &lh);
    if (s <= 256u) return lh;
    return (int16_t)(((int32_t)lh * 256 + (int32_t)s / 2) / (int32_t)s);
}

/** `GuiFontBackend::measure` callback returning logical `(w, h)` of a single-line UTF-8 string. */
static void ft_measure_cb(void *user, const char *utf8, uint8_t font_size, int16_t *w, int16_t *h)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    bool mono = is_mono_size(font_size);
    bool bold = is_bold_size(font_size);
    uint16_t s = ft_dpi_q8(eng);
    uint16_t px = scale_px(norm_px(font_size), s);
    int16_t asc = 0, lh = 0;
    face_metrics(eng, px, mono, bold, &asc, &lh);
    int32_t total = 0;
    const char *p = utf8;
    uint8_t prev_fid = 0u;
    uint32_t prev_gi = 0u;
    while (p && *p) {
        uint32_t cp = utf8_next(&p);
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px, mono, bold);
        if (!mono) total += ft_kern_px(eng, prev_fid, prev_gi, g->face_id, g->glyph_idx, px);
        total += g->advance;
        prev_fid = g->face_id;
        prev_gi = g->glyph_idx;
    }
    if (s > 256u) {
        total = (total * 256 + (int32_t)s - 1) / (int32_t)s;
        lh = (int16_t)(((int32_t)lh * 256 + (int32_t)s / 2) / (int32_t)s);
    }
    if (total > 32767) total = 32767;
    if (w) *w = (int16_t)total;
    if (h) *h = lh;
}

/** `GuiFontBackend::caret_x` callback returning logical pixel X of UTF-8 byte offset `byte_pos`. */
static int16_t ft_caret_x_cb(void *user, const char *utf8, uint16_t byte_pos, uint8_t font_size)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    if (!utf8 || byte_pos == 0) return 0;
    bool mono = is_mono_size(font_size);
    bool bold = is_bold_size(font_size);
    uint16_t s = ft_dpi_q8(eng);
    uint16_t px = scale_px(norm_px(font_size), s);
    int32_t total = 0;
    const char *p = utf8;
    const char *end = utf8 + byte_pos;
    uint8_t prev_fid = 0u;
    uint32_t prev_gi = 0u;
    while (*p && p < end) {
        const char *prev = p;
        uint32_t cp = utf8_next(&p);
        if (p > end) {
            (void)prev;
            break;
        }
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px, mono, bold);
        if (!mono) total += ft_kern_px(eng, prev_fid, prev_gi, g->face_id, g->glyph_idx, px);
        total += g->advance;
        prev_fid = g->face_id;
        prev_gi = g->glyph_idx;
    }
    if (s > 256u) total = (total * 256 + (int32_t)s / 2) / (int32_t)s;
    if (total > 32767) total = 32767;
    return (int16_t)total;
}

/** `GuiFontBackend::hit_byte` callback mapping logical `target_x` to nearest glyph byte boundary. */
static uint16_t ft_hit_byte_cb(void *user, const char *utf8, int16_t target_x, uint8_t font_size)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    if (!utf8 || target_x <= 0) return 0;
    bool mono = is_mono_size(font_size);
    bool bold = is_bold_size(font_size);
    uint16_t s = ft_dpi_q8(eng);
    uint16_t px = scale_px(norm_px(font_size), s);
    int32_t phys_target = (s > 256u) ? (((int32_t)target_x * (int32_t)s + 128) >> 8) : target_x;
    int32_t cur_x = 0;
    const char *p = utf8;
    uint8_t prev_fid = 0u;
    uint32_t prev_gi = 0u;
    while (*p) {
        const char *char_start = p;
        uint32_t cp = utf8_next(&p);
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px, mono, bold);
        int16_t kern = mono ? 0 : ft_kern_px(eng, prev_fid, prev_gi, g->face_id, g->glyph_idx, px);
        cur_x += kern;
        if (phys_target < cur_x + g->advance / 2) return (uint16_t)(char_start - utf8);
        cur_x += g->advance;
        prev_fid = g->face_id;
        prev_gi = g->glyph_idx;
    }
    return (uint16_t)(p - utf8);
}

/*
 * blend_text_px - per-pixel src-over blend of one text pixel.
 *
 * dst: the destination pixel (ARGB32, alpha ignored).
 * src: the ink color (ARGB32).
 * cov: the glyph's 8-bit coverage (0..255) — how much of this pixel the
 *      ink covers.
 *
 * Effective alpha = src alpha * coverage / 255 (rounded).  Zero is a
 * no-op; full (>= 255) overwrites with forced opaque alpha; anything in
 * between is a standard src-over blend (new = src*eff_a + dst*(255-
 * eff_a), +127 rounding) with the result written back forced-opaque
 * (0xFF alpha) so partially-blended pixels do not stack their alpha on
 * later overdraws.
 */
static GuiColor blend_text_px(GuiColor dst, GuiColor src, uint8_t cov)
{
    uint32_t src_a = (src >> 24) & 0xFFu;
    uint32_t eff_a = (src_a * (uint32_t)cov + 127u) / 255u;
    if (eff_a == 0u) return dst;
    if (eff_a >= 255u) return src | 0xFF000000u;
    uint32_t inv_a = 255u - eff_a;
#if EGUI_COLOR_DEPTH == 32
    uint32_t sr = egui__srgb_to_lin[(src >> 16) & 0xFFu];
    uint32_t sg = egui__srgb_to_lin[(src >> 8) & 0xFFu];
    uint32_t sb = egui__srgb_to_lin[src & 0xFFu];
    uint32_t dr = egui__srgb_to_lin[(dst >> 16) & 0xFFu];
    uint32_t dg = egui__srgb_to_lin[(dst >> 8) & 0xFFu];
    uint32_t db = egui__srgb_to_lin[dst & 0xFFu];
    uint32_t r = egui__lin_to_srgb[(sr * eff_a + dr * inv_a + 127u) / 255u];
    uint32_t g = egui__lin_to_srgb[(sg * eff_a + dg * inv_a + 127u) / 255u];
    uint32_t b = egui__lin_to_srgb[(sb * eff_a + db * inv_a + 127u) / 255u];
    return 0xFF000000u | (r << 16) | (g << 8) | b;
#else
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    uint32_t r = (sr * eff_a + dr * inv_a + 127u) / 255u;
    uint32_t g = (sg * eff_a + dg * inv_a + 127u) / 255u;
    uint32_t b = (sb * eff_a + db * inv_a + 127u) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
#endif
}

/*
 * ft_paint_cb - GuiFontBackend.paint: rasterize a UTF-8 string into a
 * tile buffer with 8-bit antialiasing.
 *
 * user: the engine; buf, stride: tile buffer and row pitch; tile: tile
 *      being rendered (all pixel indexing is tile-local); clip: global
 *      clip window; pen_x, pen_y: top-left pen in screen coordinates.
 * utf8: NUL-terminated string; font_size: requested size in px;
 * color: ink (ARGB32, alpha honored per-pixel via blend_text_px).
 *
 * The baseline sits at pen_y + ascender (face_metrics), so each
 * glyph's bitmap is blitted at (pen_x + left, baseline - top) and
 * clipped against `clip` before any write (pixels outside the clip are
 * skipped, not blended).  The pen advances by each glyph's cached
 * advance; glyphs that start a whole pixel-size past the clip's right
 * edge terminate the loop early.  Transparent ink (alpha 0) or empty
 * input is a no-op.
 */
static void ft_paint_cb(void *user, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                        const char *utf8, uint8_t font_size, GuiColor color)
{
    EguiFtEngine *eng = (EguiFtEngine *)user;
    if (!buf || !tile || !clip || !utf8 || !utf8[0]) return;
    if (((color >> 24) & 0xFFu) == 0u) return;

    bool mono = is_mono_size(font_size);
    bool bold = is_bold_size(font_size);
    uint16_t s = ft_dpi_q8(eng);
    uint16_t px = scale_px(norm_px(font_size), s);
    GuiRect eff_clip = *clip;
    const GuiRenderBackend *gpu = egui__gpu_backend();
    if (gpu && gpu->draw_glyph) {
        int32_t ds = (int32_t)s;
        if (s > 256u) {
            eff_clip = (GuiRect){
                (int16_t)(((int32_t)clip->x1 * ds + 128) >> 8),
                (int16_t)(((int32_t)clip->y1 * ds + 128) >> 8),
                (int16_t)((((int32_t)(clip->x2 + 1) * ds + 128) >> 8) - 1),
                (int16_t)((((int32_t)(clip->y2 + 1) * ds + 128) >> 8) - 1)
            };
            pen_x = (int16_t)(((int32_t)pen_x * ds + 128) >> 8);
            pen_y = (int16_t)(((int32_t)pen_y * ds + 128) >> 8);
        }
        int16_t asc = 0, lh = 0;
        face_metrics(eng, px, mono, bold, &asc, &lh);
        int16_t base_y = (int16_t)(pen_y + asc);
        int32_t cur_x = pen_x;
        const char *p = utf8;
        uint8_t prev_fid = 0u;
        uint32_t prev_gi = 0u;
        while (*p) {
            uint32_t cp = utf8_next(&p);
            const FtGlyphEntry *g = fetch_glyph(eng, cp, px, mono, bold);
            if (!mono) cur_x += ft_kern_px(eng, prev_fid, prev_gi, g->face_id, g->glyph_idx, px);
            if (cur_x > eff_clip.x2 + (int32_t)px) break;
            if (g->alpha && g->w > 0 && g->h > 0) {
                int16_t gx1 = (int16_t)(cur_x + g->left);
                int16_t gy1 = (int16_t)(base_y - g->top);
                uint64_t gkey = ((uint64_t)cp << 20) | ((uint64_t)px << 4) |
                                (mono ? 1u : 0u) | (bold ? 2u : 0u);
                gpu->draw_glyph(gpu->user, eff_clip, gx1, gy1, g->w, g->h,
                                g->alpha, gkey, color);
            }
            cur_x += g->advance;
            prev_fid = g->face_id;
            prev_gi = g->glyph_idx;
        }
        return;
    }
    if (s > 256u && egui__dpi_scale_q8() > 256u) {
        int32_t ds = (int32_t)s;
        eff_clip = (GuiRect){
            (int16_t)(((int32_t)clip->x1 * ds + 128) >> 8),
            (int16_t)(((int32_t)clip->y1 * ds + 128) >> 8),
            (int16_t)((((int32_t)(clip->x2 + 1) * ds + 128) >> 8) - 1),
            (int16_t)((((int32_t)(clip->y2 + 1) * ds + 128) >> 8) - 1)
        };
        pen_x = (int16_t)(((int32_t)pen_x * ds + 128) >> 8);
        pen_y = (int16_t)(((int32_t)pen_y * ds + 128) >> 8);
        GuiRect pt = egui__dpi_phys_tile();
        tile = &pt;
        stride = egui__dpi_phys_stride();
        if (stride <= 0 || pt.x1 > pt.x2 || pt.y1 > pt.y2) return;
        int32_t stride_max_x = (int32_t)pt.x1 + (int32_t)stride - 1;
        int16_t asc = 0, lh = 0;
        face_metrics(eng, px, mono, bold, &asc, &lh);
        int16_t base_y = (int16_t)(pen_y + asc);
        int32_t cur_x = pen_x;
        const char *p = utf8;
        uint8_t prev_fid = 0u;
        uint32_t prev_gi = 0u;
        while (*p) {
            uint32_t cp = utf8_next(&p);
            const FtGlyphEntry *g = fetch_glyph(eng, cp, px, mono, bold);
            if (!mono) cur_x += ft_kern_px(eng, prev_fid, prev_gi, g->face_id, g->glyph_idx, px);
            if (cur_x > eff_clip.x2 + (int32_t)px) break;
            if (g->alpha && g->w > 0 && g->h > 0) {
                int32_t gx1 = cur_x + g->left;
                int32_t gy1 = (int32_t)base_y - g->top;
                int32_t gx2 = gx1 + (int32_t)g->w - 1;
                int32_t gy2 = gy1 + (int32_t)g->h - 1;
                int32_t rx1 = gx1 > eff_clip.x1 ? gx1 : eff_clip.x1;
                int32_t ry1 = gy1 > eff_clip.y1 ? gy1 : eff_clip.y1;
                int32_t rx2 = gx2 < eff_clip.x2 ? gx2 : eff_clip.x2;
                int32_t ry2 = gy2 < eff_clip.y2 ? gy2 : eff_clip.y2;
                if ((int32_t)pt.x1 > rx1) rx1 = pt.x1;
                if ((int32_t)pt.y1 > ry1) ry1 = pt.y1;
                if ((int32_t)pt.x2 < rx2) rx2 = pt.x2;
                if ((int32_t)pt.y2 < ry2) ry2 = pt.y2;
                if (stride_max_x < rx2) rx2 = stride_max_x;
                if (rx1 <= rx2 && ry1 <= ry2) {
                    for (int32_t sy = ry1; sy <= ry2; sy++) {
                        const uint8_t *arow = g->alpha + (size_t)(sy - gy1) * g->w;
                        GuiColor *drow = buf + (sy - (int32_t)pt.y1) * (int32_t)stride;
                        for (int32_t sx = rx1; sx <= rx2; sx++) {
                            uint8_t cov = arow[sx - gx1];
                            if (cov) drow[sx - pt.x1] = blend_text_px(drow[sx - pt.x1], color, cov);
                        }
                    }
                }
            }
            cur_x += g->advance;
            prev_fid = g->face_id;
            prev_gi = g->glyph_idx;
        }
        return;
    }
    if (stride <= 0 || tile->x1 > tile->x2 || tile->y1 > tile->y2) return;
    int32_t stride_max_x = (int32_t)tile->x1 + (int32_t)stride - 1;
    int16_t asc = 0, lh = 0;
    face_metrics(eng, px, mono, bold, &asc, &lh);
    int16_t base_y = (int16_t)(pen_y + asc);
    int32_t cur_x = pen_x;

    const char *p = utf8;
    uint8_t prev_fid = 0u;
    uint32_t prev_gi = 0u;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const FtGlyphEntry *g = fetch_glyph(eng, cp, px, mono, bold);
        if (!mono) cur_x += ft_kern_px(eng, prev_fid, prev_gi, g->face_id, g->glyph_idx, px);
        if (cur_x > clip->x2 + (int32_t)px) break;
        if (g->alpha && g->w > 0 && g->h > 0) {
            int32_t gx1 = cur_x + g->left;
            int32_t gy1 = (int32_t)base_y - g->top;
            int32_t gx2 = gx1 + (int32_t)g->w - 1;
            int32_t gy2 = gy1 + (int32_t)g->h - 1;
            int32_t rx1 = gx1 > clip->x1 ? gx1 : clip->x1;
            int32_t ry1 = gy1 > clip->y1 ? gy1 : clip->y1;
            int32_t rx2 = gx2 < clip->x2 ? gx2 : clip->x2;
            int32_t ry2 = gy2 < clip->y2 ? gy2 : clip->y2;
            if ((int32_t)tile->x1 > rx1) rx1 = tile->x1;
            if ((int32_t)tile->y1 > ry1) ry1 = tile->y1;
            if ((int32_t)tile->x2 < rx2) rx2 = tile->x2;
            if ((int32_t)tile->y2 < ry2) ry2 = tile->y2;
            if (stride_max_x < rx2) rx2 = stride_max_x;
            if (rx1 <= rx2 && ry1 <= ry2) {
                for (int32_t sy = ry1; sy <= ry2; sy++) {
                    const uint8_t *arow = g->alpha + (size_t)(sy - gy1) * g->w;
                    GuiColor *drow = buf + (sy - (int32_t)tile->y1) * (int32_t)stride;
                    for (int32_t sx = rx1; sx <= rx2; sx++) {
                        uint8_t cov = arow[sx - gx1];
                        if (cov) drow[sx - tile->x1] = blend_text_px(drow[sx - tile->x1], color, cov);
                    }
                }
            }
        }
        cur_x += g->advance;
        prev_fid = g->face_id;
        prev_gi = g->glyph_idx;
    }
}

/*
 * egui_ft_create - create a desktop FreeType engine (public API).
 *
 * primary_ttf: path to the primary TTF/OTF/TTC; NULL triggers font
 *      discovery via Fontconfig ("sans-serif") or the built-in
 *      fallback list (Liberation Sans, DejaVu Sans, GNU FreeSans).
 * fallback_cjk_ttf: path to a CJK fallback face; NULL triggers
 *      discovery (":lang=zh:family=sans-serif" or the Noto CJK / Wen
 *      Quan Yi fallback list).
 *
 * Returns a heap-allocated engine (caller must egui_ft_destroy) whose
 * backend vtable is ready to be attached to a GuiCtx.  The CJK face is
 * dropped when it resolves to the same file as the primary, and when
 * neither face is available but one is, the survivor becomes the
 * primary.  NULL when allocation fails, FreeType cannot be
 * initialized, or no face could be opened at all.
 */
static bool same_font_slot(const char *path_a, FT_Long idx_a, const char *path_b, FT_Long idx_b)
{
    return path_a && path_b && strcmp(path_a, path_b) == 0 && idx_a == idx_b;
}

/**
 * Open `*path_slot` in FreeType avoiding `(skip_path, skip_index)` duplicates, falling back
 * sequentially through `fallbacks[]` and updating `*path_slot` if a fallback succeeds.
 */
static void open_face_with_fallbacks(FT_Library ft, char **path_slot, FT_Long *index_slot,
                                     FT_Face *face_slot, const char *skip_path,
                                     FT_Long skip_index, const char *const *fallbacks,
                                     size_t fallback_cnt)
{
    FT_Long idx = index_slot ? *index_slot : 0;
    if (*path_slot && !same_font_slot(*path_slot, idx, skip_path, skip_index)) {
        if (FT_New_Face(ft, *path_slot, idx, face_slot) == 0) return;
        *face_slot = NULL;
    }
    for (size_t i = 0; i < fallback_cnt; i++) {
        const char *cand = fallbacks[i];
        if (same_font_slot(cand, 0, skip_path, skip_index)) continue;
        if (*path_slot && strcmp(cand, *path_slot) == 0 && idx == 0) continue;
        if (!file_exists(cand)) continue;
        if (FT_New_Face(ft, cand, 0, face_slot) == 0) {
            free(*path_slot);
            *path_slot = dup_str(cand);
            if (index_slot) *index_slot = 0;
            return;
        }
        *face_slot = NULL;
    }
}

/**
 * Create a Desktop FreeType font engine with explicit optional paths for primary UI,
 * bold (auto-discovered sibling/fallback), CJK fallback, and monospace fonts.
 * @param primary_ttf       Path to proportional sans TTF/TTC, or NULL for Fontconfig/OS search.
 * @param fallback_cjk_ttf  Path to CJK fallback TTF/TTC, or NULL for OS search.
 * @param mono_ttf          Path to monospace TTF/OTF, or NULL for OS search.
 * @return                  Initialized engine handle, or NULL if FreeType/primary load failed.
 */
EguiFtEngine *egui_ft_create_ex(const char *primary_ttf, const char *fallback_cjk_ttf,
                                const char *mono_ttf)
{
    static const char *const prim_fallbacks[] = {
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/usr/share/fonts/TTF/Roboto-Regular.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/gnu-free/FreeSans.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
    };
    static const char *const bold_fallbacks[] = {
        "/usr/share/fonts/TTF/Roboto-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/gnu-free/FreeSansBold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
    };
    static const char *const cjk_fallbacks[] = {
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Medium.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc",
        "/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc",
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/STHeiti Light.ttc",
        "/System/Library/Fonts/Supplemental/Songti.ttc",
    };
    static const char *const mono_fallbacks[] = {
        "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/gnu-free/FreeMono.ttf",
        "/usr/share/fonts/gsfonts/NimbusMonoPS-Regular.otf",
        "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/Monaco.ttf",
        "/System/Library/Fonts/SFNSMono.ttf",
        "/System/Library/Fonts/Supplemental/Courier New.ttf",
    };
#ifdef EGUI_HAVE_FONTCONFIG
    static const char *const ui_families[] = {
        "Inter",        "Adwaita Sans", "SF Pro Text", "Segoe UI",
        "IBM Plex Sans","Noto Sans",    "Roboto",      "Cantarell",
        "Ubuntu",       "Liberation Sans", "DejaVu Sans",
    };
    static const char *const cjk_families[] = {
        "Noto Sans CJK SC", "Source Han Sans SC", "PingFang SC",
        "HarmonyOS Sans SC","Sarasa UI SC",       "MiSans",
        "Microsoft YaHei",  "WenQuanYi Micro Hei",
    };
    static const char *const mono_families[] = {
        "JetBrainsMono Nerd Font", "JetBrains Mono", "Cascadia Code",
        "Fira Code",               "Adwaita Mono",   "IBM Plex Mono",
        "Noto Sans Mono",          "Roboto Mono",    "SF Mono",
        "Menlo",                   "DejaVu Sans Mono",
    };
#endif

    EguiFtEngine *eng = (EguiFtEngine *)calloc(1, sizeof(*eng));
    if (!eng) return NULL;
    if (FT_Init_FreeType(&eng->ft) != 0) {
        free(eng);
        return NULL;
    }

    size_t prim_cnt = sizeof(prim_fallbacks) / sizeof(prim_fallbacks[0]);
    size_t bold_cnt = sizeof(bold_fallbacks) / sizeof(bold_fallbacks[0]);
    size_t cjk_cnt = sizeof(cjk_fallbacks) / sizeof(cjk_fallbacks[0]);
    size_t mono_cnt = sizeof(mono_fallbacks) / sizeof(mono_fallbacks[0]);

#ifdef EGUI_HAVE_FONTCONFIG
    char matched_ui[64];
    matched_ui[0] = '\0';
    if (primary_ttf) {
        eng->primary_path = dup_str(primary_ttf);
    } else {
        eng->primary_path = discover_preferred_family(
            ui_families, sizeof(ui_families) / sizeof(ui_families[0]),
            ":weight=regular", matched_ui, sizeof(matched_ui), &eng->primary_index);
        if (!eng->primary_path) {
            eng->primary_path = discover_font_indexed(":lang=en:family=sans-serif",
                                                      prim_fallbacks, prim_cnt, &eng->primary_index);
        }
    }
    if (!primary_ttf && matched_ui[0] != '\0') {
        char q_semi[96];
        char q_bold[96];
        snprintf(q_semi, sizeof(q_semi), "%s:weight=semibold", matched_ui);
        eng->bold_path = discover_font_indexed(q_semi, bold_fallbacks, bold_cnt, &eng->bold_index);
        if (same_font_slot(eng->bold_path, eng->bold_index, eng->primary_path, eng->primary_index)) {
            free(eng->bold_path);
            snprintf(q_bold, sizeof(q_bold), "%s:weight=bold", matched_ui);
            eng->bold_path = discover_font_indexed(q_bold, bold_fallbacks, bold_cnt, &eng->bold_index);
        }
    } else {
        eng->bold_path = discover_font_indexed(":lang=en:family=sans-serif:weight=bold",
                                               bold_fallbacks, bold_cnt, &eng->bold_index);
    }
    if (fallback_cjk_ttf) {
        eng->cjk_path = dup_str(fallback_cjk_ttf);
    } else {
        eng->cjk_path = discover_preferred_family(
            cjk_families, sizeof(cjk_families) / sizeof(cjk_families[0]),
            ":weight=regular", NULL, 0u, &eng->cjk_index);
        if (!eng->cjk_path) {
            eng->cjk_path = discover_font_indexed(":lang=zh:family=sans-serif",
                                                  cjk_fallbacks, cjk_cnt, &eng->cjk_index);
        }
    }
    if (mono_ttf) {
        eng->mono_path = dup_str(mono_ttf);
    } else {
        eng->mono_path = discover_preferred_family(
            mono_families, sizeof(mono_families) / sizeof(mono_families[0]),
            ":weight=regular", NULL, 0u, &eng->mono_index);
        if (!eng->mono_path) {
            eng->mono_path = discover_font_indexed(":lang=en:family=monospace",
                                                   mono_fallbacks, mono_cnt, &eng->mono_index);
        }
    }
#else
    eng->primary_path = primary_ttf ? dup_str(primary_ttf)
                                    : discover_font_indexed("sans-serif", prim_fallbacks, prim_cnt,
                                                            &eng->primary_index);
    eng->bold_path = discover_font_indexed("sans-serif:weight=bold", bold_fallbacks, bold_cnt,
                                           &eng->bold_index);
    eng->cjk_path = fallback_cjk_ttf
                        ? dup_str(fallback_cjk_ttf)
                        : discover_font_indexed(":lang=zh:family=sans-serif", cjk_fallbacks, cjk_cnt,
                                                &eng->cjk_index);
    eng->mono_path = mono_ttf
                         ? dup_str(mono_ttf)
                         : discover_font_indexed(":lang=en:family=monospace", mono_fallbacks, mono_cnt,
                                                 &eng->mono_index);
#endif

    open_face_with_fallbacks(eng->ft, &eng->primary_path, &eng->primary_index, &eng->primary,
                             NULL, 0, primary_ttf ? NULL : prim_fallbacks,
                             primary_ttf ? 0u : prim_cnt);
    open_face_with_fallbacks(eng->ft, &eng->bold_path, &eng->bold_index, &eng->bold,
                             eng->primary_path, eng->primary_index, bold_fallbacks, bold_cnt);
    open_face_with_fallbacks(eng->ft, &eng->cjk_path, &eng->cjk_index, &eng->cjk,
                             eng->primary_path, eng->primary_index,
                             fallback_cjk_ttf ? NULL : cjk_fallbacks,
                             fallback_cjk_ttf ? 0u : cjk_cnt);
    open_face_with_fallbacks(eng->ft, &eng->mono_path, &eng->mono_index, &eng->mono,
                             mono_ttf ? NULL : eng->primary_path, eng->primary_index,
                             mono_ttf ? NULL : mono_fallbacks, mono_ttf ? 0u : mono_cnt);

    if (!eng->primary && eng->cjk) {
        eng->primary = eng->cjk;
        eng->cjk = NULL;
    }
    if (!eng->primary && eng->mono) {
        eng->primary = eng->mono;
        eng->mono = NULL;
    }
    if (!eng->primary && eng->bold) {
        eng->primary = eng->bold;
        eng->bold = NULL;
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

/**
 * Convenience wrapper around `egui_ft_create_ex` with automatic monospace font discovery.
 */
EguiFtEngine *egui_ft_create(const char *primary_ttf, const char *fallback_cjk_ttf)
{
    return egui_ft_create_ex(primary_ttf, fallback_cjk_ttf, NULL);
}

/** Return true if a dedicated monospace `FT_Face` was loaded. */
bool egui_ft_has_mono(const EguiFtEngine *eng)
{
    return eng != NULL && eng->mono != NULL;
}

/** Return true if a dedicated bold `FT_Face` was loaded. */
bool egui_ft_has_bold(const EguiFtEngine *eng)
{
    return eng != NULL && eng->bold != NULL;
}

/*
 * egui_ft_destroy - free a desktop FreeType engine (public API).
 *
 * eng: engine to free (NULL-safe).
 *
 * Releases every cached glyph bitmap, all faces, the FreeType library
 * handle, the owned font paths, and the engine struct itself.  Safe to
 * call with the pointer returned by a failed egui_ft_create (NULL).
 */
void egui_ft_destroy(EguiFtEngine *eng)
{
    if (!eng) return;
    for (size_t i = 0; i < sizeof(eng->cache) / sizeof(eng->cache[0]); i++) {
        free(eng->cache[i].alpha);
    }
    if (eng->mono) FT_Done_Face(eng->mono);
    if (eng->bold) FT_Done_Face(eng->bold);
    if (eng->cjk) FT_Done_Face(eng->cjk);
    if (eng->primary) FT_Done_Face(eng->primary);
    if (eng->ft) FT_Done_FreeType(eng->ft);
    free(eng->mono_path);
    free(eng->bold_path);
    free(eng->primary_path);
    free(eng->cjk_path);
    free(eng);
}

/*
 * egui_ft_backend - the engine's backend vtable (public API).
 *
 * eng: engine (NULL-safe); returns the address of eng->backend, or
 *      NULL when eng is NULL.
 *
 * Callers pass the result to GuiCtx's font backend slot; every callback
 * receives `user` = the engine itself, so the vtable can be shared
 * across contexts without extra state.
 */
const GuiFontBackend *egui_ft_backend(EguiFtEngine *eng)
{
    return eng ? &eng->backend : NULL;
}

/**
 * Set engine HiDPI scale factor in Q8 fixed-point (`256 == 1.0x`), clamped to `[256, 768]`.
 */
void egui_ft_set_dpi_scale(EguiFtEngine *eng, uint16_t scale_q8)
{
    if (!eng) return;
    if (scale_q8 < 256u) scale_q8 = 256u;
    if (scale_q8 > 768u) scale_q8 = 768u;
    eng->dpi_scale_q8 = scale_q8;
}

/*
 * #else block: embedded / no-FT builds.
 *
 * When EGUI_DESKTOP is 0 or EGUI_USE_FREETYPE is undefined, the above
 * FreeType implementation is not compiled.  These inert stubs keep the
 * public symbols linkable so callers (egui.c, apps) can unconditionally
 * call egui_ft_* APIs without #ifdef guards.
 */
#else

/** No-FreeType stub for `egui_ft_create_ex`; always returns NULL. */
EguiFtEngine *egui_ft_create_ex(const char *primary_ttf, const char *fallback_cjk_ttf,
                                const char *mono_ttf)
{
    (void)primary_ttf;
    (void)fallback_cjk_ttf;
    (void)mono_ttf;
    return NULL;
}

/** No-FreeType stub for `egui_ft_create`; always returns NULL. */
EguiFtEngine *egui_ft_create(const char *primary_ttf, const char *fallback_cjk_ttf)
{
    (void)primary_ttf;
    (void)fallback_cjk_ttf;
    return NULL;
}

/** No-FreeType stub for `egui_ft_has_mono`; always returns false. */
bool egui_ft_has_mono(const EguiFtEngine *eng)
{
    (void)eng;
    return false;
}

/** No-FreeType stub for `egui_ft_has_bold`; always returns false. */
bool egui_ft_has_bold(const EguiFtEngine *eng)
{
    (void)eng;
    return false;
}

/** No-FreeType stub for `egui_ft_destroy`; no-op. */
void egui_ft_destroy(EguiFtEngine *eng)
{
    (void)eng;
}

/** No-FreeType stub for `egui_ft_backend`; always returns NULL. */
const GuiFontBackend *egui_ft_backend(EguiFtEngine *eng)
{
    (void)eng;
    return NULL;
}

/** No-FreeType stub for `egui_ft_set_dpi_scale`; no-op. */
void egui_ft_set_dpi_scale(EguiFtEngine *eng, uint16_t scale_q8)
{
    (void)eng;
    (void)scale_q8;
}

#endif
