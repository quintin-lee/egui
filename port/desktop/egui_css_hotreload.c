/*
 * egui_css_hotreload.c - Desktop-only runtime CSS parser & file-mtime watcher.
 * Mirrors tools/css2c.py selector specificity, :root vars, box shorthands, and
 * transition properties with atomic rollback on parse/IO errors.
 */
#include "egui_css_hotreload.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define egui_stat_t struct _stat
#define egui_stat_fn _stat
#else
#define egui_stat_t struct stat
#define egui_stat_fn stat
#endif

#define HR_MAX_CLASSES   32u
#define HR_CLASS_LEN     64u
#define HR_VAR_NAME_LEN  64u
#define HR_ERR_CAP       256u
#define HR_VAR_DEPTH     8

typedef struct {
    char name[HR_CLASS_LEN];
} HrClassName;

typedef struct {
    char *name;
    char *val;
} HrVar;

typedef struct {
    CssRule rule;
    uint16_t spec;
    uint16_t order;
    uint32_t emit_seq;
} HrRuleItem;

typedef struct {
    HrClassName classes[HR_MAX_CLASSES];
    uint32_t class_count;

    HrVar *vars;
    size_t var_count;
    size_t var_cap;

    HrRuleItem *rules;
    size_t rule_count;
    size_t rule_cap;

    CssProp *props;
    size_t prop_count;
    size_t prop_cap;

    char err[HR_ERR_CAP];
} HrBuild;

struct EguiCssHotReload {
    char *path;
    HrClassName seed_classes[HR_MAX_CLASSES];
    uint32_t seed_count;

    HrClassName active_classes[HR_MAX_CLASSES];
    uint32_t active_class_count;

    CssRule *rules;
    CssProp *props;
    GuiStylesheet sheet;
    bool loaded;
    bool has_stat;
    int64_t last_mtime;
    int64_t last_mtime_nsec;
    uint64_t last_ino;
    int64_t last_size;
    char last_error[HR_ERR_CAP];
};

