/*
 * egui_types.h - core primitive types, enums, stylesheet/layout/render
 * descriptors, node, font, and HAL definitions for eGUI.
 */
#ifndef EGUI_TYPES_H
#define EGUI_TYPES_H

#include "egui/egui_config.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ----------------------------------------------------------------- typedefs */
typedef uint16_t GuiIdx; /* pool index, never a pointer */
#if EGUI_COLOR_DEPTH == 32
typedef uint32_t GuiColor; /* ARGB8888 (0xAARRGGBB) */
#define EGUI_COLA(r, g, b, a) \
    ((GuiColor)((((uint32_t)(a) & 0xFFu) << 24) | \
                (((uint32_t)(r) & 0xFFu) << 16) | \
                (((uint32_t)(g) & 0xFFu) << 8)  | \
                ((uint32_t)(b) & 0xFFu)))
#define EGUI_COL_RGB(r, g, b) EGUI_COLA(r, g, b, 0xFFu)
#else
typedef uint16_t GuiColor; /* RGB565 by default */
#define EGUI_COL_RGB(r, g, b) \
    ((GuiColor)((((uint16_t)(r) & 0xF8u) << 8) | \
                (((uint16_t)(g) & 0xFCu) << 3) | \
                (((uint16_t)(b) & 0xF8u) >> 3)))
#define EGUI_COLA(r, g, b, a) EGUI_COL_RGB(r, g, b)
#endif
#define EGUI__COL_PICK(_1, _2, _3, _4, NAME, ...) NAME
#define EGUI_COL(...) EGUI__COL_PICK(__VA_ARGS__, EGUI_COLA, EGUI_COL_RGB, _)(__VA_ARGS__)
#define EGUI_COLOR_BLACK EGUI_COL(0u, 0u, 0u)
#define EGUI_COLOR_WHITE EGUI_COL(255u, 255u, 255u)

#if EGUI_CLASS_BITS == 32
typedef uint32_t GuiClassMask;
#else
typedef uint16_t GuiClassMask;
#endif

/* ------------------------------------------------------------------- tags */

/* Node tag: the widget type of a GuiNode (one value per element kind). */
enum {
    TAG_ANY = 0,
    TAG_BOX = 1,
    TAG_BTN = 2,
    TAG_LABEL = 3,
    TAG_INPUT = 4,
    TAG_CHECKBOX = 5,
    TAG_SWITCH = 6,
    TAG_RADIO = 7,
    TAG_PROGRESS = 8,
    TAG_SLIDER = 9,
    TAG_SELECT = 10,
    TAG_DIVIDER = 11,
    TAG_IMAGE = 12,
    TAG_MODAL = 13,
    TAG_TABS = 14,
    TAG_SPINBOX = 15,
    TAG_CANVAS = 16,
    TAG_SPINNER = 17,
    TAG_LIST = 18,
    TAG_MENUBAR = 19,
    TAG_SPLITTER = 20,
    TAG_ACCORDION = 21,
    TAG_TREE = 22,
    TAG_TEXTAREA = 23,
    TAG_KEYBOARD = 24,
    TAG_ROLLER = 25,
    TAG_PAGEVIEW = 26,
    TAG_ARC = 27,
    TAG_LED = 28,
    TAG_CHART = 29,
    TAG_GAUGE = 30,
    TAG_COMBOBOX = 31,
    TAG_DATEPICKER = 32,
    TAG_COLORPICKER = 33,
    TAG_POPOVER = 34,
    TAG_DRAWER = 35,
    TAG_SEGMENTED = 36,
    TAG_CHIP = 37,
    TAG_BREADCRUMB = 38,
    TAG_PAGINATION = 39,
    TAG_GRIDVIEW = 40,
    TAG_RICHTEXT = 41,
    TAG_DOCVIEW = 42,
    TAG_CUSTOM = 43,
    TAG_COUNT
};
/* Node state bits (GuiNode.state). */
enum {
    ST_PRESSED = 1 << 0,
    ST_FOCUSED = 1 << 1,
    ST_CHECKED = 1 << 2,
    ST_DISABLED = 1 << 3,
    ST_HOVERED = 1 << 4
};
/* Node dirty flags: DIRTY_LAYOUT needs re-layout, DIRTY_PAINT only re-paint. */
enum { DIRTY_LAYOUT = 1 << 0, DIRTY_PAINT = 1 << 1 };

