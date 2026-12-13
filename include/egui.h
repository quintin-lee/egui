/*
 * egui.h - embedded, CSS-compatible GUI core for Cortex-M4/M7, ESP32(-S3) and
 * RISC-V MCUs. C11, no float, no malloc, styles pre-compiled by tools/css2c.py.
 *
 * See README.md for the architecture.
 */
#ifndef EGUI_H
#define EGUI_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ config */

#ifndef EGUI_MAX_NODES
#define EGUI_MAX_NODES 128 /* size of the static node pool */
#endif

#ifndef EGUI_TILE_H
#define EGUI_TILE_H 24 /* tile (double-buffer) height in pixels */
#endif

#define EGUI_NULL_IDX 0xFFFFu

typedef uint16_t GuiIdx;  /* pool index, never a pointer */
typedef uint16_t GuiColor; /* RGB565 by default */

/* ------------------------------------------------------------------- tags */

enum { TAG_ANY = 0, TAG_BOX = 1, TAG_BTN = 2, TAG_LABEL = 3 };
enum { ST_PRESSED = 1 << 0, ST_FOCUSED = 1 << 1, ST_CHECKED = 1 << 2, ST_DISABLED = 1 << 3 };
enum { DIRTY_LAYOUT = 1 << 0, DIRTY_PAINT = 1 << 1 };

/* value units; UNIT_RAW holds a value the AOT compiler already resolved */
enum { UNIT_PX = 0, UNIT_PCT = 1, UNIT_AUTO = 2, UNIT_RAW = 3 };

enum { FLEX_ROW = 0, FLEX_COL = 1 };
enum { ALIGN_START = 0, ALIGN_CENTER = 1, ALIGN_END = 2, ALIGN_BETWEEN = 3, ALIGN_STRETCH = 4 };
enum { POS_STATIC = 0, POS_ABSOLUTE = 1 };
enum { TEXT_ALIGN_AUTO = 0, TEXT_ALIGN_LEFT = 1, TEXT_ALIGN_CENTER = 2, TEXT_ALIGN_RIGHT = 3 };

typedef enum {
    EGUI_KEY_TAB = 0,
    EGUI_KEY_SHIFT_TAB = 1,
    EGUI_KEY_ENTER = 2,
    EGUI_KEY_SPACE = 3
} GuiKey;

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
    PROP_ID_COUNT
} CssPropId;

/* -------------------------------------------------- AOT style table (flash) */

typedef struct {
    uint16_t escape;     /* (specificity << 8) | source order: pre-scan key */
    uint8_t tag;         /* 0 == TAG_ANY */
    uint8_t state_mask;  /* 0 == state-agnostic rule */
    uint16_t class_mask; /* node must carry all of these classes */
    uint16_t prop_offset;
    uint8_t prop_count;
} CssRule; /* 10 bytes, const, in flash */

typedef struct {
    uint8_t id;
    uint8_t unit;
    union {
        int16_t i16;
        uint16_t u16;
    } v;
} CssProp; /* 4 bytes, const, in flash */

typedef struct {
    const CssRule *rules;
    uint16_t rule_count;
    const CssProp *props;
} GuiStylesheet;

/* --------------------------------------------------------------- geometry */

typedef struct {
    int16_t x1, y1, x2, y2;
} GuiRect; /* inclusive coordinates */

/* -------------------------------------------------------------- structures */

typedef struct {
    GuiColor bg_color, text_color, border_color;
    int16_t w, h;
    int16_t left, top;
    uint8_t w_unit, h_unit;
    uint8_t pad, margin, gap, radius, border_w;
    uint8_t flex_dir, justify, align, display, position;
    uint8_t text_align, flex_grow;
    bool has_bg;
} CssComputed; /* lives on the caller's stack only */

typedef struct {
    uint16_t byte_offset;
    uint16_t byte_count;
    uint8_t w, h;
} GuiGlyph;