/** Case-insensitive ASCII prefix comparison for @p n bytes. */
static bool hr_strncaseeq(const char *a, const char *b, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

/** Round a floating-point CSS numeric value to the nearest signed long integer. */
static long hr_round_to_long(double v)
{
    return (long)(v >= 0.0 ? (v + 0.5) : (v - 0.5));
}

/** Heap-duplicate a fixed-length string slice of @p n bytes with NUL termination. */
static char *hr_strdup_n(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1u);
    if (!p) return NULL;
    if (n > 0u) memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

/** Trim leading and trailing ASCII whitespace within [@p start, @p end). */
static char *hr_trim_span(const char *start, const char *end, size_t *out_len)
{
    while (start < end && isspace((unsigned char)*start)) start++;
    while (end > start && isspace((unsigned char)end[-1])) end--;
    *out_len = (size_t)(end - start);
    return (char *)(uintptr_t)start;
}

/** Record the first parse diagnostic into @p b->err without overwriting earlier errors. */
static void hr_set_err(HrBuild *b, const char *fmt, ...)
{
    if (b->err[0] != '\0') return;
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(b->err, sizeof(b->err), fmt, ap);
    va_end(ap);
}

/** Release temporary parse buffers held by @p b (variables, rules, properties). */
static void hr_build_free(HrBuild *b)
{
    for (size_t i = 0u; i < b->var_count; i++) {
        free(b->vars[i].name);
        free(b->vars[i].val);
    }
    free(b->vars);
    free(b->rules);
    free(b->props);
}

/** Append one compiled CssProp entry to @p b, growing the staging array on demand. */
static bool hr_push_prop(HrBuild *b, uint8_t id, uint8_t unit, CssProp prop)
{
    prop.id = id;
    prop.unit = unit;
    if (b->prop_count >= b->prop_cap) {
        size_t ncap = b->prop_cap ? b->prop_cap * 2u : 128u;
        CssProp *np = (CssProp *)realloc(b->props, ncap * sizeof(CssProp));
        if (!np) {
            hr_set_err(b, "out of memory for CSS properties");
            return false;
        }
        b->props = np;
        b->prop_cap = ncap;
    }
    b->props[b->prop_count++] = prop;
    return true;
}

/** Helper appending a signed 16-bit CssProp value with @p unit. */
static bool hr_push_prop_i16(HrBuild *b, uint8_t id, uint8_t unit, int16_t v)
{
    CssProp p;
    memset(&p, 0, sizeof(p));
    p.v.i16 = v;
    return hr_push_prop(b, id, unit, p);
}

/** Helper appending an unsigned 16-bit CssProp value with @p unit. */
static bool hr_push_prop_u16(HrBuild *b, uint8_t id, uint8_t unit, uint16_t v)
{
    CssProp p;
    memset(&p, 0, sizeof(p));
    p.v.u16 = v;
    return hr_push_prop(b, id, unit, p);
}

/** Convert 32-bit ARGB into active depth (ARGB8888 or RGB565) and append CssProp. */
static bool hr_push_prop_color(HrBuild *b, uint8_t id, uint32_t argb)
{
    CssProp p;
    memset(&p, 0, sizeof(p));
#if EGUI_COLOR_DEPTH == 32
    p.v.u32 = argb;
#else
    uint16_t r = (uint16_t)((argb >> 16) & 0xFFu);
    uint16_t g = (uint16_t)((argb >> 8) & 0xFFu);
    uint16_t bl = (uint16_t)(argb & 0xFFu);
    p.v.u16 = (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (bl >> 3));
#endif
    return hr_push_prop(b, id, UNIT_RAW, p);
}

/** Append one compiled selector rule item to @p b, growing the staging array on demand. */
static bool hr_push_rule(HrBuild *b, const HrRuleItem *item)
{
    if (b->rule_count >= b->rule_cap) {
        size_t ncap = b->rule_cap ? b->rule_cap * 2u : 64u;
        HrRuleItem *nr = (HrRuleItem *)realloc(b->rules, ncap * sizeof(HrRuleItem));
        if (!nr) {
            hr_set_err(b, "out of memory for CSS rules");
            return false;
        }
        b->rules = nr;
        b->rule_cap = ncap;
    }
    b->rules[b->rule_count++] = *item;
    return true;
}

/** Map a CSS element tag name (or '*') to its TAG_* enum ID, or -1 if unknown. */
static int hr_find_tag(const char *name, size_t len)
{
    static const struct {
        const char *name;
        uint8_t tag;
    } kTags[] = {
        {"*", 0u}, {"box", TAG_BOX}, {"btn", TAG_BTN}, {"label", TAG_LABEL},
        {"input", TAG_INPUT}, {"checkbox", TAG_CHECKBOX}, {"switch", TAG_SWITCH},
        {"radio", TAG_RADIO}, {"progress", TAG_PROGRESS}, {"slider", TAG_SLIDER},
        {"select", TAG_SELECT}, {"divider", TAG_DIVIDER}, {"image", TAG_IMAGE},
        {"modal", TAG_MODAL}, {"tabs", TAG_TABS}, {"spinbox", TAG_SPINBOX},
        {"canvas", TAG_CANVAS}, {"spinner", TAG_SPINNER}, {"list", TAG_LIST},
        {"menubar", TAG_MENUBAR}, {"splitter", TAG_SPLITTER}, {"accordion", TAG_ACCORDION},
        {"tree", TAG_TREE}, {"textarea", TAG_TEXTAREA}, {"keyboard", TAG_KEYBOARD},
        {"roller", TAG_ROLLER}, {"pageview", TAG_PAGEVIEW}, {"arc", TAG_ARC},
        {"led", TAG_LED}, {"chart", TAG_CHART}, {"gauge", TAG_GAUGE},
        {"combobox", TAG_COMBOBOX}, {"datepicker", TAG_DATEPICKER},
        {"colorpicker", TAG_COLORPICKER}, {"popover", TAG_POPOVER},
        {"drawer", TAG_DRAWER}, {"segmented", TAG_SEGMENTED}, {"chip", TAG_CHIP},
        {"breadcrumb", TAG_BREADCRUMB}, {"pagination", TAG_PAGINATION},
        {"gridview", TAG_GRIDVIEW}, {"richtext", TAG_RICHTEXT},
        {"docview", TAG_DOCVIEW}, {"custom", TAG_CUSTOM},
    };
    for (size_t i = 0u; i < sizeof(kTags) / sizeof(kTags[0]); i++) {
        if (strlen(kTags[i].name) == len && memcmp(kTags[i].name, name, len) == 0) {
            return (int)kTags[i].tag;
        }
    }
    return -1;
}

/** Map a pseudo-class token (hover, pressed, focused, checked, disabled) to ST_* bit. */
static int hr_find_state(const char *name, size_t len)
{
    static const struct {
        const char *name;
        uint8_t bit;
    } kStates[] = {
        {"pressed", ST_PRESSED},
        {"focused", ST_FOCUSED},
        {"checked", ST_CHECKED},
        {"disabled", ST_DISABLED},
        {"hover", ST_HOVERED},
    };
    for (size_t i = 0u; i < sizeof(kStates) / sizeof(kStates[0]); i++) {
        if (strlen(kStates[i].name) == len && memcmp(kStates[i].name, name, len) == 0) {
            return (int)kStates[i].bit;
        }
    }
    return -1;
}

/** Look up or assign a class bit index (seeded + runtime), failing if mask width overflows. */
static bool hr_intern_class(HrBuild *b, const char *name, size_t len, uint32_t *out_bit)
{
    if (len == 0u || len >= HR_CLASS_LEN) {
        hr_set_err(b, "class name empty or too long");
        return false;
    }
    for (uint32_t i = 0u; i < b->class_count; i++) {
        if (strlen(b->classes[i].name) == len &&
            memcmp(b->classes[i].name, name, len) == 0) {
            *out_bit = i;
            return true;
        }
    }
    uint32_t max_bits = (sizeof(GuiClassMask) == 4u) ? 32u : 16u;
    if (b->class_count >= max_bits) {
        hr_set_err(b, "more than %u distinct classes", max_bits);
        return false;
    }
    memcpy(b->classes[b->class_count].name, name, len);
    b->classes[b->class_count].name[len] = '\0';
    *out_bit = b->class_count++;
    return true;
}

/** Allocate a copy of @p src with CSS block comments replaced by spaces (fails if unclosed). */
static char *hr_strip_comments(HrBuild *b, const char *src)
{
    size_t len = strlen(src);
    char *out = (char *)malloc(len + 1u);
    if (!out) {
        hr_set_err(b, "out of memory stripping comments");
        return NULL;
    }
    size_t oi = 0u;
    for (size_t i = 0u; i < len;) {
        if (src[i] == '/' && src[i + 1u] == '*') {
            i += 2u;
            bool closed = false;
            while (i < len) {
                if (src[i] == '*' && src[i + 1u] == '/') {
                    i += 2u;
                    closed = true;
                    break;
                }
                i++;
            }
            if (!closed) {
                free(out);
                hr_set_err(b, "unterminated /* comment */");
                return NULL;
            }
            out[oi++] = ' ';
        } else {
            out[oi++] = src[i++];
        }
    }
    out[oi] = '\0';
    return out;
}

/** Insert or overwrite a CSS custom property (--name) in @p b's variable table. */
static bool hr_set_var(HrBuild *b, const char *name, size_t nlen,
                       const char *val, size_t vlen)
{
    for (size_t i = 0u; i < b->var_count; i++) {
        if (strlen(b->vars[i].name) == nlen &&
            memcmp(b->vars[i].name, name, nlen) == 0) {
            char *nv = hr_strdup_n(val, vlen);
            if (!nv) {
                hr_set_err(b, "out of memory");
                return false;
            }
            free(b->vars[i].val);
            b->vars[i].val = nv;
            return true;
        }
    }
    if (b->var_count >= b->var_cap) {
        size_t ncap = b->var_cap ? b->var_cap * 2u : 32u;
        HrVar *nv = (HrVar *)realloc(b->vars, ncap * sizeof(HrVar));
        if (!nv) {
            hr_set_err(b, "out of memory");
            return false;
        }
        b->vars = nv;
        b->var_cap = ncap;
    }
    char *kn = hr_strdup_n(name, nlen);
    char *kv = hr_strdup_n(val, vlen);
    if (!kn || !kv) {
        free(kn);
        free(kv);
        hr_set_err(b, "out of memory");
        return false;
    }
    b->vars[b->var_count].name = kn;
    b->vars[b->var_count].val = kv;
    b->var_count++;
    return true;
}

/** Look up the raw string value for CSS custom property @p name (NULL if undefined). */
static const char *hr_find_var(const HrBuild *b, const char *name, size_t nlen)
{
    for (size_t i = 0u; i < b->var_count; i++) {
        if (strlen(b->vars[i].name) == nlen &&
            memcmp(b->vars[i].name, name, nlen) == 0) {
            return b->vars[i].val;
        }
    }
    return NULL;
}

/** Recursively expand var(--name[, fallback]) expressions up to HR_VAR_DEPTH levels. */
static char *hr_resolve_vars(HrBuild *b, const char *val, int depth)
{
    if (depth > HR_VAR_DEPTH) {
        hr_set_err(b, "cyclic var() reference in '%s'", val);
        return NULL;
    }
    const char *p = strstr(val, "var(");
    if (!p) return hr_strdup_n(val, strlen(val));

    const size_t k_max_expanded = 4096u;
    size_t cap = strlen(val) + 64u;
    size_t len = 0u;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        hr_set_err(b, "out of memory");
        return NULL;
    }
    const char *cur = val;
    while (*cur) {
        const char *vp = strstr(cur, "var(");
        size_t chunk = vp ? (size_t)(vp - cur) : strlen(cur);
        if (chunk > k_max_expanded || len > k_max_expanded - chunk) {
            free(buf);
            hr_set_err(b, "expanded CSS var() exceeds limit");
            return NULL;
        }
        if (len + chunk + 1u > cap) {
            size_t need = len + chunk + 1u;
            cap = (need > SIZE_MAX / 2u) ? need : (need * 2u);
            char *nb = (char *)realloc(buf, cap);
            if (!nb) {
                free(buf);
                hr_set_err(b, "out of memory");
                return NULL;
            }
            buf = nb;
        }
        if (chunk > 0u) {
            memcpy(buf + len, cur, chunk);
            len += chunk;
        }
        if (!vp) break;
        const char *arg_s = vp + 4u;
        const char *close_p = strchr(arg_s, ')');
        if (!close_p) {
            free(buf);
            hr_set_err(b, "malformed var() in '%s'", val);
            return NULL;
        }
        size_t nlen = 0u;
        const char *ntrim = hr_trim_span(arg_s, close_p, &nlen);
        const char *found = hr_find_var(b, ntrim, nlen);
        if (!found) {
            free(buf);
            hr_set_err(b, "undefined CSS variable '%.*s'", (int)nlen, ntrim);
            return NULL;
        }
        char *expanded = hr_resolve_vars(b, found, depth + 1);
        if (!expanded) {
            free(buf);
            return NULL;
        }
        size_t elen = strlen(expanded);
        if (elen > k_max_expanded || len > k_max_expanded - elen) {
            free(expanded);
            free(buf);
            hr_set_err(b, "expanded CSS var() exceeds limit");
            return NULL;
        }
        if (len + elen + 1u > cap) {
            size_t need = len + elen + 1u;
            cap = (need > SIZE_MAX / 2u) ? need : (need * 2u);
            char *nb = (char *)realloc(buf, cap);
            if (!nb) {
                free(expanded);
                free(buf);
                hr_set_err(b, "out of memory");
                return NULL;
            }
            buf = nb;
        }
        memcpy(buf + len, expanded, elen);
        len += elen;
        free(expanded);
        cur = close_p + 1u;
    }
    buf[len] = '\0';
    return buf;
}