/* value units; UNIT_RAW holds a value the AOT compiler already resolved */
enum { UNIT_PX = 0, UNIT_PCT = 1, UNIT_AUTO = 2, UNIT_RAW = 3 };

/* Layout / display constants (anonymous enums, values match the AOT table). */
enum { FLEX_ROW = 0, FLEX_COL = 1 };
enum { FLEX_NOWRAP = 0, FLEX_WRAP = 1 };
enum { ALIGN_START = 0, ALIGN_CENTER = 1, ALIGN_END = 2, ALIGN_BETWEEN = 3, ALIGN_STRETCH = 4 };
enum { POS_STATIC = 0, POS_ABSOLUTE = 1 };
enum { TEXT_ALIGN_AUTO = 0, TEXT_ALIGN_LEFT = 1, TEXT_ALIGN_CENTER = 2, TEXT_ALIGN_RIGHT = 3 };
enum { OVERFLOW_VISIBLE = 0, OVERFLOW_HIDDEN = 1, OVERFLOW_SCROLL = 2, OVERFLOW_AUTO = 3 };
enum { WHITE_SPACE_NOWRAP = 0, WHITE_SPACE_NORMAL = 1 };

/* Desktop pointer cursors (reported by egui_get_cursor). */
typedef enum {
    EGUI_CURSOR_DEFAULT = 0,
    EGUI_CURSOR_POINTER = 1,
    EGUI_CURSOR_TEXT = 2,
    EGUI_CURSOR_RESIZE_H = 3,
    EGUI_CURSOR_RESIZE_V = 4,
    EGUI_CURSOR_GRAB = 5,
    EGUI_CURSOR_NOT_ALLOWED = 6
} GuiCursor;

/* Modifier bitmask passed to egui_input_key_mod / queried by egui_input_get_mods. */
#define EGUI_MOD_NONE  0x00u
#define EGUI_MOD_SHIFT 0x01u
#define EGUI_MOD_CTRL  0x02u
#define EGUI_MOD_ALT   0x04u
#define EGUI_MOD_META  0x08u

/* Logical keys forwarded to widgets via egui_input_key (no raw scancodes). */
typedef enum {
    EGUI_KEY_TAB = 0,
    EGUI_KEY_SHIFT_TAB = 1,
    EGUI_KEY_ENTER = 2,
    EGUI_KEY_SPACE = 3,
    EGUI_KEY_BACKSPACE = 4,
    EGUI_KEY_DELETE = 5,
    EGUI_KEY_LEFT = 6,
    EGUI_KEY_RIGHT = 7,
    EGUI_KEY_HOME = 8,
    EGUI_KEY_END = 9,
    EGUI_KEY_SELECT_ALL = 10,
    EGUI_KEY_PAGE_UP = 11,
    EGUI_KEY_PAGE_DOWN = 12,
    EGUI_KEY_UP = 13,
    EGUI_KEY_DOWN = 14,
    EGUI_KEY_ESCAPE = 15,
    EGUI_KEY_UNDO = 16,
    EGUI_KEY_REDO = 17,
    EGUI_KEY_CMD_PALETTE = 18
} GuiKey;

/* Computed style property ids. They index the flattened AOT property table
 * (CssProp array) that tools/css2c.py emits. */
