/*
 * egui_utf8.c - byte copy/move and UTF-8 codepoint / hit-test helpers.
 */
#include "core/egui_internal.h"

/**
 * Copy @p n bytes from src to dst.  No overlap handling.
 * Used for non-overlapping string copies where memcpy is unavailable
 * on target platforms.
 */
void egui__bytes_copy(char *dst, const char *src, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) dst[i] = src[i];
}

/**
 * Memmove: copy @p n bytes from src to dst, handling overlapping
 * ranges correctly (forward or backward depending on dst vs src).
 */
void egui__bytes_move(char *dst, const char *src, uint16_t n)
{
    if (dst == src || n == 0) return;
    if (dst < src) {
        for (uint16_t i = 0; i < n; i++) dst[i] = src[i];
    } else {
        for (uint16_t i = n; i > 0; i--) dst[i - 1] = src[i - 1];
    }
}

/**
 * Return the length of @p s (up to the NUL terminator), capped at
 * @p max_len.  Returns 0 for NULL.
 */
uint16_t egui__cstr_len_cap(const char *s, uint16_t max_len)
{
    if (!s) return 0;
    uint16_t n = 0;
    while (n < max_len && s[n]) n++;
    return n;
}

/**
 * @return true if @p b is a UTF-8 continuation byte (0x80-0xBF).
 */
static bool utf8_is_cont(uint8_t b)
{
    return (b & 0xC0u) == 0x80u;
}

/**
 * Walk backward from @p pos to the start of the UTF-8 code point
 * that contains pos.  Returns the byte index of that code point.
 *
 * @param s    UTF-8 string (byte buffer).
 * @param pos  Byte index to walk back from (0-based).
 * @return      Byte index of the leading byte of the code point.
 */
static uint16_t utf8_prev(const char *s, uint16_t pos)
{
    if (pos == 0) return 0;
    pos--;
    while (pos > 0 && utf8_is_cont((uint8_t)s[pos])) pos--;
    return pos;
}

/**
 * Walk forward from @p pos to the end of the current UTF-8 code
 * point.  Returns the byte index of the next code point.
 *
 * @param s    UTF-8 string.
 * @param len  Length of s in bytes.
 * @param pos  Byte index of the current code point's leading byte.
 * @return      Byte index of the next code point (or len).
 */
static uint16_t utf8_next(const char *s, uint16_t len, uint16_t pos)
{
    if (pos >= len) return len;
    pos++;
    while (pos < len && utf8_is_cont((uint8_t)s[pos])) pos++;
    return pos;
}

/**
 * Decode the UTF-8 code point at byte offset @p pos.
 *
 * @param s      UTF-8 string.
 * @param len    Length in bytes.
 * @param pos    Byte index of the leading byte.
 * @param out_cp Output: decoded code point (may be NULL).
 * @return        Byte index of the next code point.
 */
static uint16_t utf8_decode_cp(const char *s, uint16_t len, uint16_t pos, uint32_t *out_cp)
{
    uint8_t b0 = (uint8_t)s[pos];
    if (b0 < 0x80u) {
        if (out_cp) *out_cp = b0;
        return (uint16_t)(pos + 1u);
    }
    uint16_t nxt = utf8_next(s, len, pos);
    uint16_t nbytes = (uint16_t)(nxt - pos);
    uint32_t cp = b0;
    if (nbytes == 2u && (b0 & 0xE0u) == 0xC0u) {
        cp = ((uint32_t)(b0 & 0x1Fu) << 6) | ((uint8_t)s[pos + 1u] & 0x3Fu);
    } else if (nbytes == 3u && (b0 & 0xF0u) == 0xE0u) {
        cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)((uint8_t)s[pos + 1u] & 0x3Fu) << 6) |
             ((uint8_t)s[pos + 2u] & 0x3Fu);
    } else if (nbytes == 4u && (b0 & 0xF8u) == 0xF0u) {
        cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)((uint8_t)s[pos + 1u] & 0x3Fu) << 12) |
             ((uint32_t)((uint8_t)s[pos + 2u] & 0x3Fu) << 6) | ((uint8_t)s[pos + 3u] & 0x3Fu);
    }
    if (out_cp) *out_cp = cp;
    return nxt;
}

/**
 * Public wrapper around utf8_prev for cross-TU access.
 */
uint16_t egui__utf8_prev(const char *s, uint16_t pos)
{
    return utf8_prev(s, pos);
}

/**
 * Public wrapper around utf8_next for cross-TU access.
 */
uint16_t egui__utf8_next(const char *s, uint16_t len, uint16_t pos)
{
    return utf8_next(s, len, pos);
}

/**
 * Public wrapper around utf8_decode_cp for cross-TU access.
 */
uint16_t egui__utf8_decode_cp(const char *s, uint16_t len, uint16_t pos, uint32_t *out_cp)
{
    return utf8_decode_cp(s, len, pos, out_cp);
}

/**
 * Find the byte offset of the UTF-8 character that is under
 * screen-relative x coordinate @p rel_x.  Uses the font backend
 * (desktop) or the bitmap font advance table (MCU) to measure
 * character widths.
 *
 * @param ctx        Context.
 * @param s          UTF-8 string.
 * @param len        Length in bytes.
 * @param rel_x      Relative x from the start of the string, in px.
 * @param font_size  Font size in px (used by backend).
 * @return           Byte index of the hit character.
 */
uint16_t egui__hit_byte(const GuiCtx *ctx, const char *s, uint16_t len,
                        int16_t rel_x, uint8_t font_size)
{
    if (!ctx || !s || len == 0u || rel_x <= 0) return 0u;
    int32_t cur_x = 0;
    uint16_t i = 0u;
    while (i < len && s[i]) {
        uint16_t nxt = utf8_next(s, len, i);
        uint16_t clen = (uint16_t)(nxt - i);
        if (clen > 7u) clen = 7u;
        char tmp[8];
        for (uint16_t k = 0u; k < clen; k++) tmp[k] = s[i + k];
        tmp[clen] = '\0';
        uint16_t dummy = 0u;
        int16_t adv = egui__cp_width(ctx, tmp, &dummy, font_size);
        if (rel_x < cur_x + (int32_t)adv / 2) return i;
        cur_x += adv;
        i = nxt;
    }
    return len;
}