/** Parse custom-property declarations inside a :root { ... } block into @p b. */
static bool hr_parse_root_decls(HrBuild *b, const char *body, const char *end)
{
    const char *p = body;
    while (p < end) {
        const char *semi = (const char *)memchr(p, ';', (size_t)(end - p));
        const char *d_end = semi ? semi : end;
        size_t dlen = 0u;
        const char *dtrim = hr_trim_span(p, d_end, &dlen);
        if (dlen > 0u) {
            const char *colon = (const char *)memchr(dtrim, ':', dlen);
            if (!colon) {
                hr_set_err(b, "malformed :root declaration");
                return false;
            }
            size_t klen = 0u, vlen = 0u;
            const char *k = hr_trim_span(dtrim, colon, &klen);
            const char *v = hr_trim_span(colon + 1, dtrim + dlen, &vlen);
            if (klen < 3u || k[0] != '-' || k[1] != '-' || vlen == 0u) {
                hr_set_err(b, "malformed :root variable name");
                return false;
            }
            if (!hr_set_var(b, k, klen, v, vlen)) return false;
        }
        p = semi ? semi + 1 : end;
    }
    return true;
}

/** Convert one hexadecimal ASCII character to its 0..15 value. */
static bool hr_hex_digit(char c, uint32_t *out)
{
    if (c >= '0' && c <= '9') {
        *out = (uint32_t)(c - '0');
        return true;
    }
    if (c >= 'a' && c <= 'f') {
        *out = (uint32_t)(c - 'a' + 10);
        return true;
    }
    if (c >= 'A' && c <= 'F') {
        *out = (uint32_t)(c - 'A' + 10);
        return true;
    }
    return false;
}

/** Parse a two-character hexadecimal byte starting at @p p. */
static bool hr_parse_hex_byte(const char *p, uint32_t *out)
{
    uint32_t hi = 0u, lo = 0u;
    if (!hr_hex_digit(p[0], &hi) || !hr_hex_digit(p[1], &lo)) return false;
    *out = (hi << 4) | lo;
    return true;
}

/** Strictly parse a whole signed base-10 integer slice with no trailing characters. */
static bool hr_parse_int_strict(const char *s, size_t len, long *out)
{
    size_t tlen = 0u;
    const char *t = hr_trim_span(s, s + len, &tlen);
    if (tlen == 0u || tlen >= 32u) return false;
    char tmp[32];
    memcpy(tmp, t, tlen);
    tmp[tlen] = '\0';
    errno = 0;
    char *ep = NULL;
    long v = strtol(tmp, &ep, 10);
    if (errno != 0 || !ep || *ep != '\0') return false;
    *out = v;
    return true;
}

/** Strictly parse a finite double slice with no trailing garbage. */
static bool hr_parse_double_strict(const char *s, size_t len, double *out)
{
    size_t tlen = 0u;
    const char *t = hr_trim_span(s, s + len, &tlen);
    if (tlen == 0u || tlen >= 32u) return false;
    char tmp[32];
    memcpy(tmp, t, tlen);
    tmp[tlen] = '\0';
    errno = 0;
    char *ep = NULL;
    double v = strtod(tmp, &ep);
    if (errno != 0 || !ep || *ep != '\0' || v != v || v < -1e18 || v > 1e18) return false;
    *out = v;
    return true;
}

/** Parse CSS color syntax (transparent, #rgb/#rrggbb/#rrggbbaa, rgb(), rgba()) to ARGB. */
static bool hr_parse_color(HrBuild *b, const char *val, uint32_t *out_argb)
{
    size_t len = 0u;
    const char *s = hr_trim_span(val, val + strlen(val), &len);
    if (len == 11u && hr_strncaseeq(s, "transparent", 11u)) {
        *out_argb = 0x00000000u;
        return true;
    }
    if (len > 1u && s[0] == '#') {
        const char *h = s + 1;
        size_t hlen = len - 1u;
        uint32_t r = 0u, g = 0u, bl = 0u, a = 0xFFu;
        if (hlen == 3u || hlen == 4u) {
            uint32_t d0 = 0u, d1 = 0u, d2 = 0u, d3 = 15u;
            if (!hr_hex_digit(h[0], &d0) || !hr_hex_digit(h[1], &d1) ||
                !hr_hex_digit(h[2], &d2) ||
                (hlen == 4u && !hr_hex_digit(h[3], &d3))) {
                hr_set_err(b, "bad hex color '%s'", val);
                return false;
            }
            r = d0 * 17u;
            g = d1 * 17u;
            bl = d2 * 17u;
            a = d3 * 17u;
        } else if (hlen == 6u || hlen == 8u) {
            if (!hr_parse_hex_byte(h, &r) || !hr_parse_hex_byte(h + 2, &g) ||
                !hr_parse_hex_byte(h + 4, &bl) ||
                (hlen == 8u && !hr_parse_hex_byte(h + 6, &a))) {
                hr_set_err(b, "bad hex color '%s'", val);
                return false;
            }
        } else {
            hr_set_err(b, "bad hex color '%s'", val);
            return false;
        }
        *out_argb = (a << 24) | (r << 16) | (g << 8) | bl;
        return true;
    }

    bool is_rgba = (len >= 6u && hr_strncaseeq(s, "rgba(", 5u) && s[len - 1u] == ')');
    bool is_rgb = (!is_rgba && len >= 5u && hr_strncaseeq(s, "rgb(", 4u) && s[len - 1u] == ')');
    if (is_rgb || is_rgba) {
        const char *p = s + (is_rgba ? 5u : 4u);
        const char *pend = s + len - 1u;
        long ch[3] = {0, 0, 0};
        for (int ci = 0; ci < 3; ci++) {
            const char *comma = (const char *)memchr(p, ',', (size_t)(pend - p));
            if ((ci < 2 || is_rgba) && !comma) {
                hr_set_err(b, "bad color syntax '%s'", val);
                return false;
            }
            if (ci == 2 && !is_rgba && comma != NULL) {
                hr_set_err(b, "bad color syntax '%s'", val);
                return false;
            }
            const char *cend = comma ? comma : pend;
            if (!hr_parse_int_strict(p, (size_t)(cend - p), &ch[ci]) ||
                ch[ci] < 0 || ch[ci] > 255) {
                hr_set_err(b, "bad color channel in '%s'", val);
                return false;
            }
            p = comma ? comma + 1 : pend;
        }
        uint32_t a = 255u;
        if (is_rgba) {
            size_t alen = 0u;
            const char *ap = hr_trim_span(p, pend, &alen);
            double af = 1.0;
            if (alen > 0u && ap[alen - 1u] == '%') {
                if (!hr_parse_double_strict(ap, alen - 1u, &af)) {
                    hr_set_err(b, "bad alpha in '%s'", val);
                    return false;
                }
                af /= 100.0;
            } else {
                if (!hr_parse_double_strict(ap, alen, &af)) {
                    hr_set_err(b, "bad alpha in '%s'", val);
                    return false;
                }
            }
            if (af < 0.0 || af > 1.0) {
                hr_set_err(b, "alpha out of range in '%s'", val);
                return false;
            }
            a = (uint32_t)hr_round_to_long(af * 255.0);
        }
        *out_argb = (a << 24) | ((uint32_t)ch[0] << 16) | ((uint32_t)ch[1] << 8) |
                    (uint32_t)ch[2];
        return true;
    }

    hr_set_err(b, "unsupported color '%s'", val);
    return false;
}