typedef enum {
    PROP_BG_COLOR,
    PROP_TEXT_COLOR,
    PROP_BORDER_COLOR,
    PROP_WIDTH,
    PROP_HEIGHT,
    PROP_PAD,
    PROP_MARGIN,
    PROP_GAP,
    PROP_RADIUS,
    PROP_BORDER_W,
    PROP_FLEX_DIR,
    PROP_JUSTIFY,
    PROP_ALIGN,
    PROP_DISPLAY,
    PROP_POSITION, /* 0 = static (in flow), 1 = absolute (out of flow) */
    PROP_LEFT,     /* px offset from the parent's box, absolute only */
    PROP_TOP,
    PROP_TEXT_ALIGN,
    PROP_FLEX_GROW,
    PROP_OVERFLOW,
    PROP_FONT_SIZE,
    PROP_CURSOR,
    PROP_WHITE_SPACE,
    PROP_FLEX_WRAP,
    PROP_MAX_WIDTH,
    PROP_MIN_WIDTH,
    PROP_ELEVATION,
    PROP_OPACITY,
    PROP_FONT_WEIGHT,
    PROP_PAD_X,
    PROP_PAD_Y,
    PROP_MARGIN_X,
    PROP_MARGIN_Y,
    PROP_TRANSITION,
    PROP_ID_COUNT
} CssPropId;

/* Bitmask of CSS transition target property families (CssComputed.transition_mask). */
enum {
    EGUI_TRANS_BG = 1u << 0,      /* background-color & border-color */
    EGUI_TRANS_COLOR = 1u << 1,   /* text color */
    EGUI_TRANS_OPACITY = 1u << 2, /* opacity */
    EGUI_TRANS_ALL = 7u
};

/* -------------------------------------------------- AOT style table (flash) */

/* AOT style rule: a pre-scan match key (escape) plus tag/state/class filters;
 * on a match the layout engine applies the `prop_count` properties starting
 * at `prop_offset` in the GuiStylesheet's CssProp array. */
typedef struct {
    uint16_t escape;         /* (specificity << 8) | source order: pre-scan key */
    uint8_t tag;             /* 0 == TAG_ANY */
    uint8_t state_mask;      /* 0 == state-agnostic rule */
    GuiClassMask class_mask; /* node must carry all of these classes */
    uint16_t prop_offset;
    uint8_t prop_count;
} CssRule; /* 10 bytes on MCU, 12 bytes on desktop, const */

/* One computed property value. `id` is a CssPropId and `unit` a UNIT_* value;
 * the union carries the AOT-resolved value (read the member that matches the
 * id: int16_t for lengths, uint16_t for percents, color type for colors). */
typedef struct {
    uint8_t id;
    uint8_t unit;
    union {
        int16_t i16;
        uint16_t u16;
#if EGUI_COLOR_DEPTH == 32
        uint32_t u32;
#endif
    } v;
} CssProp; /* 4 bytes on MCU, 8 bytes on 32-bit color desktop */

/* AOT stylesheet (flash-resident): the pre-scan rule table plus the flat
 * property array that rules point into. Produced by tools/css2c.py. */
typedef struct {
    const CssRule *rules;
    uint16_t rule_count;
    const CssProp *props;
} GuiStylesheet;

/* --------------------------------------------------------------- geometry */

/* Screen-space rectangle with inclusive, screen-pixel coordinates: the
 * top-left pixel (x1,y1) and bottom-right pixel (x2,y2). */
typedef struct {
    int16_t x1, y1, x2, y2;
} GuiRect; /* inclusive coordinates */

/* One node's fully resolved style. Filled on the caller's stack by
 * egui_resolve_style; all values are final (percent resolved to px). */