typedef struct {
    const uint8_t *glyphs;  /* 1bpp, row-padded to 8 bits */
    const uint16_t *rows;   /* byte offset per codepoint (FIRST..LAST+1) */
    const uint16_t *adv;    /* pixel advance per codepoint */
    const uint8_t first_code, last_code;
    const uint8_t height, max_width;
} GuiFont;

/* `reserved` bit 0: this node's w/h were set directly (not by the stylesheet),
 * so layout keeps the caller's size instead of re-resolving it from `auto`. */
#define EGUI_SIZE_PINNED 0x01u
#define EGUI_NODE_FREE   0x02u

typedef struct {
    uint8_t tag, state, dirty, reserved;
    uint16_t class_mask;
    GuiIdx parent, first_child, next_sibling;
    int16_t x, y, w, h;
    const char *text;
    void (*on_click)(GuiIdx node, void *user);
} GuiNode;

typedef struct {
    int16_t screen_w, screen_h;
    /* send one tile to the panel; may return before the DMA finishes */
    void (*flush_cb)(const GuiRect *area, const GuiColor *pixels);
    /* optional HW 2D fill (DMA2D / PPA); NULL -> software fill */
    void (*fill_rect_cb)(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c);
} GuiHal;

typedef struct {
    GuiNode nodes[EGUI_MAX_NODES];
    uint16_t node_count;
    GuiIdx root;
    GuiIdx free_head;
    GuiIdx pressed_node;
    GuiIdx touch_node;
    GuiIdx focused_node;
    const GuiStylesheet *sheet;
    const GuiFont *font;
    GuiHal hal;
    void *user_data;
    GuiRect dirty_rect;
    bool has_dirty;
    bool relayout;
    bool touch_active;
} GuiCtx;

/* ------------------------------------------------------------------- API */

/* core */
void egui_init(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet);
void egui_clear(GuiCtx *ctx);
void egui_set_theme(GuiCtx *ctx, const GuiStylesheet *sheet);
void egui_set_font(GuiCtx *ctx, const GuiFont *font);
void egui_set_user_data(GuiCtx *ctx, void *user);
GuiIdx egui_add_node(GuiCtx *ctx, GuiIdx parent, uint8_t tag, uint16_t class_mask);
void egui_remove_node(GuiCtx *ctx, GuiIdx idx);
void egui_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
void egui_set_on_click(GuiCtx *ctx, GuiIdx idx, void (*on_click)(GuiIdx node, void *user));
void egui_set_size(GuiCtx *ctx, GuiIdx idx, int16_t w, int16_t h);
void egui_add_class(GuiCtx *ctx, GuiIdx idx, uint16_t cls);
void egui_remove_class(GuiCtx *ctx, GuiIdx idx, uint16_t cls);
void egui_toggle_class(GuiCtx *ctx, GuiIdx idx, uint16_t cls);
void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on);
void egui_toggle_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit);
void egui_invalidate(GuiCtx *ctx, GuiRect r);
void egui_invalidate_node(GuiCtx *ctx, GuiIdx idx);
bool egui_request_relayout(GuiCtx *ctx);

/* style + layout */
void egui_resolve_style(const GuiCtx *ctx, const GuiNode *n, CssComputed *out);
void egui_layout(GuiCtx *ctx);
void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx);

/* input */
void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
void egui_input_focus_next(GuiCtx *ctx);
void egui_input_focus_prev(GuiCtx *ctx);
void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed);
GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from);
GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from);
GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y);

/* drawing */
void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2]);
void egui_render_rect(GuiCtx *ctx, GuiRect r, GuiColor *tile_bufs[2]);

/* font */
uint16_t egui_text_width(const GuiFont *f, const char *s);
/* buf holds the tile whose top-left screen pixel is `tile`->x1/y1; `clip` is a
 * screen-space rect (already inside the tile) that bounds every write. */
void egui_paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st, const GuiFont *f);
/* intrinsic content size of a node: text box or sum of its children + padding */
void egui_measure(const GuiCtx *ctx, GuiIdx idx, int16_t *w, int16_t *h);

/* HAL helpers shared by real ports and the PC simulator */
void egui_hal_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c);
void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y, GuiColor c);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_H */