/** Parse 'auto', '<n>%', or '<n>px' length values into int16 + UNIT_* enum. */
static bool hr_parse_length(HrBuild *b, const char *s, size_t len,
                            int16_t *out_val, uint8_t *out_unit, const char *prop)
{
    size_t tlen = 0u;
    const char *t = hr_trim_span(s, s + len, &tlen);
    if (tlen == 4u && memcmp(t, "auto", 4u) == 0) {
        *out_val = 0;
        *out_unit = UNIT_AUTO;
        return true;
    }
    if (tlen > 1u && t[tlen - 1u] == '%') {
        long v = 0;
        if (!hr_parse_int_strict(t, tlen - 1u, &v) || v < -32768 || v > 32767) {
            hr_set_err(b, "%s: bad percent '%.*s'", prop, (int)tlen, t);
            return false;
        }
        *out_val = (int16_t)v;
        *out_unit = UNIT_PCT;
        return true;
    }
    size_t nlen = (tlen > 2u && t[tlen - 2u] == 'p' && t[tlen - 1u] == 'x') ? tlen - 2u : tlen;
    long v = 0;
    if (!hr_parse_int_strict(t, nlen, &v) || v < -32768 || v > 32767) {
        hr_set_err(b, "%s: bad length '%.*s'", prop, (int)tlen, t);
        return false;
    }
    *out_val = (int16_t)v;
    *out_unit = UNIT_PX;
    return true;
}

/** Parse a non-negative 0..255 pixel integer property value. */
static bool hr_parse_u8_px(HrBuild *b, const char *s, size_t len,
                           int16_t *out_val, const char *prop)
{
    int16_t v = 0;
    uint8_t u = 0u;
    if (!hr_parse_length(b, s, len, &v, &u, prop)) return false;
    if (u != UNIT_PX || v < 0 || v > 255) {
        hr_set_err(b, "%s: value %d must be 0..255px", prop, (int)v);
        return false;
    }
    *out_val = v;
    return true;
}

/** Parse 1-value or 2-value (vertical horizontal) box shorthand properties (e.g. padding). */
static bool hr_parse_box_2(HrBuild *b, const char *val, const char *prop,
                           uint8_t y_pid, uint8_t x_pid)
{
    size_t len = 0u;
    const char *p = hr_trim_span(val, val + strlen(val), &len);
    const char *pend = p + len;
    const char *toks[3];
    size_t tlens[3];
    int ntok = 0;
    while (p < pend && ntok < 3) {
        while (p < pend && isspace((unsigned char)*p)) p++;
        if (p >= pend) break;
        const char *ts = p;
        while (p < pend && !isspace((unsigned char)*p)) p++;
        toks[ntok] = ts;
        tlens[ntok] = (size_t)(p - ts);
        ntok++;
    }
    if (ntok == 1) {
        int16_t v = 0;
        return hr_parse_u8_px(b, toks[0], tlens[0], &v, prop) &&
               hr_push_prop_i16(b, y_pid, UNIT_PX, v);
    }
    if (ntok == 2) {
        int16_t vy = 0, vx = 0;
        return hr_parse_u8_px(b, toks[0], tlens[0], &vy, prop) &&
               hr_parse_u8_px(b, toks[1], tlens[1], &vx, prop) &&
               hr_push_prop_i16(b, y_pid, UNIT_PX, vy) &&
               hr_push_prop_i16(b, x_pid, UNIT_PX, vx);
    }
    hr_set_err(b, "%s: '%s' expects 1 or 2 values", prop, val);
    return false;
}

/** Parse comma-separated CSS transition clauses into transition mask and duration cs. */
static bool hr_parse_transition(HrBuild *b, const char *val)
{
    size_t len = 0u;
    const char *s = hr_trim_span(val, val + strlen(val), &len);
    if (len == 4u && hr_strncaseeq(s, "none", 4u)) {
        return hr_push_prop_u16(b, PROP_TRANSITION, UNIT_RAW, 0u);
    }

    uint16_t trans_mask = 0u;
    uint16_t trans_cs = 0u;
    const char *p = s;
    const char *pend = s + len;
    int clauses = 0;
    while (p < pend) {
        const char *comma = (const char *)memchr(p, ',', (size_t)(pend - p));
        const char *cend = comma ? comma : pend;
        size_t clen = 0u;
        const char *cs = hr_trim_span(p, cend, &clen);
        if (clen > 0u) {
            clauses++;
            const char *toks[4];
            size_t tlens[4];
            int nt = 0;
            const char *q = cs;
            const char *qend = cs + clen;
            while (q < qend && nt < 4) {
                while (q < qend && isspace((unsigned char)*q)) q++;
                if (q >= qend) break;
                const char *ts = q;
                while (q < qend && !isspace((unsigned char)*q)) q++;
                toks[nt] = ts;
                tlens[nt] = (size_t)(q - ts);
                nt++;
            }
            if (nt < 2 || nt > 3) {
                hr_set_err(b, "transition: malformed clause in '%s'", val);
                return false;
            }
            uint16_t pbit = 0u;
            if (tlens[0] == 3u && hr_strncaseeq(toks[0], "all", 3u)) {
                pbit = EGUI_TRANS_ALL;
            } else if ((tlens[0] == 10u && hr_strncaseeq(toks[0], "background", 10u)) ||
                       (tlens[0] == 16u && hr_strncaseeq(toks[0], "background-color", 16u)) ||
                       (tlens[0] == 12u && hr_strncaseeq(toks[0], "border-color", 12u))) {
                pbit = EGUI_TRANS_BG;
            } else if (tlens[0] == 5u && hr_strncaseeq(toks[0], "color", 5u)) {
                pbit = EGUI_TRANS_COLOR;
            } else if (tlens[0] == 7u && hr_strncaseeq(toks[0], "opacity", 7u)) {
                pbit = EGUI_TRANS_OPACITY;
            } else {
                hr_set_err(b, "transition: unsupported property '%.*s'",
                           (int)tlens[0], toks[0]);
                return false;
            }
            if (nt == 3) {
                bool ok_ease =
                    (tlens[2] == 4u && hr_strncaseeq(toks[2], "ease", 4u)) ||
                    (tlens[2] == 8u && hr_strncaseeq(toks[2], "ease-out", 8u)) ||
                    (tlens[2] == 7u && hr_strncaseeq(toks[2], "ease-in", 7u)) ||
                    (tlens[2] == 11u && hr_strncaseeq(toks[2], "ease-in-out", 11u)) ||
                    (tlens[2] == 6u && hr_strncaseeq(toks[2], "linear", 6u));
                if (!ok_ease) {
                    hr_set_err(b, "transition: unsupported easing '%.*s'",
                               (int)tlens[2], toks[2]);
                    return false;
                }
            }
            double ms = 0.0;
            if (tlens[1] > 2u && hr_strncaseeq(toks[1] + tlens[1] - 2u, "ms", 2u)) {
                if (!hr_parse_double_strict(toks[1], tlens[1] - 2u, &ms)) {
                    hr_set_err(b, "transition: bad duration");
                    return false;
                }
            } else if (tlens[1] > 1u && (toks[1][tlens[1] - 1u] == 's' || toks[1][tlens[1] - 1u] == 'S')) {
                if (!hr_parse_double_strict(toks[1], tlens[1] - 1u, &ms)) {
                    hr_set_err(b, "transition: bad duration");
                    return false;
                }
                ms *= 1000.0;
            } else {
                hr_set_err(b, "transition: duration must end with ms or s");
                return false;
            }
            if (ms < 0.0) {
                hr_set_err(b, "transition: negative duration");
                return false;
            }
            uint16_t dur_cs = 0u;
            if (ms > 0.0) {
                long r = hr_round_to_long(ms / 10.0);
                if (r < 1) r = 1;
                if (r > 255) r = 255;
                dur_cs = (uint16_t)r;
            }
            trans_mask = (uint16_t)(trans_mask | pbit);
            if (dur_cs > trans_cs) trans_cs = dur_cs;
        }
        p = comma ? comma + 1 : pend;
    }
    if (clauses == 0) {
        hr_set_err(b, "transition: empty value");
        return false;
    }
    if (trans_cs == 0u) trans_mask = 0u;
    return hr_push_prop_u16(b, PROP_TRANSITION, UNIT_RAW,
                            (uint16_t)((trans_mask << 8) | trans_cs));
}