typedef struct {
    GuiColor bg_color, text_color, border_color;
    int16_t w, h;
    int16_t max_w, min_w;
    int16_t left, top;
    uint8_t pad, pad_x, margin, margin_x;
    uint8_t gap, radius, font_size, opacity_inv; /* opacity_inv: 0=opaque, 255=transparent */
    uint8_t transition_cs;                       /* transition duration in 10ms units */
    uint8_t justify : 3;
    uint8_t align : 3;
    uint8_t elevation : 2;
    uint8_t flex_grow : 4;
    uint8_t border_w : 4;
    uint8_t w_unit : 2;
    uint8_t h_unit : 2;
    uint8_t max_w_unit : 2;
    uint8_t min_w_unit : 2;
    uint8_t flex_dir : 1;
    uint8_t display : 1;
    uint8_t position : 1;
    uint8_t has_bg : 1;
    uint8_t text_align : 2;
    uint8_t overflow : 2;
    uint8_t cursor : 3;
    uint8_t white_space : 1;
    uint8_t flex_wrap : 1;
    uint8_t transition_mask : 3;
} CssComputed; /* lives on the caller's stack only (32 bytes on MCU) */

/* Bitmap glyph metrics inside a GuiFont's glyph bitstream. */
typedef struct {
    uint16_t byte_offset;
    uint16_t byte_count;
    uint8_t w, h;
} GuiGlyph;

/* Bitmap font atlas generated by tools/font2c.py:
 * - Legacy dense ASCII (codepoints == NULL): glyphs cover [first_code, last_code].
 * - Sparse Unicode/CJK subset (codepoints != NULL): sorted UTF-32 codepoints[glyph_count].
 * - bpp == 0 or 1: 1bpp mono, MSB-first, row-padded to whole bytes.
 * - bpp == 4: 4bpp A4 anti-aliased, 2 px/byte (high nibble first), row-padded to bytes. */
typedef struct {
    const uint8_t *glyphs;      /* packed glyph bitmap rows */
    const uint16_t *rows;       /* 16-bit byte offset per glyph (NULL when rows32 != NULL) */
    const uint16_t *adv;        /* pixel advance per glyph */
    const uint8_t first_code, last_code;
    const uint8_t height, max_width;
    uint8_t bpp;                /* 0 or 1 = 1bpp mono; 4 = 4bpp A4 */
    uint8_t reserved;
    uint16_t glyph_count;       /* entries in codepoints[] when codepoints != NULL */
    const uint32_t *codepoints; /* sorted UTF-32 codepoints (NULL = dense ASCII) */
    const uint32_t *rows32;     /* 32-bit byte offsets when >64KB (else NULL) */
} GuiFont;

/* High bits of font_size select the monospace (0x80) and bold (0x40) faces
 * on desktop vector backends. Pixel sizes occupy bits 0..5 (0..63). */
#define EGUI_FONT_MONO      0x80u
#define EGUI_FONT_BOLD      0x40u
#define EGUI_FONT_SIZE_MASK 0x3Fu

/* Desktop font backend vtable (e.g. the FreeType implementation in egui_ft.h):
 * replaces the static GuiFont atlas with dynamic multi-size text shaping.
 * Every callback takes `user` as its first argument. */
#if EGUI_DESKTOP
typedef struct {
    void *user;
    void (*measure)(void *user, const char *utf8, uint8_t font_size, int16_t *w, int16_t *h);
    int16_t (*line_height)(void *user, uint8_t font_size);
    int16_t (*caret_x)(void *user, const char *utf8, uint16_t byte_pos, uint8_t font_size);
    uint16_t (*hit_byte)(void *user, const char *utf8, int16_t target_x, uint8_t font_size);
    void (*paint)(void *user, GuiColor *buf, int16_t stride, const GuiRect *tile,
                  const GuiRect *clip, int16_t pen_x, int16_t pen_y,
                  const char *utf8, uint8_t font_size, GuiColor color);
} GuiFontBackend;
#endif

/* Pixel formats accepted by GuiImage / egui_draw_image. */
typedef enum {
    EGUI_IMG_RGB565 = 0,
    EGUI_IMG_ARGB8888 = 1,
    EGUI_IMG_A8 = 2
} GuiImgFormat;

/* Bitmap image source. `pixels` points at w*h samples of the given format;
 * format must be a GuiImgFormat value. */