/** Look up and emit a keyword enum value for CSS property @p pid (flex, align, cursor, etc.). */
static bool hr_parse_enum(HrBuild *b, uint8_t pid, const char *prop, const char *val)
{
    static const struct {
        uint8_t pid;
        const char *k;
        uint16_t v;
    } kEnums[] = {
        {PROP_FLEX_DIR, "row", FLEX_ROW},
        {PROP_FLEX_DIR, "column", FLEX_COL},
        {PROP_JUSTIFY, "start", ALIGN_START},
        {PROP_JUSTIFY, "center", ALIGN_CENTER},
        {PROP_JUSTIFY, "end", ALIGN_END},
        {PROP_JUSTIFY, "space-between", ALIGN_BETWEEN},
        {PROP_ALIGN, "start", ALIGN_START},
        {PROP_ALIGN, "center", ALIGN_CENTER},
        {PROP_ALIGN, "end", ALIGN_END},
        {PROP_ALIGN, "stretch", ALIGN_STRETCH},
        {PROP_DISPLAY, "flex", 0u},
        {PROP_DISPLAY, "none", 1u},
        {PROP_POSITION, "static", POS_STATIC},
        {PROP_POSITION, "absolute", POS_ABSOLUTE},
        {PROP_TEXT_ALIGN, "auto", TEXT_ALIGN_AUTO},
        {PROP_TEXT_ALIGN, "left", TEXT_ALIGN_LEFT},
        {PROP_TEXT_ALIGN, "center", TEXT_ALIGN_CENTER},
        {PROP_TEXT_ALIGN, "right", TEXT_ALIGN_RIGHT},
        {PROP_OVERFLOW, "visible", OVERFLOW_VISIBLE},
        {PROP_OVERFLOW, "hidden", OVERFLOW_HIDDEN},
        {PROP_OVERFLOW, "scroll", OVERFLOW_SCROLL},
        {PROP_OVERFLOW, "auto", OVERFLOW_AUTO},
        {PROP_CURSOR, "default", EGUI_CURSOR_DEFAULT},
        {PROP_CURSOR, "pointer", EGUI_CURSOR_POINTER},
        {PROP_CURSOR, "text", EGUI_CURSOR_TEXT},
        {PROP_CURSOR, "ew-resize", EGUI_CURSOR_RESIZE_H},
        {PROP_CURSOR, "col-resize", EGUI_CURSOR_RESIZE_H},
        {PROP_CURSOR, "ns-resize", EGUI_CURSOR_RESIZE_V},
        {PROP_CURSOR, "row-resize", EGUI_CURSOR_RESIZE_V},
        {PROP_CURSOR, "grab", EGUI_CURSOR_GRAB},
        {PROP_CURSOR, "not-allowed", EGUI_CURSOR_NOT_ALLOWED},
        {PROP_WHITE_SPACE, "nowrap", 0u},
        {PROP_WHITE_SPACE, "normal", 1u},
        {PROP_FLEX_WRAP, "nowrap", FLEX_NOWRAP},
        {PROP_FLEX_WRAP, "wrap", FLEX_WRAP},
    };
    size_t len = 0u;
    const char *v = hr_trim_span(val, val + strlen(val), &len);
    for (size_t i = 0u; i < sizeof(kEnums) / sizeof(kEnums[0]); i++) {
        if (kEnums[i].pid == pid && strlen(kEnums[i].k) == len &&
            memcmp(kEnums[i].k, v, len) == 0) {
            return hr_push_prop_u16(b, pid, UNIT_RAW, kEnums[i].v);
        }
    }
    hr_set_err(b, "%s: unsupported value '%s'", prop, val);
    return false;
}

/** Parse and compile a single 'key: val' CSS property declaration into @p b. */
static bool hr_parse_prop(HrBuild *b, const char *key, const char *val)
{
    if (strcmp(key, "background-color") == 0) {
        uint32_t c = 0u;
        return hr_parse_color(b, val, &c) && hr_push_prop_color(b, PROP_BG_COLOR, c);
    }
    if (strcmp(key, "color") == 0) {
        uint32_t c = 0u;
        return hr_parse_color(b, val, &c) && hr_push_prop_color(b, PROP_TEXT_COLOR, c);
    }
    if (strcmp(key, "border-color") == 0) {
        uint32_t c = 0u;
        return hr_parse_color(b, val, &c) && hr_push_prop_color(b, PROP_BORDER_COLOR, c);
    }
    if (strcmp(key, "width") == 0 || strcmp(key, "height") == 0 ||
        strcmp(key, "max-width") == 0 || strcmp(key, "min-width") == 0) {
        uint8_t pid = PROP_WIDTH;
        if (key[0] == 'h') pid = PROP_HEIGHT;
        else if (key[0] == 'm' && key[1] == 'a') pid = PROP_MAX_WIDTH;
        else if (key[0] == 'm' && key[1] == 'i') pid = PROP_MIN_WIDTH;
        int16_t v = 0;
        uint8_t u = 0u;
        return hr_parse_length(b, val, strlen(val), &v, &u, key) &&
               hr_push_prop_i16(b, pid, u, v);
    }
    if (strcmp(key, "left") == 0 || strcmp(key, "top") == 0) {
        uint8_t pid = (key[0] == 'l') ? PROP_LEFT : PROP_TOP;
        int16_t v = 0;
        uint8_t u = 0u;
        if (!hr_parse_length(b, val, strlen(val), &v, &u, key)) return false;
        if (u != UNIT_PX) {
            hr_set_err(b, "%s: must be pixel length", key);
            return false;
        }
        return hr_push_prop_i16(b, pid, UNIT_PX, v);
    }
    if (strcmp(key, "padding") == 0) {
        return hr_parse_box_2(b, val, key, PROP_PAD, PROP_PAD_X);
    }
    if (strcmp(key, "padding-x") == 0 || strcmp(key, "padding-inline") == 0) {
        int16_t v = 0;
        return hr_parse_u8_px(b, val, strlen(val), &v, key) &&
               hr_push_prop_i16(b, PROP_PAD_X, UNIT_PX, v);
    }
    if (strcmp(key, "padding-y") == 0 || strcmp(key, "padding-block") == 0) {
        int16_t v = 0;
        return hr_parse_u8_px(b, val, strlen(val), &v, key) &&
               hr_push_prop_i16(b, PROP_PAD_Y, UNIT_PX, v);
    }
    if (strcmp(key, "margin") == 0) {
        return hr_parse_box_2(b, val, key, PROP_MARGIN, PROP_MARGIN_X);
    }
    if (strcmp(key, "margin-x") == 0 || strcmp(key, "margin-inline") == 0) {
        int16_t v = 0;
        return hr_parse_u8_px(b, val, strlen(val), &v, key) &&
               hr_push_prop_i16(b, PROP_MARGIN_X, UNIT_PX, v);
    }
    if (strcmp(key, "margin-y") == 0 || strcmp(key, "margin-block") == 0) {
        int16_t v = 0;
        return hr_parse_u8_px(b, val, strlen(val), &v, key) &&
               hr_push_prop_i16(b, PROP_MARGIN_Y, UNIT_PX, v);
    }
    if (strcmp(key, "transition") == 0) {
        return hr_parse_transition(b, val);
    }
    if (strcmp(key, "opacity") == 0) {
        size_t len = 0u;
        const char *t = hr_trim_span(val, val + strlen(val), &len);
        double f = 1.0;
        if (len > 1u && t[len - 1u] == '%') {
            if (!hr_parse_double_strict(t, len - 1u, &f)) {
                hr_set_err(b, "opacity: bad value '%s'", val);
                return false;
            }
            f /= 100.0;
        } else if (!hr_parse_double_strict(t, len, &f)) {
            hr_set_err(b, "opacity: bad value '%s'", val);
            return false;
        }
        if (f < 0.0 || f > 1.0) {
            hr_set_err(b, "opacity: '%s' out of 0..1", val);
            return false;
        }
        int16_t alpha = (int16_t)hr_round_to_long(f * 255.0);
        return hr_push_prop_i16(b, PROP_OPACITY, UNIT_PX, alpha);
    }
    if (strcmp(key, "font-weight") == 0) {
        size_t len = 0u;
        const char *t = hr_trim_span(val, val + strlen(val), &len);
        uint16_t bold = 0u;
        if ((len == 4u && strncmp(t, "bold", 4u) == 0) ||
            (len == 3u && (strncmp(t, "600", 3u) == 0 || strncmp(t, "700", 3u) == 0 ||
                           strncmp(t, "800", 3u) == 0 || strncmp(t, "900", 3u) == 0))) {
            bold = 1u;
        } else if ((len == 6u && strncmp(t, "normal", 6u) == 0) ||
                   (len == 3u && (strncmp(t, "400", 3u) == 0 || strncmp(t, "500", 3u) == 0))) {
            bold = 0u;
        } else {
            hr_set_err(b, "font-weight: unsupported '%s'", val);
            return false;
        }
        return hr_push_prop_u16(b, PROP_FONT_WEIGHT, UNIT_RAW, bold);
    }

    static const struct {
        const char *name;
        uint8_t pid;
    } kU8Props[] = {
        {"gap", PROP_GAP},
        {"border-radius", PROP_RADIUS},
        {"border-width", PROP_BORDER_W},
        {"flex-grow", PROP_FLEX_GROW},
        {"font-size", PROP_FONT_SIZE},
        {"elevation", PROP_ELEVATION},
    };
    for (size_t i = 0u; i < sizeof(kU8Props) / sizeof(kU8Props[0]); i++) {
        if (strcmp(key, kU8Props[i].name) == 0) {
            int16_t v = 0;
            return hr_parse_u8_px(b, val, strlen(val), &v, key) &&
                   hr_push_prop_i16(b, kU8Props[i].pid, UNIT_PX, v);
        }
    }

    static const struct {
        const char *name;
        uint8_t pid;
    } kEnumProps[] = {
        {"flex-direction", PROP_FLEX_DIR},
        {"justify-content", PROP_JUSTIFY},
        {"align-items", PROP_ALIGN},
        {"display", PROP_DISPLAY},
        {"position", PROP_POSITION},
        {"text-align", PROP_TEXT_ALIGN},
        {"overflow", PROP_OVERFLOW},
        {"cursor", PROP_CURSOR},
        {"white-space", PROP_WHITE_SPACE},
        {"flex-wrap", PROP_FLEX_WRAP},
    };
    for (size_t i = 0u; i < sizeof(kEnumProps) / sizeof(kEnumProps[0]); i++) {
        if (strcmp(key, kEnumProps[i].name) == 0) {
            return hr_parse_enum(b, kEnumProps[i].pid, key, val);
        }
    }

    hr_set_err(b, "unsupported CSS property '%s'", key);
    return false;
}

/** Parse one CSS selector component (tag, .class, :state) and push a compiled rule item. */
static bool hr_parse_selector(HrBuild *b, const char *sel, size_t len,
                              uint16_t order, uint16_t prop_offset,
                              uint8_t prop_count)
{
    uint8_t tag = 0u;
    uint8_t st_mask = 0u;
    GuiClassMask cls_mask = 0u;
    uint16_t spec_cls = 0u;

    size_t tlen_all = 0u;
    const char *p = hr_trim_span(sel, sel + len, &tlen_all);
    const char *pend = p + tlen_all;
    while (p < pend) {
        if (isspace((unsigned char)*p)) {
            hr_set_err(b, "unsupported descendant combinator in selector '%.*s'",
                       (int)len, sel);
            return false;
        }
        char prefix = *p;
        if (prefix == '.' || prefix == ':') {
            p++;
            const char *ts = p;
            while (p < pend && (isalnum((unsigned char)*p) || *p == '_' || *p == '-')) p++;
            size_t tlen = (size_t)(p - ts);
            if (tlen == 0u) {
                hr_set_err(b, "malformed selector '%.*s'", (int)len, sel);
                return false;
            }
            if (prefix == '.') {
                uint32_t bit = 0u;
                if (!hr_intern_class(b, ts, tlen, &bit)) return false;
                GuiClassMask cm = (GuiClassMask)((GuiClassMask)1u << bit);
                if ((cls_mask & cm) == 0u) {
                    cls_mask = (GuiClassMask)(cls_mask | cm);
                    spec_cls++;
                }
            } else {
                int sbit = hr_find_state(ts, tlen);
                if (sbit < 0) {
                    hr_set_err(b, "unsupported state ':%.*s'", (int)tlen, ts);
                    return false;
                }
                uint8_t sm = (uint8_t)sbit;
                if ((st_mask & sm) == 0u) {
                    st_mask = (uint8_t)(st_mask | sm);
                    spec_cls++;
                }
            }
        } else if (prefix == '*') {
            p++;
            tag = 0u;
        } else if (isalnum((unsigned char)prefix) || prefix == '_' || prefix == '-') {
            const char *ts = p;
            while (p < pend && (isalnum((unsigned char)*p) || *p == '_' || *p == '-')) p++;
            size_t tlen = (size_t)(p - ts);
            int tid = hr_find_tag(ts, tlen);
            if (tid < 0) {
                hr_set_err(b, "unsupported tag '%.*s'", (int)tlen, ts);
                return false;
            }
            tag = (uint8_t)tid;
        } else {
            hr_set_err(b, "unsupported selector token in '%.*s'", (int)len, sel);
            return false;
        }
    }

    uint16_t spec = (uint16_t)(((uint32_t)spec_cls << 4) | (tag != 0u ? 1u : 0u));
    if (spec > 0xFFu || order > 0xFFu) {
        hr_set_err(b, "CSS rule specificity/order exceeded 8-bit escape field");
        return false;
    }
    HrRuleItem item;
    item.rule.escape = (uint16_t)(((uint32_t)spec << 8) | (uint32_t)order);
    item.rule.tag = tag;
    item.rule.state_mask = st_mask;
    item.rule.class_mask = cls_mask;
    item.rule.prop_offset = prop_offset;
    item.rule.prop_count = prop_count;
    item.spec = spec;
    item.order = order;
    item.emit_seq = (uint32_t)b->rule_count;
    return hr_push_rule(b, &item);
}

/** qsort comparator ordering rules by specificity, source rule order, and emit sequence. */
static int hr_cmp_rules(const void *pa, const void *pb)
{
    const HrRuleItem *a = (const HrRuleItem *)pa;
    const HrRuleItem *b = (const HrRuleItem *)pb;
    if (a->spec != b->spec) return (a->spec < b->spec) ? -1 : 1;
    if (a->order != b->order) return (a->order < b->order) ? -1 : 1;
    return (a->emit_seq < b->emit_seq) ? -1 : (a->emit_seq > b->emit_seq ? 1 : 0);
}