typedef struct {
    uint16_t w;
    uint16_t h;
    uint8_t format;
    uint8_t reserved;
    const void *pixels;
} GuiImage;

#if EGUI_DESKTOP
typedef struct GuiRenderBackend {
    void *user;
    void (*begin_frame)(void *user, int16_t log_w, int16_t log_h, uint16_t scale_q8);
    void (*end_frame)(void *user);
    void (*draw_rrect)(void *user, GuiRect clip, GuiRect box, int16_t radius,
                       GuiColor fill_c, bool draw_fill, int16_t border_w, GuiColor border_c);
    void (*draw_shadow)(void *user, GuiRect clip, GuiRect box, uint8_t radius, uint8_t elevation);
    void (*draw_glyph)(void *user, GuiRect clip, int16_t x, int16_t y, uint16_t w, uint16_t h,
                       const uint8_t *alpha, uint64_t glyph_key, GuiColor color);
    void (*draw_image)(void *user, GuiRect clip, int16_t x, int16_t y,
                       const GuiImage *img, GuiColor tint);
    void (*draw_line)(void *user, GuiRect clip, int16_t x0, int16_t y0,
                      int16_t x1, int16_t y1, int16_t thickness, GuiColor color);
    void (*draw_circle)(void *user, GuiRect clip, int16_t cx, int16_t cy,
                        int16_t radius, GuiColor color, bool filled);
} GuiRenderBackend;
#endif

typedef enum {
    EGUI_ICON_NONE = 0,
    EGUI_ICON_SIDEBAR,
    EGUI_ICON_PLUS,
    EGUI_ICON_SEND,
    EGUI_ICON_STOP,
    EGUI_ICON_COPY,
    EGUI_ICON_CHECK,
    EGUI_ICON_CLOSE,
    EGUI_ICON_PAPERCLIP,
    EGUI_ICON_SUN,
    EGUI_ICON_MOON,
    EGUI_ICON_COMMAND,
    EGUI_ICON_ARROW_DOWN,
    EGUI_ICON_FOLDER,
    EGUI_ICON_FILE,
    EGUI_ICON_SEARCH
} GuiIconId;

/* `reserved` bit flags on GuiNode. */
#define EGUI_SIZE_PINNED 0x01u /* w/h pinned by the caller */
#define EGUI_NODE_FREE   0x02u /* node slot is free (linked on free_head) */
#define EGUI_NODE_HIDDEN 0x04u /* node (and its subtree) is hidden */

/* One entry of the node pool. The tree is stored as sibling/child
 * indices, never as pointers. `state` holds the ST_* bits, `dirty` the
 * DIRTY_* bits, `reserved` the EGUI_NODE_* / EGUI_SIZE_PINNED bits.
 * Layout fills x/y/w/h (screen px); `text` is the node's static string
 * (labels, input text) if the tag renders one. */
typedef struct {
    uint8_t tag, state, dirty, reserved;
    GuiClassMask class_mask;
    GuiIdx parent, first_child, next_sibling;
    int16_t x, y, w, h;
#if EGUI_DESKTOP
    int16_t scroll_x, scroll_y;
    int16_t content_w, content_h;
    GuiIdx input_slot;
    uint8_t icon;
#endif
    const char *text;
    void (*on_click)(GuiIdx node, void *user);
} GuiNode;

/* Hardware abstraction layer: blitting and (optional) HW fill. Passed to
 * egui_init; egui uses it only to ship tiles and to accelerate fills. */
typedef struct {
    int16_t screen_w, screen_h;
    /* send one tile to the panel; may return before the DMA finishes */
    void (*flush_cb)(const GuiRect *area, const GuiColor *pixels);
    /* optional HW 2D fill (DMA2D / PPA); NULL -> software fill */
    void (*fill_rect_cb)(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c);
} GuiHal;

struct GuiCtx;

#ifdef __cplusplus
}
#endif

#endif /* EGUI_TYPES_H */