/** Parse a complete stylesheet string (:root vars + rule blocks) into @p b. */
static bool hr_parse_css(HrBuild *b, const char *src)
{
    char *clean = hr_strip_comments(b, src);
    if (!clean) return false;

    /* First pass: collect all :root custom properties so forward var() references work. */
    const char *rp = clean;
    while (*rp) {
        while (*rp && isspace((unsigned char)*rp)) rp++;
        if (!*rp) break;
        const char *lbrace = strchr(rp, '{');
        if (!lbrace) {
            hr_set_err(b, "expected '{' in CSS");
            free(clean);
            return false;
        }
        const char *rbrace = strchr(lbrace + 1, '}');
        if (!rbrace) {
            hr_set_err(b, "missing '}' in CSS");
            free(clean);
            return false;
        }
        size_t slen = 0u;
        const char *strim = hr_trim_span(rp, lbrace, &slen);
        if (slen == 5u && memcmp(strim, ":root", 5u) == 0) {
            if (!hr_parse_root_decls(b, lbrace + 1, rbrace)) {
                free(clean);
                return false;
            }
        }
        rp = rbrace + 1;
    }

    const char *p = clean;
    uint16_t order = 0u;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;

        const char *lbrace = strchr(p, '{');
        if (!lbrace) {
            hr_set_err(b, "expected '{' in CSS");
            free(clean);
            return false;
        }
        const char *rbrace = strchr(lbrace + 1, '}');
        if (!rbrace) {
            hr_set_err(b, "missing '}' in CSS");
            free(clean);
            return false;
        }
        size_t slen = 0u;
        const char *strim = hr_trim_span(p, lbrace, &slen);
        if (slen == 5u && memcmp(strim, ":root", 5u) == 0) {
            p = rbrace + 1;
            continue;
        }
        if (slen == 0u) {
            hr_set_err(b, "empty selector before '{'");
            free(clean);
            return false;
        }

        size_t prop_start = b->prop_count;
        const char *dp = lbrace + 1;
        while (dp < rbrace) {
            const char *semi = (const char *)memchr(dp, ';', (size_t)(rbrace - dp));
            const char *dend = semi ? semi : rbrace;
            size_t dlen = 0u;
            const char *dtrim = hr_trim_span(dp, dend, &dlen);
            if (dlen > 0u) {
                const char *colon = (const char *)memchr(dtrim, ':', dlen);
                if (!colon) {
                    hr_set_err(b, "malformed declaration '%.*s'", (int)dlen, dtrim);
                    free(clean);
                    return false;
                }
                size_t klen = 0u, vlen = 0u;
                const char *k = hr_trim_span(dtrim, colon, &klen);
                const char *v = hr_trim_span(colon + 1, dtrim + dlen, &vlen);
                if (klen == 0u || vlen == 0u) {
                    hr_set_err(b, "empty property key or value");
                    free(clean);
                    return false;
                }
                char *key_z = hr_strdup_n(k, klen);
                char *val_raw = hr_strdup_n(v, vlen);
                if (!key_z || !val_raw) {
                    free(key_z);
                    free(val_raw);
                    hr_set_err(b, "out of memory");
                    free(clean);
                    return false;
                }
                char *val_z = hr_resolve_vars(b, val_raw, 0);
                free(val_raw);
                if (!val_z) {
                    free(key_z);
                    free(clean);
                    return false;
                }
                bool ok = hr_parse_prop(b, key_z, val_z);
                free(key_z);
                free(val_z);
                if (!ok) {
                    free(clean);
                    return false;
                }
            }
            dp = semi ? semi + 1 : rbrace;
        }

        size_t prop_n = b->prop_count - prop_start;
        if (prop_start > 0xFFFFu || prop_n > 0xFFu) {
            hr_set_err(b, "property table exceeded 16-bit offset or 8-bit count");
            free(clean);
            return false;
        }

        const char *sp = strim;
        const char *spend = strim + slen;
        while (sp < spend) {
            const char *comma = (const char *)memchr(sp, ',', (size_t)(spend - sp));
            const char *send = comma ? comma : spend;
            size_t tok_len = 0u;
            const char *tok = hr_trim_span(sp, send, &tok_len);
            if (tok_len > 0u) {
                if (!hr_parse_selector(b, tok, tok_len, order,
                                       (uint16_t)prop_start, (uint8_t)prop_n)) {
                    free(clean);
                    return false;
                }
            }
            sp = comma ? comma + 1 : spend;
        }
        order++;
        p = rbrace + 1;
    }

    free(clean);
    if (b->rule_count > 0u) {
        qsort(b->rules, b->rule_count, sizeof(HrRuleItem), hr_cmp_rules);
    }
    return true;
}

/** Allocate a hot-reload context watching @p css_path and pre-seeding AOT class indices. */
EguiCssHotReload *egui_css_hotreload_create(const char *css_path,
                                             const char *const *seed_classes,
                                             uint32_t seed_class_count)
{
    EguiCssHotReload *hr = (EguiCssHotReload *)calloc(1u, sizeof(EguiCssHotReload));
    if (!hr) return NULL;
    if (css_path) {
        hr->path = hr_strdup_n(css_path, strlen(css_path));
        if (!hr->path) {
            free(hr);
            return NULL;
        }
    }
    uint32_t max_bits = (sizeof(GuiClassMask) == 4u) ? 32u : 16u;
    if (seed_classes && seed_class_count > 0u) {
        uint32_t lim = (seed_class_count < max_bits) ? seed_class_count : max_bits;
        for (uint32_t i = 0u; i < lim; i++) {
            if (!seed_classes[i]) continue;
            size_t slen = strlen(seed_classes[i]);
            if (slen >= HR_CLASS_LEN) slen = HR_CLASS_LEN - 1u;
            memcpy(hr->seed_classes[hr->seed_count].name, seed_classes[i], slen);
            hr->seed_classes[hr->seed_count].name[slen] = '\0';
            hr->active_classes[hr->seed_count] = hr->seed_classes[hr->seed_count];
            hr->seed_count++;
        }
        hr->active_class_count = hr->seed_count;
    }
    return hr;
}

/** Release all stylesheet allocations and free the hot-reload context. */
void egui_css_hotreload_destroy(EguiCssHotReload *hr)
{
    if (!hr) return;
    hr->sheet.rules = NULL;
    hr->sheet.rule_count = 0u;
    hr->sheet.props = NULL;
    free(hr->path);
    free(hr->rules);
    free(hr->props);
    free(hr);
}

/** Parse CSS from memory and atomically swap active rules/props only on success. */
bool egui_css_hotreload_load_string(EguiCssHotReload *hr,
                                     const char *css_text,
                                     char *err_buf,
                                     size_t err_cap)
{
    if (!hr || !css_text) {
        if (err_buf && err_cap > 0u) {
            (void)snprintf(err_buf, err_cap, "invalid NULL argument");
        }
        return false;
    }

    HrBuild b;
    memset(&b, 0, sizeof(b));
    for (uint32_t i = 0u; i < hr->seed_count; i++) {
        b.classes[i] = hr->seed_classes[i];
    }
    b.class_count = hr->seed_count;

    if (!hr_parse_css(&b, css_text)) {
        if (b.err[0] == '\0') hr_set_err(&b, "CSS parse failed");
        (void)snprintf(hr->last_error, sizeof(hr->last_error), "%s", b.err);
        if (err_buf && err_cap > 0u) {
            (void)snprintf(err_buf, err_cap, "%s", b.err);
        }
        hr_build_free(&b);
        return false;
    }

    CssRule *final_rules = NULL;
    if (b.rule_count > 0u) {
        if (b.rule_count > 0xFFFFu) {
            hr_set_err(&b, "too many CSS rules");
            (void)snprintf(hr->last_error, sizeof(hr->last_error), "%s", b.err);
            if (err_buf && err_cap > 0u) {
                (void)snprintf(err_buf, err_cap, "%s", b.err);
            }
            hr_build_free(&b);
            return false;
        }
        final_rules = (CssRule *)malloc(b.rule_count * sizeof(CssRule));
        if (!final_rules) {
            (void)snprintf(hr->last_error, sizeof(hr->last_error), "out of memory");
            if (err_buf && err_cap > 0u) {
                (void)snprintf(err_buf, err_cap, "%s", hr->last_error);
            }
            hr_build_free(&b);
            return false;
        }
        for (size_t i = 0u; i < b.rule_count; i++) {
            final_rules[i] = b.rules[i].rule;
        }
    }

    /* Atomic commit: swap newly compiled rules/props into live hotreload state. */
    free(hr->rules);
    free(hr->props);
    hr->rules = final_rules;
    hr->props = b.props;
    hr->sheet.rules = hr->rules;
    hr->sheet.rule_count = (uint16_t)b.rule_count;
    hr->sheet.props = hr->props;
    for (uint32_t i = 0u; i < b.class_count; i++) {
        hr->active_classes[i] = b.classes[i];
    }
    hr->active_class_count = b.class_count;
    hr->loaded = true;
    hr->last_error[0] = '\0';
    if (err_buf && err_cap > 0u) err_buf[0] = '\0';

    b.props = NULL; /* ownership transferred */
    hr_build_free(&b);
    return true;
}

static int64_t hr_stat_nsec(const egui_stat_t *st)
{
#if defined(__APPLE__)
    return (int64_t)st->st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    (void)st;
    return 0;
#else
    return (int64_t)st->st_mtim.tv_nsec;
#endif
}

/** Read the entire CSS file from disk and capture its mtime/size for change detection. */
static char *hr_read_file(const char *path, int64_t *out_mtime, int64_t *out_nsec,
                          uint64_t *out_ino, int64_t *out_size, char *err, size_t err_cap)
{
    const size_t k_max_css_bytes = 4u * 1024u * 1024u;
    FILE *f = fopen(path, "rb");
    if (!f) {
        (void)snprintf(err, err_cap, "cannot open '%s'", path);
        return NULL;
    }
    egui_stat_t st;
#ifdef _WIN32
    if (_fstat(_fileno(f), &st) != 0) {
#else
    if (fstat(fileno(f), &st) != 0) {
#endif
        fclose(f);
        (void)snprintf(err, err_cap, "cannot fstat '%s'", path);
        return NULL;
    }
#if defined(S_ISREG)
    if (!S_ISREG(st.st_mode)) {
        fclose(f);
        (void)snprintf(err, err_cap, "'%s' is not a regular file", path);
        return NULL;
    }
#endif
    if (st.st_size < 0 || (uint64_t)st.st_size > k_max_css_bytes) {
        fclose(f);
        (void)snprintf(err, err_cap, "'%s' exceeds max CSS size", path);
        return NULL;
    }
    size_t cap = (st.st_size > 0) ? (size_t)st.st_size + 1u : 64u;
    if (cap > k_max_css_bytes + 1u) cap = k_max_css_bytes + 1u;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        fclose(f);
        (void)snprintf(err, err_cap, "out of memory reading '%s'", path);
        return NULL;
    }
    size_t len = 0u;
    for (;;) {
        if (len + 1u >= cap) {
            if (len >= k_max_css_bytes) {
                char extra;
                if (fread(&extra, 1u, 1u, f) > 0u) {
                    free(buf);
                    fclose(f);
                    (void)snprintf(err, err_cap, "'%s' exceeds max CSS size", path);
                    return NULL;
                }
                if (ferror(f)) {
                    free(buf);
                    fclose(f);
                    (void)snprintf(err, err_cap, "read error on '%s'", path);
                    return NULL;
                }
                break;
            }
            size_t new_cap =
                cap < (k_max_css_bytes + 1u) / 2u ? cap * 2u : k_max_css_bytes + 1u;
            char *tmp = (char *)realloc(buf, new_cap);
            if (!tmp) {
                free(buf);
                fclose(f);
                (void)snprintf(err, err_cap, "out of memory reading '%s'", path);
                return NULL;
            }
            buf = tmp;
            cap = new_cap;
        }
        size_t want = cap - len - 1u;
        size_t rd = fread(buf + len, 1u, want, f);
        len += rd;
        if (rd < want) {
            if (ferror(f)) {
                free(buf);
                fclose(f);
                (void)snprintf(err, err_cap, "read error on '%s'", path);
                return NULL;
            }
            break;
        }
    }
    fclose(f);
    buf[len] = '\0';
    *out_mtime = (int64_t)st.st_mtime;
    *out_nsec = hr_stat_nsec(&st);
    *out_ino = (uint64_t)st.st_ino;
    *out_size = (int64_t)len;
    return buf;
}

/** Read @p hr's watched file, parse it, and apply the new theme to @p ctx if valid. */
bool egui_css_hotreload_reload(EguiCssHotReload *hr, GuiCtx *ctx)
{
    if (!hr || !hr->path) return false;
    int64_t mtime = 0, nsec = 0, fsize = 0;
    uint64_t ino = 0u;
    char *text = hr_read_file(hr->path, &mtime, &nsec, &ino, &fsize,
                              hr->last_error, sizeof(hr->last_error));
    if (!text) return false;

    bool ok = egui_css_hotreload_load_string(hr, text, NULL, 0u);
    free(text);
    hr->has_stat = true;
    hr->last_mtime = mtime;
    hr->last_mtime_nsec = nsec;
    hr->last_ino = ino;
    hr->last_size = fsize;
    if (ok && ctx) {
        egui_set_theme(ctx, &hr->sheet);
    }
    return ok;
}

/** Stat the watched CSS file and reload it into @p ctx only when mtime or size changed. */
bool egui_css_hotreload_poll(EguiCssHotReload *hr, GuiCtx *ctx)
{
    if (!hr || !hr->path) return false;
    egui_stat_t st;
    if (egui_stat_fn(hr->path, &st) != 0) {
        (void)snprintf(hr->last_error, sizeof(hr->last_error),
                       "cannot stat '%s'", hr->path);
        return false;
    }
    int64_t mtime = (int64_t)st.st_mtime;
    int64_t nsec = hr_stat_nsec(&st);
    uint64_t ino = (uint64_t)st.st_ino;
    int64_t fsize = (int64_t)st.st_size;
    if (hr->has_stat && mtime == hr->last_mtime && nsec == hr->last_mtime_nsec &&
        ino == hr->last_ino && fsize == hr->last_size) {
        return false;
    }
    if (fsize == 0 && hr->has_stat && hr->last_size > 0) {
        /* Skip transient 0-byte window during non-atomic editor truncation. */
        return false;
    }
    return egui_css_hotreload_reload(hr, ctx);
}

/** Return the active parsed GuiStylesheet, or NULL before the first valid load. */
const GuiStylesheet *egui_css_hotreload_sheet(const EguiCssHotReload *hr)
{
    if (!hr || !hr->loaded) return NULL;
    return &hr->sheet;
}

/** Return the last parse/file error string (or empty string). */
const char *egui_css_hotreload_last_error(const EguiCssHotReload *hr)
{
    if (!hr) return "";
    return hr->last_error;
}

/** Return the bitmask corresponding to @p class_name in the active stylesheet (0 if missing). */
uint32_t egui_css_hotreload_class_mask(const EguiCssHotReload *hr, const char *class_name)
{
    if (!hr || !class_name) return 0u;
    for (uint32_t i = 0u; i < hr->active_class_count; i++) {
        if (strcmp(hr->active_classes[i].name, class_name) == 0) {
            return (1u << i);
        }
    }
    return 0u;
}
