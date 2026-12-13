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

#ifndef EGUI_DESKTOP
#define EGUI_DESKTOP 0 /* 1 = PC desktop profile (32-bit color, 32 classes, scroll/input) */
#endif

#ifndef EGUI_COLOR_DEPTH
#if EGUI_DESKTOP
#define EGUI_COLOR_DEPTH 32
#else
#define EGUI_COLOR_DEPTH 16
#endif
#endif

#ifndef EGUI_CLASS_BITS
#if EGUI_DESKTOP
#define EGUI_CLASS_BITS 32
#else
#define EGUI_CLASS_BITS 16
#endif
#endif

#ifndef EGUI_MAX_NODES
#if EGUI_DESKTOP
#define EGUI_MAX_NODES 1024 /* larger node pool for desktop layouts */
#else
#define EGUI_MAX_NODES 128 /* size of the static node pool */
#endif
#endif

#ifndef EGUI_TILE_H
#if EGUI_DESKTOP
#define EGUI_TILE_H 64
#else
#define EGUI_TILE_H 24 /* tile (double-buffer) height in pixels */
#endif
#endif

#ifndef EGUI_MAX_INPUTS
#if EGUI_DESKTOP
#define EGUI_MAX_INPUTS 64
#else
#define EGUI_MAX_INPUTS 8
#endif
#endif

#ifndef EGUI_MAX_RANGES
#if EGUI_DESKTOP
#define EGUI_MAX_RANGES 128
#else
#define EGUI_MAX_RANGES 16
#endif
#endif

#ifndef EGUI_MAX_SELECTS
#if EGUI_DESKTOP
#define EGUI_MAX_SELECTS 32
#else
#define EGUI_MAX_SELECTS 8
#endif
#endif

#ifndef EGUI_MAX_IMAGES
#if EGUI_DESKTOP
#define EGUI_MAX_IMAGES 128
#else
#define EGUI_MAX_IMAGES 16
#endif
#endif

#ifndef EGUI_MAX_TOOLTIPS
#if EGUI_DESKTOP
#define EGUI_MAX_TOOLTIPS 64
#else
#define EGUI_MAX_TOOLTIPS 8
#endif
#endif

#ifndef EGUI_TOOLTIP_DELAY_MS
#define EGUI_TOOLTIP_DELAY_MS 400u
#endif

#ifndef EGUI_MAX_TABS
#if EGUI_DESKTOP
#define EGUI_MAX_TABS 32
#else
#define EGUI_MAX_TABS 8
#endif
#endif

#ifndef EGUI_MAX_CANVASES
#if EGUI_DESKTOP
#define EGUI_MAX_CANVASES 32
#else
#define EGUI_MAX_CANVASES 8
#endif
#endif

#ifndef EGUI_MAX_LISTS
#if EGUI_DESKTOP
#define EGUI_MAX_LISTS 16
#else
#define EGUI_MAX_LISTS 4
#endif
#endif

#ifndef EGUI_MAX_MENUBARS
#if EGUI_DESKTOP
#define EGUI_MAX_MENUBARS 8
#else
#define EGUI_MAX_MENUBARS 2
#endif
#endif

#ifndef EGUI_MAX_SPLITTERS
#if EGUI_DESKTOP
#define EGUI_MAX_SPLITTERS 16
#else
#define EGUI_MAX_SPLITTERS 4
#endif
#endif

#ifndef EGUI_MAX_ACCORDIONS
#if EGUI_DESKTOP
#define EGUI_MAX_ACCORDIONS 16
#else
#define EGUI_MAX_ACCORDIONS 4
#endif
#endif
#define EGUI_ACCORDION_MAX_SECTIONS 16
#define EGUI_ACCORDION_MULTI        0x01u

#ifndef EGUI_MAX_TREES
#if EGUI_DESKTOP
#define EGUI_MAX_TREES 16
#else
#define EGUI_MAX_TREES 4
#endif
#endif
#define EGUI_TREE_HAS_CHILDREN 0x01u
#define EGUI_TREE_EXPANDED     0x02u
#define EGUI_TREE_DISABLED     0x04u

#ifndef EGUI_MAX_TEXTAREAS
#if EGUI_DESKTOP
#define EGUI_MAX_TEXTAREAS 16
#else
#define EGUI_MAX_TEXTAREAS 4
#endif
#endif
#define EGUI_TEXTAREA_READONLY 0x01u
#define EGUI_TEXTAREA_NOWRAP   0x02u

#ifndef EGUI_MAX_KEYBOARDS
#if EGUI_DESKTOP
#define EGUI_MAX_KEYBOARDS 4
#else
#define EGUI_MAX_KEYBOARDS 2
#endif
#endif
#define EGUI_KB_AUTO_LOWER 0x01u

#ifndef EGUI_MAX_ROLLERS
#if EGUI_DESKTOP
#define EGUI_MAX_ROLLERS 16
#else
#define EGUI_MAX_ROLLERS 4
#endif
#endif
#define EGUI_ROLLER_INFINITE 0x01u

#ifndef EGUI_MAX_PAGEVIEWS
#if EGUI_DESKTOP
#define EGUI_MAX_PAGEVIEWS 8
#else
#define EGUI_MAX_PAGEVIEWS 4
#endif
#endif
#define EGUI_PAGEVIEW_INDICATORS 0x01u
#define EGUI_PAGEVIEW_LOOP       0x02u
#define EGUI_PAGEVIEW_NO_SWIPE   0x04u

#ifndef EGUI_MAX_ARCS
#if EGUI_DESKTOP
#define EGUI_MAX_ARCS 16
#else
#define EGUI_MAX_ARCS 6
#endif
#endif
#define EGUI_ARC_READONLY   0x01u
#define EGUI_ARC_SHOW_VALUE 0x02u

#ifndef EGUI_MAX_LEDS
#if EGUI_DESKTOP
#define EGUI_MAX_LEDS 32
#else
#define EGUI_MAX_LEDS 12
#endif
#endif

#ifndef EGUI_MAX_CHARTS
#if EGUI_DESKTOP
#define EGUI_MAX_CHARTS 8
#else
#define EGUI_MAX_CHARTS 4
#endif
#endif
#define EGUI_CHART_MAX_SERIES  4
#define EGUI_CHART_SHOW_GRID   0x01u
#define EGUI_CHART_SHOW_POINTS 0x02u
#define EGUI_CHART_SHOW_AXES   0x04u
#define EGUI_CHART_AUTO_RANGE  0x08u

#ifndef EGUI_MAX_GAUGES
#if EGUI_DESKTOP
#define EGUI_MAX_GAUGES 12
#else
#define EGUI_MAX_GAUGES 4
#endif
#endif
#define EGUI_GAUGE_MAX_ZONES   3
#define EGUI_GAUGE_SHOW_VALUE  0x01u
#define EGUI_GAUGE_SHOW_TICKS  0x02u

#ifndef EGUI_MAX_COMBOBOXES
#if EGUI_DESKTOP
#define EGUI_MAX_COMBOBOXES 16
#else
#define EGUI_MAX_COMBOBOXES 4
#endif
#endif
#ifndef EGUI_COMBO_MAX_VISIBLE
#if EGUI_DESKTOP
#define EGUI_COMBO_MAX_VISIBLE 6
#else
#define EGUI_COMBO_MAX_VISIBLE 4
#endif
#endif
#define EGUI_COMBO_STRICT       0x01u
#define EGUI_COMBO_READONLY     0x02u
#define EGUI_COMBO_OPEN_ON_TYPE 0x04u

#ifndef EGUI_MAX_DATEPICKERS
#if EGUI_DESKTOP
#define EGUI_MAX_DATEPICKERS 8
#else
#define EGUI_MAX_DATEPICKERS 3
#endif
#endif

#ifndef EGUI_MAX_COLORPICKERS
#if EGUI_DESKTOP
#define EGUI_MAX_COLORPICKERS 8
#else
#define EGUI_MAX_COLORPICKERS 3
#endif
#endif
#define EGUI_COLORPICKER_SHOW_SWATCHES 0x01u
#define EGUI_COLORPICKER_SHOW_PREVIEW  0x02u

#ifndef EGUI_MAX_SEGMENTEDS
#if EGUI_DESKTOP
#define EGUI_MAX_SEGMENTEDS 16
#else
#define EGUI_MAX_SEGMENTEDS 6
#endif
#endif

#ifndef EGUI_MAX_CHIPS
#if EGUI_DESKTOP
#define EGUI_MAX_CHIPS 32
#else
#define EGUI_MAX_CHIPS 12
#endif
#endif
#define EGUI_CHIP_CHECKABLE 0x01u
#define EGUI_CHIP_CLOSABLE  0x02u

#ifndef EGUI_MAX_BREADCRUMBS
#if EGUI_DESKTOP
#define EGUI_MAX_BREADCRUMBS 8
#else
#define EGUI_MAX_BREADCRUMBS 4
#endif
#endif

#ifndef EGUI_MAX_PAGINATIONS
#if EGUI_DESKTOP
#define EGUI_MAX_PAGINATIONS 8
#else
#define EGUI_MAX_PAGINATIONS 4
#endif
#endif

#ifndef EGUI_MAX_GRIDVIEWS
#if EGUI_DESKTOP
#define EGUI_MAX_GRIDVIEWS 8
#else
#define EGUI_MAX_GRIDVIEWS 3
#endif
#endif

#ifndef EGUI_MAX_RICHTEXTS
#if EGUI_DESKTOP
#define EGUI_MAX_RICHTEXTS 16
#else
#define EGUI_MAX_RICHTEXTS 6
#endif
#endif
#define EGUI_RICH_BOLD      0x01u
#define EGUI_RICH_UNDERLINE 0x02u
#define EGUI_RICH_LINK      0x04u
#define EGUI_RICH_HAS_COLOR 0x08u
#define EGUI_RICH_NEWLINE   0x10u

#define EGUI_MSGBOX_OK     0x01u
#define EGUI_MSGBOX_CANCEL 0x02u
#define EGUI_MSGBOX_YES    0x04u
#define EGUI_MSGBOX_NO     0x08u

#define EGUI_MENU_MAX_DEPTH 3

#ifndef EGUI_MAX_ANIMS
#if EGUI_DESKTOP
#define EGUI_MAX_ANIMS 32
#else
#define EGUI_MAX_ANIMS 8
#endif
#endif

#ifndef EGUI_LIST_MAX_MULTI
#if EGUI_DESKTOP
#define EGUI_LIST_MAX_MULTI 64
#else
#define EGUI_LIST_MAX_MULTI 16
#endif
#endif

#define EGUI_LIST_MAX_COLS 8

#define EGUI_NULL_IDX 0xFFFFu

typedef uint16_t GuiIdx; /* pool index, never a pointer */
#if EGUI_COLOR_DEPTH == 32
typedef uint32_t GuiColor; /* ARGB8888 (0xAARRGGBB) */
#define EGUI_COLOR_BLACK 0xFF000000u
#define EGUI_COLOR_WHITE 0xFFFFFFFFu
#else
typedef uint16_t GuiColor; /* RGB565 by default */
#define EGUI_COLOR_BLACK 0x0000u
#define EGUI_COLOR_WHITE 0xFFFFu
#endif

#if EGUI_CLASS_BITS == 32
typedef uint32_t GuiClassMask;
#else
typedef uint16_t GuiClassMask;
#endif

/* ------------------------------------------------------------------- tags */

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
    TAG_RICHTEXT = 41
};
enum {
    ST_PRESSED = 1 << 0,
    ST_FOCUSED = 1 << 1,
    ST_CHECKED = 1 << 2,
    ST_DISABLED = 1 << 3,
    ST_HOVERED = 1 << 4
};
enum { DIRTY_LAYOUT = 1 << 0, DIRTY_PAINT = 1 << 1 };

/* value units; UNIT_RAW holds a value the AOT compiler already resolved */
enum { UNIT_PX = 0, UNIT_PCT = 1, UNIT_AUTO = 2, UNIT_RAW = 3 };

enum { FLEX_ROW = 0, FLEX_COL = 1 };
enum { FLEX_NOWRAP = 0, FLEX_WRAP = 1 };
enum { ALIGN_START = 0, ALIGN_CENTER = 1, ALIGN_END = 2, ALIGN_BETWEEN = 3, ALIGN_STRETCH = 4 };
enum { POS_STATIC = 0, POS_ABSOLUTE = 1 };
enum { TEXT_ALIGN_AUTO = 0, TEXT_ALIGN_LEFT = 1, TEXT_ALIGN_CENTER = 2, TEXT_ALIGN_RIGHT = 3 };
enum { OVERFLOW_VISIBLE = 0, OVERFLOW_HIDDEN = 1, OVERFLOW_SCROLL = 2, OVERFLOW_AUTO = 3 };
enum { WHITE_SPACE_NOWRAP = 0, WHITE_SPACE_NORMAL = 1 };

typedef enum {
    EGUI_CURSOR_DEFAULT = 0,
    EGUI_CURSOR_POINTER = 1,
    EGUI_CURSOR_TEXT = 2,
    EGUI_CURSOR_RESIZE_H = 3,
    EGUI_CURSOR_RESIZE_V = 4,
    EGUI_CURSOR_GRAB = 5,
    EGUI_CURSOR_NOT_ALLOWED = 6
} GuiCursor;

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
    EGUI_KEY_ESCAPE = 15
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
    PROP_OVERFLOW,
    PROP_FONT_SIZE,
    PROP_CURSOR,
    PROP_WHITE_SPACE,
    PROP_FLEX_WRAP,
    PROP_ID_COUNT
} CssPropId;

/* -------------------------------------------------- AOT style table (flash) */

typedef struct {
    uint16_t escape;         /* (specificity << 8) | source order: pre-scan key */
    uint8_t tag;             /* 0 == TAG_ANY */
    uint8_t state_mask;      /* 0 == state-agnostic rule */
    GuiClassMask class_mask; /* node must carry all of these classes */
    uint16_t prop_offset;
    uint8_t prop_count;
} CssRule; /* 10 bytes on MCU, 12 bytes on desktop, const */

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
    uint8_t pad, margin, gap, radius, border_w;
    uint8_t justify, align, flex_grow, font_size;
    uint8_t w_unit : 2;
    uint8_t h_unit : 2;
    uint8_t flex_dir : 1;
    uint8_t display : 1;
    uint8_t position : 1;
    uint8_t has_bg : 1;
    uint8_t text_align : 2;
    uint8_t overflow : 2;
    uint8_t cursor : 3;
    uint8_t white_space : 1;
    uint8_t flex_wrap : 1;
} CssComputed; /* lives on the caller's stack only (<= 32 bytes on MCU) */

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

#define EGUI_INPUT_PASSWORD 0x01u
#define EGUI_INPUT_READONLY 0x02u

typedef bool (*GuiInputFilterFn)(uint32_t codepoint, void *user);

typedef struct {
    GuiIdx node;
    char *buf;
    uint16_t cap;
    uint16_t len;
    uint16_t caret;
    uint16_t sel_anchor;
    int16_t scroll_x;
    uint8_t flags;
    const char *placeholder;
    GuiInputFilterFn filter;
    void (*on_change)(GuiIdx node, const char *text, void *user);
    void (*on_submit)(GuiIdx node, const char *text, void *user);
} GuiInputSlot;

typedef struct {
    GuiIdx node;
    int16_t min_val;
    int16_t max_val;
    int16_t value;
    int16_t step;
    int16_t high_value;
    uint8_t dual;
    uint8_t active_thumb;
    void (*on_change)(GuiIdx node, int16_t value, void *user);
    void (*on_range_change)(GuiIdx node, int16_t low, int16_t high, void *user);
} GuiRangeSlot;

typedef struct {
    GuiIdx node;
    const char *const *options;
    uint16_t count;
    uint16_t selected;
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiSelectSlot;

typedef enum {
    EGUI_IMG_RGB565 = 0,
    EGUI_IMG_ARGB8888 = 1,
    EGUI_IMG_A8 = 2
} GuiImgFormat;

typedef struct {
    uint16_t w;
    uint16_t h;
    uint8_t format;
    uint8_t reserved;
    const void *pixels;
} GuiImage;

typedef struct {
    GuiIdx node;
    const GuiImage *img;
} GuiImageSlot;

typedef struct {
    GuiIdx node;
    const char *text;
} GuiTooltipSlot;

typedef enum {
    EGUI_TOAST_INFO = 0,
    EGUI_TOAST_SUCCESS = 1,
    EGUI_TOAST_WARN = 2,
    EGUI_TOAST_ERROR = 3
} GuiToastKind;

typedef struct {
    GuiIdx node;
    GuiIdx prev_focus;
    bool dismiss_backdrop;
    void (*on_close)(GuiIdx modal_node, void *user);
} GuiModalState;

typedef enum {
    EGUI_POPOVER_AUTO = 0,
    EGUI_POPOVER_BOTTOM = 1,
    EGUI_POPOVER_TOP = 2,
    EGUI_POPOVER_LEFT = 3,
    EGUI_POPOVER_RIGHT = 4
} GuiPopoverPlacement;

typedef enum {
    EGUI_DRAWER_LEFT = 0,
    EGUI_DRAWER_RIGHT = 1,
    EGUI_DRAWER_TOP = 2,
    EGUI_DRAWER_BOTTOM = 3
} GuiDrawerEdge;

typedef struct {
    GuiIdx node;
    GuiIdx anchor;
    GuiIdx prev_focus;
    uint8_t placement;
    uint8_t resolved_side;
    bool show_arrow;
    void (*on_close)(GuiIdx popover_node, void *user);
} GuiPopoverState;

typedef struct {
    GuiIdx node;
    GuiIdx prev_focus;
    uint8_t edge;
    bool dismiss_backdrop;
    bool closing;
    int16_t size_px;
    int16_t anim_offset;
    void (*on_close)(GuiIdx drawer_node, void *user);
} GuiDrawerState;

#define EGUI_MENU_DISABLED  0x01u
#define EGUI_MENU_SEPARATOR 0x02u
#define EGUI_MENU_CHECKED   0x04u

typedef struct GuiMenuItem {
    const char *label;
    uint8_t flags;
    const char *shortcut;
    const struct GuiMenuItem *submenu;
    uint16_t submenu_count;
} GuiMenuItem;

typedef struct {
    const GuiMenuItem *items;
    uint16_t count;
    int16_t x, y;
    int16_t hover_item;
    uint16_t parent_item;
} GuiMenuLevel;

typedef struct {
    const char *label;
    const GuiMenuItem *items;
    uint16_t count;
} GuiMenubarMenu;

typedef void (*GuiMenubarSelectFn)(GuiIdx node, uint16_t menu_idx,
                                   const uint16_t *path, uint8_t depth, void *user);

typedef struct {
    GuiIdx node;
    const GuiMenubarMenu *menus;
    uint16_t count;
    int16_t hover_idx;
    int16_t open_idx;
    GuiMenubarSelectFn on_select;
} GuiMenubarSlot;

typedef struct {
    const GuiMenuItem *items;
    uint16_t count;
    int16_t x, y;
    int16_t hover_item;
    bool open;
    void (*on_select)(uint16_t index, void *user);
    uint8_t depth;
    GuiMenuLevel sub[EGUI_MENU_MAX_DEPTH - 1];
    GuiIdx owner_menubar;
    int16_t owner_bar_idx;
    void (*on_select_path)(const uint16_t *path, uint8_t depth, void *user);
} GuiMenuState;

typedef struct {
    char text[96];
    uint8_t kind;
    uint32_t remaining_ms;
    bool visible;
} GuiToastState;

#define EGUI_TABS_CLOSABLE   0x01u
#define EGUI_TABS_VERTICAL   0x02u
#define EGUI_TABS_SCROLLABLE 0x04u

typedef struct {
    GuiIdx node;
    const char *const *labels;
    uint16_t count;
    uint16_t active;
    int16_t hover_tab;
    int16_t hover_close;
    uint8_t flags;
    int16_t scroll_offset;
    const GuiIdx *panels;
    uint16_t panel_count;
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
    void (*on_close)(GuiIdx node, uint16_t index, void *user);
} GuiTabsSlot;

struct GuiCtx;

typedef enum {
    EGUI_EASE_LINEAR = 0,
    EGUI_EASE_OUT_QUAD = 1,
    EGUI_EASE_IN_OUT_QUAD = 2
} GuiEase;

typedef void (*GuiAnimStepFn)(struct GuiCtx *ctx, GuiIdx node, int32_t value, void *user);
typedef void (*GuiAnimDoneFn)(struct GuiCtx *ctx, GuiIdx node, void *user);

typedef struct {
    GuiIdx node;
    uint8_t ease;
    uint8_t active;
    uint16_t tag;
    int32_t start_val;
    int32_t end_val;
    uint32_t elapsed_ms;
    uint32_t duration_ms;
    GuiAnimStepFn on_step;
    GuiAnimDoneFn on_done;
} GuiAnimSlot;

typedef void (*GuiCanvasDrawFn)(const struct GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                                void *user);

typedef struct {
    GuiIdx node;
    GuiCanvasDrawFn on_draw;
} GuiCanvasSlot;

typedef enum {
    EGUI_SORT_NONE = 0,
    EGUI_SORT_ASC = 1,
    EGUI_SORT_DESC = 2
} GuiSortDir;

typedef void (*GuiListCellFn)(GuiIdx node, uint32_t row, uint8_t col,
                              char *buf, uint16_t cap, void *user);

typedef bool (*GuiListDrawCellFn)(const struct GuiCtx *ctx, GuiIdx node, uint32_t row,
                                  uint8_t col, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip, GuiRect cell_rect,
                                  bool selected, void *user);

typedef struct {
    GuiIdx node;
    uint32_t row_count;
    uint8_t col_count;
    int8_t sort_col;
    uint8_t sort_dir;
    bool resizable;
    bool multi_select;
    uint16_t multi_count;
    uint32_t multi_rows[EGUI_LIST_MAX_MULTI];
    int16_t row_height;
    int16_t header_height;
    const char *const *headers;
    uint16_t col_widths[EGUI_LIST_MAX_COLS];
    int32_t scroll_y;
    int32_t selected_row;
    int32_t hover_row;
    GuiListCellFn get_cell;
    GuiListDrawCellFn draw_cell;
    void (*on_select)(GuiIdx node, uint32_t row, void *user);
    void (*on_activate)(GuiIdx node, uint32_t row, void *user);
    void (*on_header_click)(GuiIdx node, uint8_t col, void *user);
} GuiListSlot;

#define EGUI_SPLIT_HORIZONTAL 0u
#define EGUI_SPLIT_VERTICAL   1u

typedef struct {
    GuiIdx node;
    uint8_t orientation;
    int16_t ratio;         /* 0..1000 permille (default 500) */
    int16_t default_ratio; /* default 500 */
    int16_t sash_size;     /* px thickness (default 6) */
    int16_t min_a;         /* default 24 */
    int16_t min_b;         /* default 24 */
    void (*on_change)(GuiIdx node, int16_t ratio, void *user);
} GuiSplitterSlot;

typedef struct {
    GuiIdx node;
    const char *const *titles;
    const GuiIdx *panels;
    uint16_t count;
    uint16_t open_mask;
    uint8_t flags;
    int16_t header_height;
    int16_t active_idx;
    int16_t hover_idx;
    int16_t header_off_y[EGUI_ACCORDION_MAX_SECTIONS];
    void (*on_toggle)(GuiIdx node, uint16_t index, bool expanded, void *user);
} GuiAccordionSlot;

typedef struct {
    const char *label;
    uint8_t depth;
    uint8_t flags;
} GuiTreeItem;

typedef struct {
    GuiIdx node;
    GuiTreeItem *items;
    uint16_t count;
    int16_t row_height;
    int16_t indent_px;
    int32_t scroll_y;
    int32_t selected_item;
    int32_t hover_item;
    void (*on_select)(GuiIdx node, uint16_t item_index, void *user);
    void (*on_toggle)(GuiIdx node, uint16_t item_index, bool expanded, void *user);
    void (*on_activate)(GuiIdx node, uint16_t item_index, void *user);
} GuiTreeSlot;

typedef struct {
    GuiIdx node;
    char *buf;
    uint16_t cap;
    uint16_t len;
    uint16_t caret;
    uint16_t sel_anchor;
    int32_t scroll_y;
    int16_t preferred_x;
    uint8_t flags;
    const char *placeholder;
    void (*on_change)(GuiIdx node, const char *text, void *user);
} GuiTextAreaSlot;

typedef enum {
    EGUI_KB_LOWER = 0,
    EGUI_KB_UPPER = 1,
    EGUI_KB_SYMBOLS = 2,
    EGUI_KB_NUMPAD = 3
} GuiKeyboardMode;

typedef struct {
    GuiIdx node;
    GuiIdx target;
    uint8_t mode;
    uint8_t flags;
    int8_t pressed_row;
    int8_t pressed_col;
    int8_t hover_row;
    int8_t hover_col;
    void (*on_key)(GuiIdx node, const char *label, void *user);
    void (*on_submit)(GuiIdx node, GuiIdx target, void *user);
} GuiKeyboardSlot;

typedef struct {
    GuiIdx node;
    const char *const *options;
    uint16_t count;
    uint16_t selected;
    uint8_t visible_rows;
    uint8_t flags;
    int32_t drag_offset;
    int16_t drag_start_y;
    int32_t drag_start_off;
    bool dragging;
    bool drag_moved;
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiRollerSlot;

typedef struct {
    GuiIdx node;
    uint16_t page;
    uint8_t flags;
    int16_t drag_offset;
    int16_t drag_start_x;
    int16_t drag_start_y;
    bool dragging;
    bool swipe_locked;
    void (*on_change)(GuiIdx node, uint16_t page, void *user);
} GuiPageViewSlot;

typedef struct {
    GuiIdx node;
    int16_t min_val;
    int16_t max_val;
    int16_t value;
    int16_t step;
    int16_t start_deg;
    int16_t sweep_deg;
    uint8_t thickness;
    uint8_t flags;
    void (*on_change)(GuiIdx node, int16_t value, void *user);
} GuiArcSlot;

typedef struct {
    GuiIdx node;
    GuiColor color;
    uint8_t brightness;
    bool on;
    uint16_t blink_ms;
} GuiLedSlot;

typedef enum {
    EGUI_CHART_LINE = 0,
    EGUI_CHART_BAR = 1,
    EGUI_CHART_AREA = 2,
    EGUI_CHART_SCATTER = 3
} GuiChartType;

typedef struct {
    const int16_t *values;
    uint16_t count;
    GuiColor color;
    uint8_t active;
} GuiChartSeries;

typedef struct {
    GuiIdx node;
    uint8_t type;
    uint8_t flags;
    uint8_t grid_h;
    uint8_t grid_v;
    int16_t min_y;
    int16_t max_y;
    int32_t selected_idx;
    int32_t hover_idx;
    GuiChartSeries series[EGUI_CHART_MAX_SERIES];
    void (*on_select)(GuiIdx node, uint16_t point_idx, void *user);
} GuiChartSlot;

typedef struct {
    int16_t from_val;
    int16_t to_val;
    GuiColor color;
    uint8_t active;
} GuiGaugeZone;

typedef struct {
    GuiIdx node;
    int16_t min_val;
    int16_t max_val;
    int16_t value;
    int16_t start_deg;
    int16_t sweep_deg;
    uint8_t major_ticks;
    uint8_t minor_ticks;
    uint8_t arc_width;
    uint8_t flags;
    const char *unit;
    GuiColor needle_color;
    GuiGaugeZone zones[EGUI_GAUGE_MAX_ZONES];
} GuiGaugeSlot;

typedef struct {
    GuiIdx node;
    char *buf;
    uint16_t cap;
    uint16_t len;
    uint16_t caret;
    int16_t scroll_x;
    const char *placeholder;
    const char *const *items;
    uint16_t item_count;
    int32_t selected;
    int32_t last_valid;
    int16_t hover_vis;
    uint16_t scroll_item;
    uint8_t flags;
    void (*on_select)(GuiIdx node, uint16_t item_idx, const char *text, void *user);
    void (*on_change)(GuiIdx node, const char *text, void *user);
} GuiComboboxSlot;

typedef struct {
    GuiIdx node;
    int16_t year;
    uint8_t month;
    uint8_t day;
    int16_t view_year;
    uint8_t view_month;
    int16_t min_year;
    uint8_t min_month;
    uint8_t min_day;
    int16_t max_year;
    uint8_t max_month;
    uint8_t max_day;
    int8_t hover_part;
    void (*on_change)(GuiIdx node, int16_t year, uint8_t month, uint8_t day, void *user);
} GuiDatePickerSlot;

typedef struct {
    GuiIdx node;
    uint16_t hue;
    uint8_t sat;
    uint8_t val;
    uint8_t flags;
    uint8_t drag_part;
    const GuiColor *swatches;
    uint8_t swatch_count;
    void (*on_change)(GuiIdx node, GuiColor color, void *user);
} GuiColorPickerSlot;

typedef struct {
    GuiIdx node;
    const char *const *options;
    uint16_t count;
    uint16_t selected;
    int16_t hover_idx;
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiSegmentedSlot;

typedef struct {
    GuiIdx node;
    uint8_t flags;
    uint8_t hover_close;
    void (*on_close)(GuiIdx node, void *user);
} GuiChipSlot;

typedef struct {
    GuiIdx node;
    const char *const *items;
    uint16_t count;
    int16_t hover_idx;
    const char *separator;
    void (*on_select)(GuiIdx node, uint16_t index, void *user);
} GuiBreadcrumbSlot;

typedef struct {
    GuiIdx node;
    uint16_t total_pages;
    uint16_t current_page;
    int8_t hover_slot;
    void (*on_change)(GuiIdx node, uint16_t page, void *user);
} GuiPaginationSlot;

typedef void (*GuiGridLabelFn)(uint32_t item_idx, char *buf, uint16_t cap, void *user);
typedef bool (*GuiGridDrawCellFn)(const struct GuiCtx *ctx, GuiIdx node, uint32_t item_idx,
                                  GuiRect cell_rect, const GuiRect *tile, const GuiRect *clip,
                                  GuiColor *buf, int16_t stride, bool selected, bool hovered,
                                  void *user);

typedef struct {
    GuiIdx node;
    uint32_t item_count;
    uint16_t cols;
    int16_t cell_w;
    int16_t cell_h;
    int16_t gap;
    int32_t scroll_y;
    int32_t selected_idx;
    int32_t hover_idx;
    GuiGridLabelFn get_label;
    GuiGridDrawCellFn draw_cell;
    void (*on_select)(GuiIdx node, uint32_t item_idx, void *user);
    void (*on_activate)(GuiIdx node, uint32_t item_idx, void *user);
} GuiGridViewSlot;

typedef struct {
    const char *text;
    GuiColor color;
    uint8_t flags;
    uint16_t link_id;
} GuiRichSpan;

typedef struct {
    GuiIdx node;
    const GuiRichSpan *spans;
    uint16_t count;
    int32_t hover_link_id;
    void (*on_link)(GuiIdx node, uint16_t link_id, void *user);
} GuiRichTextSlot;

typedef struct {
    bool open;
    const char *title;
    const char *message;
    uint8_t buttons;
    uint8_t btn_count;
    uint8_t btn_ids[4];
    uint8_t focus_btn;
    int8_t hover_btn;
    int8_t press_btn;
    void (*on_result)(uint8_t button, void *user);
} GuiMsgBoxState;

typedef enum {
    EGUI_FILE_OPEN = 0,
    EGUI_FILE_SAVE = 1,
    EGUI_FILE_DIR = 2
} GuiFileDialogMode;

typedef struct {
    GuiFileDialogMode mode;
    const char *title;
    const char *default_path;
    const char *filter;
} GuiFileDialogOpts;

typedef bool (*GuiFileDialogFn)(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap,
                                void *user);

/* `reserved` bit 0: this node's w/h were set directly (not by the stylesheet),
 * so layout keeps the caller's size instead of re-resolving it from `auto`. */
#define EGUI_SIZE_PINNED 0x01u
#define EGUI_NODE_FREE   0x02u
#define EGUI_NODE_HIDDEN 0x04u

typedef struct {
    uint8_t tag, state, dirty, reserved;
    GuiClassMask class_mask;
    GuiIdx parent, first_child, next_sibling;
    int16_t x, y, w, h;
#if EGUI_DESKTOP
    int16_t scroll_x, scroll_y;
    int16_t content_w, content_h;
    GuiIdx input_slot;
#endif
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

typedef struct GuiCtx {
    GuiNode nodes[EGUI_MAX_NODES];
    uint16_t node_count;
    GuiIdx root;
    GuiIdx free_head;
    GuiIdx pressed_node;
    GuiIdx touch_node;
    GuiIdx focused_node;
    GuiIdx hovered_node;
    const GuiStylesheet *sheet;
    const GuiFont *font;
#if EGUI_DESKTOP
    const GuiFontBackend *font_backend;
    char ime_comp[128];
#endif
    GuiInputSlot inputs[EGUI_MAX_INPUTS];
    GuiRangeSlot ranges[EGUI_MAX_RANGES];
    GuiSelectSlot selects[EGUI_MAX_SELECTS];
    GuiImageSlot images[EGUI_MAX_IMAGES];
    GuiTooltipSlot tooltips[EGUI_MAX_TOOLTIPS];
    GuiTabsSlot tabs[EGUI_MAX_TABS];
    GuiCanvasSlot canvases[EGUI_MAX_CANVASES];
    GuiListSlot lists[EGUI_MAX_LISTS];
    GuiMenubarSlot menubars[EGUI_MAX_MENUBARS];
    GuiSplitterSlot splitters[EGUI_MAX_SPLITTERS];
    GuiAccordionSlot accordions[EGUI_MAX_ACCORDIONS];
    GuiTreeSlot trees[EGUI_MAX_TREES];
    GuiTextAreaSlot textareas[EGUI_MAX_TEXTAREAS];
    GuiKeyboardSlot keyboards[EGUI_MAX_KEYBOARDS];
    GuiRollerSlot rollers[EGUI_MAX_ROLLERS];
    GuiPageViewSlot pageviews[EGUI_MAX_PAGEVIEWS];
    GuiArcSlot arcs[EGUI_MAX_ARCS];
    GuiLedSlot leds[EGUI_MAX_LEDS];
    GuiChartSlot charts[EGUI_MAX_CHARTS];
    GuiGaugeSlot gauges[EGUI_MAX_GAUGES];
    GuiComboboxSlot comboboxes[EGUI_MAX_COMBOBOXES];
    GuiDatePickerSlot datepickers[EGUI_MAX_DATEPICKERS];
    GuiColorPickerSlot colorpickers[EGUI_MAX_COLORPICKERS];
    GuiSegmentedSlot segmenteds[EGUI_MAX_SEGMENTEDS];
    GuiChipSlot chips[EGUI_MAX_CHIPS];
    GuiBreadcrumbSlot breadcrumbs[EGUI_MAX_BREADCRUMBS];
    GuiPaginationSlot paginations[EGUI_MAX_PAGINATIONS];
    GuiGridViewSlot gridviews[EGUI_MAX_GRIDVIEWS];
    GuiRichTextSlot richtexts[EGUI_MAX_RICHTEXTS];
    GuiMsgBoxState msgbox;
    GuiFileDialogFn file_dialog_fn;
    void *file_dialog_user;
    GuiAnimSlot anims[EGUI_MAX_ANIMS];
    GuiIdx open_select;
    int16_t select_hover_item;
    GuiIdx open_combo;
    int8_t spin_hover_part;
    int8_t spin_press_part;
    GuiIdx sb_drag_node;
    GuiIdx sb_hover_node;
    int16_t sb_drag_offset;
    uint8_t sb_drag_axis;  /* 0 = vertical, 1 = horizontal */
    uint8_t sb_hover_axis; /* 0 = vertical, 1 = horizontal */
    GuiIdx list_resize_node;
    int8_t list_resize_col;
    int8_t list_hover_div;
    int16_t list_resize_start_x;
    uint16_t list_resize_start_w;
    GuiIdx split_drag_node;
    GuiIdx split_hover_node;
    int16_t split_drag_offset;
    GuiIdx pv_drag_node;
    GuiModalState modal;
    GuiPopoverState popover;
    GuiDrawerState drawer;
    GuiMenuState menu;
    void (*on_context_menu)(GuiIdx hit_node, int16_t x, int16_t y, void *user);
    GuiIdx tooltip_node;
    uint16_t tooltip_hover_ms;
    int16_t pointer_x, pointer_y;
    GuiToastState toast;
    uint32_t anim_ms;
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
void egui_resize(GuiCtx *ctx, int16_t w, int16_t h);
void egui_set_theme(GuiCtx *ctx, const GuiStylesheet *sheet);
void egui_set_font(GuiCtx *ctx, const GuiFont *font);
#if EGUI_DESKTOP
void egui_set_font_backend(GuiCtx *ctx, const GuiFontBackend *backend);
#endif
void egui_set_user_data(GuiCtx *ctx, void *user);
GuiIdx egui_add_node(GuiCtx *ctx, GuiIdx parent, uint8_t tag, GuiClassMask class_mask);
void egui_remove_node(GuiCtx *ctx, GuiIdx idx);
void egui_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
void egui_set_on_click(GuiCtx *ctx, GuiIdx idx, void (*on_click)(GuiIdx node, void *user));
void egui_set_size(GuiCtx *ctx, GuiIdx idx, int16_t w, int16_t h);
void egui_add_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls);
void egui_remove_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls);
void egui_toggle_class(GuiCtx *ctx, GuiIdx idx, GuiClassMask cls);
void egui_set_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit, bool on);
void egui_toggle_state(GuiCtx *ctx, GuiIdx idx, uint8_t state_bit);
void egui_set_visible(GuiCtx *ctx, GuiIdx idx, bool visible);
bool egui_is_visible(const GuiCtx *ctx, GuiIdx idx);
void egui_invalidate(GuiCtx *ctx, GuiRect r);
void egui_invalidate_node(GuiCtx *ctx, GuiIdx idx);
bool egui_request_relayout(GuiCtx *ctx);

/* style + layout */
void egui_resolve_style(const GuiCtx *ctx, const GuiNode *n, CssComputed *out);
void egui_layout(GuiCtx *ctx);
void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx);

/* input */
void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
void egui_input_pointer_move(GuiCtx *ctx, int16_t x, int16_t y);
void egui_input_pointer_leave(GuiCtx *ctx);
GuiCursor egui_get_cursor(const GuiCtx *ctx);
void egui_input_focus_next(GuiCtx *ctx);
void egui_input_focus_prev(GuiCtx *ctx);
void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed);
GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from);
GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from);
GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y);

bool egui_input_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap, const char *placeholder);
void egui_input_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, const char *text, void *user),
                              void (*on_submit)(GuiIdx node, const char *text, void *user));
void egui_input_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_input_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_input_set_filter(GuiCtx *ctx, GuiIdx idx, GuiInputFilterFn filter);
void egui_input_text(GuiCtx *ctx, const char *utf8);
bool egui_input_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end);

#if EGUI_DESKTOP
void egui_input_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dx, int16_t dy);
void egui_input_set_composition(GuiCtx *ctx, const char *utf8);
bool egui_input_get_ime_rect(const GuiCtx *ctx, GuiRect *out);
#endif

/* range widgets (TAG_PROGRESS, TAG_SLIDER) */
bool egui_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                    int16_t value, int16_t step);
void egui_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
int16_t egui_get_value(const GuiCtx *ctx, GuiIdx idx);
void egui_set_on_value_change(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, int16_t value, void *user));

/* dual-thumb range slider helpers (TAG_SLIDER) */
bool egui_slider_set_dual(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high);
bool egui_slider_is_dual(const GuiCtx *ctx, GuiIdx idx);
void egui_slider_set_values(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high);
bool egui_slider_get_values(const GuiCtx *ctx, GuiIdx idx, int16_t *out_low, int16_t *out_high);
void egui_slider_set_on_range_change(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_change)(GuiIdx node, int16_t low, int16_t high,
                                                       void *user));

/* select dropdown widget (TAG_SELECT) */
bool egui_select_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                             uint16_t count, uint16_t selected);
uint16_t egui_select_get_index(const GuiCtx *ctx, GuiIdx idx);
void egui_select_set_index(GuiCtx *ctx, GuiIdx idx, uint16_t index);
void egui_select_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user));
bool egui_has_open_popup(const GuiCtx *ctx);
bool egui_select_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect, int16_t *out_item_h);

/* image widget (TAG_IMAGE) & bitmap blitter */
bool egui_image_set(GuiCtx *ctx, GuiIdx idx, const GuiImage *img);
const GuiImage *egui_image_get(const GuiCtx *ctx, GuiIdx idx);
void egui_draw_image(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     int16_t dst_x, int16_t dst_y, const GuiImage *img, GuiColor tint);

/* unified overlay layer: modal, popover, drawer, tooltip, toast & timer tick */
void egui_modal_open(GuiCtx *ctx, GuiIdx modal_node, bool dismiss_backdrop,
                     void (*on_close)(GuiIdx modal_node, void *user));
void egui_modal_close(GuiCtx *ctx);
bool egui_modal_is_open(const GuiCtx *ctx);

void egui_popover_open(GuiCtx *ctx, GuiIdx popover_node, GuiIdx anchor_node,
                       GuiPopoverPlacement placement,
                       void (*on_close)(GuiIdx popover_node, void *user));
void egui_popover_close(GuiCtx *ctx);
bool egui_popover_is_open(const GuiCtx *ctx);
void egui_popover_set_arrow(GuiCtx *ctx, bool show_arrow);
bool egui_popover_rect(const GuiCtx *ctx, GuiRect *out_rect);

void egui_drawer_open(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                      bool dismiss_backdrop, void (*on_close)(GuiIdx drawer_node, void *user));
void egui_drawer_open_animated(GuiCtx *ctx, GuiIdx drawer_node, GuiDrawerEdge edge, int16_t size_px,
                               bool dismiss_backdrop, uint16_t duration_ms,
                               void (*on_close)(GuiIdx drawer_node, void *user));
void egui_drawer_close(GuiCtx *ctx);
void egui_drawer_close_animated(GuiCtx *ctx, uint16_t duration_ms);
bool egui_drawer_is_open(const GuiCtx *ctx);
bool egui_drawer_rect(const GuiCtx *ctx, GuiRect *out_rect);
int16_t egui_drawer_get_offset(const GuiCtx *ctx);

void egui_menu_open(GuiCtx *ctx, int16_t x, int16_t y, const GuiMenuItem *items, uint16_t count,
                    void (*on_select)(uint16_t index, void *user));
void egui_menu_close(GuiCtx *ctx);
bool egui_menu_is_open(const GuiCtx *ctx);
bool egui_menu_rect(const GuiCtx *ctx, GuiRect *out_rect);
bool egui_menu_level_rect(const GuiCtx *ctx, uint8_t level, GuiRect *out_rect);
uint8_t egui_menu_depth(const GuiCtx *ctx);
void egui_menu_set_on_select_path(GuiCtx *ctx,
                                  void (*cb)(const uint16_t *path, uint8_t depth, void *user));
bool egui_menubar_set_menus(GuiCtx *ctx, GuiIdx idx, const GuiMenubarMenu *menus,
                            uint16_t count, GuiMenubarSelectFn on_select);
bool egui_menubar_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t menu_idx,
                            GuiRect *out_rect);
void egui_set_on_context_menu(GuiCtx *ctx,
                              void (*cb)(GuiIdx hit_node, int16_t x, int16_t y, void *user));
void egui_input_context_menu(GuiCtx *ctx, int16_t x, int16_t y);

bool egui_set_tooltip(GuiCtx *ctx, GuiIdx idx, const char *text);
const char *egui_get_tooltip(const GuiCtx *ctx, GuiIdx idx);
bool egui_tooltip_rect(const GuiCtx *ctx, GuiRect *out_rect);

void egui_toast_show(GuiCtx *ctx, const char *msg, GuiToastKind kind, uint32_t duration_ms);
void egui_toast_hide(GuiCtx *ctx);
bool egui_toast_is_visible(const GuiCtx *ctx);
bool egui_toast_rect(const GuiCtx *ctx, GuiRect *out_rect);

bool egui_tick(GuiCtx *ctx, uint32_t dt_ms);

/* pure-integer easing animations (driven by egui_tick) */
int32_t egui_ease_eval(GuiEase ease, int32_t start_val, int32_t end_val,
                       uint32_t elapsed_ms, uint32_t duration_ms);
bool egui_anim_start(GuiCtx *ctx, GuiIdx node, uint16_t tag,
                     int32_t start_val, int32_t end_val, uint32_t duration_ms,
                     GuiEase ease, GuiAnimStepFn on_step, GuiAnimDoneFn on_done);
void egui_anim_stop(GuiCtx *ctx, GuiIdx node, uint16_t tag);
void egui_anim_stop_node(GuiCtx *ctx, GuiIdx node);
bool egui_anim_is_running(const GuiCtx *ctx, GuiIdx node, uint16_t tag);

/* tabs widget (TAG_TABS) */
bool egui_tabs_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *labels,
                         uint16_t count, uint16_t active);
void egui_tabs_set_panels(GuiCtx *ctx, GuiIdx idx, const GuiIdx *panels, uint16_t count);
uint16_t egui_tabs_get_active(const GuiCtx *ctx, GuiIdx idx);
void egui_tabs_set_active(GuiCtx *ctx, GuiIdx idx, uint16_t index);
void egui_tabs_set_on_change(GuiCtx *ctx, GuiIdx idx,
                             void (*on_change)(GuiIdx node, uint16_t index, void *user));
void egui_tabs_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_tabs_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_tabs_set_on_close(GuiCtx *ctx, GuiIdx idx,
                            void (*on_close)(GuiIdx node, uint16_t index, void *user));
void egui_tabs_set_scroll(GuiCtx *ctx, GuiIdx idx, int16_t offset);
int16_t egui_tabs_get_scroll(const GuiCtx *ctx, GuiIdx idx);
bool egui_tabs_scroll_info(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_vp,
                           GuiRect *out_prev, GuiRect *out_next, int16_t *out_max_scroll);
bool egui_tabs_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t tab_index,
                         GuiRect *out_tab, GuiRect *out_close);

/* custom canvas widget (TAG_CANVAS) & 2D integer vector primitives */
bool egui_canvas_set_draw(GuiCtx *ctx, GuiIdx idx, GuiCanvasDrawFn on_draw);
void egui_draw_rect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    GuiRect r, GuiColor color);
void egui_draw_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     GuiRect r, uint8_t radius, GuiColor color);
void egui_draw_rrect_border(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            GuiRect r, uint8_t radius, uint8_t border_w, GuiColor color);
void egui_draw_line(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t thickness,
                    GuiColor color);
void egui_draw_circle(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t radius, GuiColor color, bool filled);
void egui_draw_arc(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                   int16_t cx, int16_t cy, int16_t radius, uint8_t thickness,
                   int16_t start_deg, int16_t sweep_deg, GuiColor color);

/* virtualized list / multi-column table widget (TAG_LIST) */
bool egui_list_configure(GuiCtx *ctx, GuiIdx idx, uint32_t row_count, int16_t row_height,
                         GuiListCellFn get_cell);
bool egui_list_set_columns(GuiCtx *ctx, GuiIdx idx, uint8_t col_count,
                           const char *const *headers, const uint16_t *col_widths,
                           int16_t header_height);
void egui_list_set_row_count(GuiCtx *ctx, GuiIdx idx, uint32_t row_count);
void egui_list_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t row);
int32_t egui_list_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_list_scroll_to_row(GuiCtx *ctx, GuiIdx idx, uint32_t row);
void egui_list_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
int32_t egui_list_get_scroll(const GuiCtx *ctx, GuiIdx idx);
void egui_list_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                             void (*on_select)(GuiIdx node, uint32_t row, void *user),
                             void (*on_activate)(GuiIdx node, uint32_t row, void *user));
void egui_list_set_sort(GuiCtx *ctx, GuiIdx idx, int8_t col, GuiSortDir dir);
int8_t egui_list_get_sort_col(const GuiCtx *ctx, GuiIdx idx);
GuiSortDir egui_list_get_sort_dir(const GuiCtx *ctx, GuiIdx idx);
void egui_list_set_on_header_click(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_header_click)(GuiIdx node, uint8_t col, void *user));
void egui_list_set_resizable(GuiCtx *ctx, GuiIdx idx, bool resizable);
void egui_list_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiListDrawCellFn draw_cell);
void egui_list_set_multi_select(GuiCtx *ctx, GuiIdx idx, bool enabled);
bool egui_list_is_row_selected(const GuiCtx *ctx, GuiIdx idx, uint32_t row);
void egui_list_toggle_row_selected(GuiCtx *ctx, GuiIdx idx, uint32_t row);
void egui_list_clear_selection(GuiCtx *ctx, GuiIdx idx);
uint16_t egui_list_get_selected_count(const GuiCtx *ctx, GuiIdx idx);
uint8_t egui_list_col_rects(const GuiCtx *ctx, GuiIdx idx,
                            int16_t out_x[EGUI_LIST_MAX_COLS],
                            int16_t out_w[EGUI_LIST_MAX_COLS]);
bool egui_list_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                        int32_t *out_max_scroll);
bool egui_scrollbar_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track,
                          GuiRect *out_thumb, int32_t *out_max_scroll);
bool egui_scrollbar_h_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_track,
                            GuiRect *out_thumb, int32_t *out_max_scroll);

/* splitter container (TAG_SPLITTER) */
bool egui_splitter_configure(GuiCtx *ctx, GuiIdx idx, uint8_t orientation, int16_t ratio);
void egui_splitter_set_ratio(GuiCtx *ctx, GuiIdx idx, int16_t ratio);
int16_t egui_splitter_get_ratio(const GuiCtx *ctx, GuiIdx idx);
void egui_splitter_set_min_sizes(GuiCtx *ctx, GuiIdx idx, int16_t min_a, int16_t min_b);
void egui_splitter_set_sash_size(GuiCtx *ctx, GuiIdx idx, int16_t sash_size);
void egui_splitter_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, int16_t ratio, void *user));
void egui_splitter_reset(GuiCtx *ctx, GuiIdx idx);
bool egui_splitter_sash_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sash);

/* accordion container (TAG_ACCORDION) */
bool egui_accordion_set_sections(GuiCtx *ctx, GuiIdx idx, const char *const *titles,
                                 const GuiIdx *panels, uint16_t count);
void egui_accordion_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_accordion_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_accordion_set_expanded(GuiCtx *ctx, GuiIdx idx, uint16_t index, bool expanded);
bool egui_accordion_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t index);
void egui_accordion_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t index);
void egui_accordion_set_header_height(GuiCtx *ctx, GuiIdx idx, int16_t height);
void egui_accordion_set_on_toggle(GuiCtx *ctx, GuiIdx idx,
                                  void (*on_toggle)(GuiIdx node, uint16_t index,
                                                    bool expanded, void *user));
bool egui_accordion_header_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t index,
                                GuiRect *out_rect);

/* virtualized tree view widget (TAG_TREE) */
bool egui_tree_set_items(GuiCtx *ctx, GuiIdx idx, GuiTreeItem *items, uint16_t count);
void egui_tree_set_row_height(GuiCtx *ctx, GuiIdx idx, int16_t row_height);
void egui_tree_set_indent(GuiCtx *ctx, GuiIdx idx, int16_t indent_px);
void egui_tree_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_index);
int32_t egui_tree_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_tree_set_expanded(GuiCtx *ctx, GuiIdx idx, uint16_t item_index, bool expanded);
bool egui_tree_is_expanded(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
void egui_tree_toggle(GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
void egui_tree_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
int32_t egui_tree_get_scroll(const GuiCtx *ctx, GuiIdx idx);
void egui_tree_scroll_to_item(GuiCtx *ctx, GuiIdx idx, uint16_t item_index);
uint16_t egui_tree_visible_count(const GuiCtx *ctx, GuiIdx idx);
void egui_tree_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                             void (*on_select)(GuiIdx node, uint16_t item_index, void *user),
                             void (*on_toggle)(GuiIdx node, uint16_t item_index,
                                               bool expanded, void *user),
                             void (*on_activate)(GuiIdx node, uint16_t item_index, void *user));
bool egui_tree_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                        int32_t *out_max_scroll);
bool egui_tree_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_index,
                         GuiRect *out_row, GuiRect *out_chevron);

/* multi-line scrollable textarea widget (TAG_TEXTAREA) */
bool egui_textarea_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap,
                        const char *placeholder);
void egui_textarea_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
const char *egui_textarea_get_text(const GuiCtx *ctx, GuiIdx idx);
void egui_textarea_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_textarea_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_textarea_set_caret(GuiCtx *ctx, GuiIdx idx, uint16_t byte_pos);
uint16_t egui_textarea_get_caret(const GuiCtx *ctx, GuiIdx idx);
bool egui_textarea_get_selection(const GuiCtx *ctx, GuiIdx idx, uint16_t *start, uint16_t *end);
void egui_textarea_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
int32_t egui_textarea_get_scroll(const GuiCtx *ctx, GuiIdx idx);
void egui_textarea_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, const char *text, void *user));
bool egui_textarea_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                            int32_t *out_max_scroll);

/* on-screen virtual keyboard widget (TAG_KEYBOARD) */
bool egui_keyboard_configure(GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode, GuiIdx target);
void egui_keyboard_set_mode(GuiCtx *ctx, GuiIdx idx, GuiKeyboardMode mode);
GuiKeyboardMode egui_keyboard_get_mode(const GuiCtx *ctx, GuiIdx idx);
void egui_keyboard_set_target(GuiCtx *ctx, GuiIdx idx, GuiIdx target);
GuiIdx egui_keyboard_get_target(const GuiCtx *ctx, GuiIdx idx);
void egui_keyboard_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_keyboard_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_keyboard_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_key)(GuiIdx node, const char *label, void *user),
                                 void (*on_submit)(GuiIdx node, GuiIdx target, void *user));
uint8_t egui_keyboard_row_count(GuiKeyboardMode mode);
uint8_t egui_keyboard_col_count(GuiKeyboardMode mode, uint8_t row);
const char *egui_keyboard_key_label(GuiKeyboardMode mode, uint8_t row, uint8_t col);
bool egui_keyboard_key_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t row, uint8_t col,
                            GuiRect *out_rect);

/* touch-friendly roller picker wheel widget (TAG_ROLLER) */
bool egui_roller_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                             uint16_t count, uint16_t selected);
void egui_roller_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index);
uint16_t egui_roller_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_roller_set_visible_rows(GuiCtx *ctx, GuiIdx idx, uint8_t rows);
void egui_roller_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_roller_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_roller_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user));
bool egui_roller_row_rect(const GuiCtx *ctx, GuiIdx idx, int8_t rel_row, GuiRect *out_rect);

/* swipeable multi-page carousel container (TAG_PAGEVIEW) */
bool egui_pageview_configure(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
void egui_pageview_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page);
void egui_pageview_scroll_to(GuiCtx *ctx, GuiIdx idx, uint16_t page, uint32_t duration_ms);
uint16_t egui_pageview_get_page(const GuiCtx *ctx, GuiIdx idx);
uint16_t egui_pageview_get_count(const GuiCtx *ctx, GuiIdx idx);
void egui_pageview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_pageview_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_pageview_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, uint16_t page, void *user));
bool egui_pageview_dot_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t page, GuiRect *out_rect);

/* circular arc dial/knob widget (TAG_ARC) */
bool egui_arc_configure(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                        int16_t value, int16_t step);
void egui_arc_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
int16_t egui_arc_get_value(const GuiCtx *ctx, GuiIdx idx);
void egui_arc_set_angles(GuiCtx *ctx, GuiIdx idx, int16_t start_deg, int16_t sweep_deg);
void egui_arc_set_thickness(GuiCtx *ctx, GuiIdx idx, uint8_t thickness);
void egui_arc_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_arc_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_arc_set_on_change(GuiCtx *ctx, GuiIdx idx,
                            void (*on_change)(GuiIdx node, int16_t value, void *user));
bool egui_arc_geometry(const GuiCtx *ctx, GuiIdx idx, int16_t *out_cx, int16_t *out_cy,
                       int16_t *out_radius, int16_t *out_thumb_x, int16_t *out_thumb_y);

/* status indicator LED widget (TAG_LED) */
bool egui_led_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, bool on, uint8_t brightness);
void egui_led_set_on(GuiCtx *ctx, GuiIdx idx, bool on);
bool egui_led_is_on(const GuiCtx *ctx, GuiIdx idx);
void egui_led_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
GuiColor egui_led_get_color(const GuiCtx *ctx, GuiIdx idx);
void egui_led_set_brightness(GuiCtx *ctx, GuiIdx idx, uint8_t brightness);
uint8_t egui_led_get_brightness(const GuiCtx *ctx, GuiIdx idx);
void egui_led_set_blink(GuiCtx *ctx, GuiIdx idx, uint16_t period_ms);

/* multi-series integer chart widget (TAG_CHART) */
bool egui_chart_configure(GuiCtx *ctx, GuiIdx idx, GuiChartType type,
                          int16_t min_y, int16_t max_y, uint8_t flags);
bool egui_chart_set_series(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                           const int16_t *values, uint16_t count, GuiColor color);
void egui_chart_clear_series(GuiCtx *ctx, GuiIdx idx, uint8_t series_idx);
void egui_chart_set_type(GuiCtx *ctx, GuiIdx idx, GuiChartType type);
GuiChartType egui_chart_get_type(const GuiCtx *ctx, GuiIdx idx);
void egui_chart_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_y, int16_t max_y);
void egui_chart_set_grid(GuiCtx *ctx, GuiIdx idx, uint8_t grid_h, uint8_t grid_v);
void egui_chart_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_chart_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_chart_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t point_idx);
int32_t egui_chart_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_chart_set_on_select(GuiCtx *ctx, GuiIdx idx,
                              void (*on_select)(GuiIdx node, uint16_t point_idx, void *user));
bool egui_chart_plot_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_plot,
                          int16_t *out_eff_min, int16_t *out_eff_max);
bool egui_chart_point_pos(const GuiCtx *ctx, GuiIdx idx, uint8_t series_idx,
                          uint16_t point_idx, int16_t *out_x, int16_t *out_y);

/* instrument dial / gauge widget (TAG_GAUGE) */
bool egui_gauge_configure(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                          int16_t value);
void egui_gauge_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
int16_t egui_gauge_get_value(const GuiCtx *ctx, GuiIdx idx);
bool egui_gauge_animate_to(GuiCtx *ctx, GuiIdx idx, int16_t target_value,
                           uint32_t duration_ms, GuiEase ease);
void egui_gauge_set_angles(GuiCtx *ctx, GuiIdx idx, int16_t start_deg, int16_t sweep_deg);
void egui_gauge_set_ticks(GuiCtx *ctx, GuiIdx idx, uint8_t major_ticks, uint8_t minor_ticks);
bool egui_gauge_set_zone(GuiCtx *ctx, GuiIdx idx, uint8_t zone_idx,
                         int16_t from_val, int16_t to_val, GuiColor color);
void egui_gauge_clear_zones(GuiCtx *ctx, GuiIdx idx);
void egui_gauge_set_unit(GuiCtx *ctx, GuiIdx idx, const char *unit);
void egui_gauge_set_needle_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
void egui_gauge_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_gauge_get_flags(const GuiCtx *ctx, GuiIdx idx);
bool egui_gauge_geometry(const GuiCtx *ctx, GuiIdx idx, int16_t *out_cx, int16_t *out_cy,
                         int16_t *out_radius, int16_t *out_tip_x, int16_t *out_tip_y);

/* editable filterable combobox dropdown widget (TAG_COMBOBOX) */
bool egui_combobox_bind(GuiCtx *ctx, GuiIdx idx, char *buf, uint16_t cap,
                        const char *placeholder);
bool egui_combobox_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *items, uint16_t count);
void egui_combobox_set_text(GuiCtx *ctx, GuiIdx idx, const char *text);
const char *egui_combobox_get_text(const GuiCtx *ctx, GuiIdx idx);
void egui_combobox_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx);
int32_t egui_combobox_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_combobox_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_combobox_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_combobox_open(GuiCtx *ctx, GuiIdx idx);
void egui_combobox_close(GuiCtx *ctx);
bool egui_combobox_is_open(const GuiCtx *ctx, GuiIdx idx);
uint16_t egui_combobox_filtered_count(const GuiCtx *ctx, GuiIdx idx);
int32_t egui_combobox_filtered_item(const GuiCtx *ctx, GuiIdx idx, uint16_t visible_idx);
bool egui_combobox_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect,
                              int16_t *out_item_h, uint16_t *out_visible_count);
void egui_combobox_set_callbacks(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_select)(GuiIdx node, uint16_t item_idx,
                                                   const char *text, void *user),
                                 void (*on_change)(GuiIdx node, const char *text, void *user));

/* calendar datepicker widget (TAG_DATEPICKER) */
bool egui_datepicker_configure(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month, uint8_t day);
void egui_datepicker_set_date(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month, uint8_t day);
bool egui_datepicker_get_date(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year,
                              uint8_t *out_month, uint8_t *out_day);
void egui_datepicker_set_view(GuiCtx *ctx, GuiIdx idx, int16_t year, uint8_t month);
bool egui_datepicker_get_view(const GuiCtx *ctx, GuiIdx idx, int16_t *out_year,
                              uint8_t *out_month);
void egui_datepicker_set_bounds(GuiCtx *ctx, GuiIdx idx, int16_t min_year, uint8_t min_month,
                                uint8_t min_day, int16_t max_year, uint8_t max_month,
                                uint8_t max_day);
void egui_datepicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_change)(GuiIdx node, int16_t year,
                                                     uint8_t month, uint8_t day, void *user));
bool egui_datepicker_nav_rect(const GuiCtx *ctx, GuiIdx idx, bool next, GuiRect *out_rect);
bool egui_datepicker_day_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t day, GuiRect *out_rect);

/* integer HSV/RGB/swatch colorpicker widget (TAG_COLORPICKER) */
bool egui_colorpicker_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, uint8_t flags);
void egui_colorpicker_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
GuiColor egui_colorpicker_get_color(const GuiCtx *ctx, GuiIdx idx);
void egui_colorpicker_set_hsv(GuiCtx *ctx, GuiIdx idx, uint16_t hue, uint8_t sat, uint8_t val);
bool egui_colorpicker_get_hsv(const GuiCtx *ctx, GuiIdx idx, uint16_t *out_hue,
                              uint8_t *out_sat, uint8_t *out_val);
void egui_colorpicker_set_swatches(GuiCtx *ctx, GuiIdx idx, const GuiColor *swatches,
                                   uint8_t count);
void egui_colorpicker_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_colorpicker_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_colorpicker_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                    void (*on_change)(GuiIdx node, GuiColor color, void *user));
bool egui_colorpicker_rects(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sv,
                            GuiRect *out_hue, GuiRect *out_preview);
bool egui_colorpicker_swatch_rect(const GuiCtx *ctx, GuiIdx idx, uint8_t swatch_idx,
                                  GuiRect *out_rect);

/* segmented control (TAG_SEGMENTED), chip (TAG_CHIP), breadcrumb (TAG_BREADCRUMB), pagination (TAG_PAGINATION) */
bool egui_segmented_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                                uint16_t count, uint16_t selected);
void egui_segmented_set_selected(GuiCtx *ctx, GuiIdx idx, uint16_t index);
uint16_t egui_segmented_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_segmented_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                  void (*on_change)(GuiIdx node, uint16_t index, void *user));
bool egui_segmented_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_idx, GuiRect *out_rect);

void egui_chip_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
void egui_chip_set_checked(GuiCtx *ctx, GuiIdx idx, bool checked);
bool egui_chip_is_checked(const GuiCtx *ctx, GuiIdx idx);
void egui_chip_set_on_close(GuiCtx *ctx, GuiIdx idx, void (*on_close)(GuiIdx node, void *user));
bool egui_chip_close_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect);

bool egui_breadcrumb_set_items(GuiCtx *ctx, GuiIdx idx, const char *const *items, uint16_t count);
void egui_breadcrumb_set_separator(GuiCtx *ctx, GuiIdx idx, const char *separator);
void egui_breadcrumb_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_select)(GuiIdx node, uint16_t index, void *user));
bool egui_breadcrumb_item_rect(const GuiCtx *ctx, GuiIdx idx, uint16_t item_idx, GuiRect *out_rect);

bool egui_pagination_set_total(GuiCtx *ctx, GuiIdx idx, uint16_t total_pages, uint16_t current_page);
void egui_pagination_set_page(GuiCtx *ctx, GuiIdx idx, uint16_t page);
uint16_t egui_pagination_get_page(const GuiCtx *ctx, GuiIdx idx);
void egui_pagination_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_change)(GuiIdx node, uint16_t page, void *user));
bool egui_pagination_btn_rect(const GuiCtx *ctx, GuiIdx idx, int32_t btn_id, GuiRect *out_rect);

/* virtualized 2D tile gridview widget (TAG_GRIDVIEW) */
bool egui_gridview_set_model(GuiCtx *ctx, GuiIdx idx, uint32_t item_count, GuiGridLabelFn get_label);
void egui_gridview_set_cell_size(GuiCtx *ctx, GuiIdx idx, int16_t cell_w, int16_t cell_h,
                                 int16_t gap);
void egui_gridview_set_cols(GuiCtx *ctx, GuiIdx idx, uint16_t cols);
void egui_gridview_set_draw_cell(GuiCtx *ctx, GuiIdx idx, GuiGridDrawCellFn draw_cell);
void egui_gridview_set_on_select(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_select)(GuiIdx node, uint32_t item_idx, void *user));
void egui_gridview_set_on_activate(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_activate)(GuiIdx node, uint32_t item_idx, void *user));
void egui_gridview_set_selected(GuiCtx *ctx, GuiIdx idx, int32_t item_idx);
int32_t egui_gridview_get_selected(const GuiCtx *ctx, GuiIdx idx);
void egui_gridview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
int32_t egui_gridview_get_scroll(const GuiCtx *ctx, GuiIdx idx);
void egui_gridview_scroll_to(GuiCtx *ctx, GuiIdx idx, uint32_t item_idx);
uint16_t egui_gridview_effective_cols(const GuiCtx *ctx, GuiIdx idx);
bool egui_gridview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body, int32_t *out_max_scroll);
bool egui_gridview_item_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t item_idx, GuiRect *out_rect);

/* inline rich text (TAG_RICHTEXT), MessageBox overlay & platform file-dialog hook */
bool egui_richtext_set_spans(GuiCtx *ctx, GuiIdx idx, const GuiRichSpan *spans, uint16_t count);
void egui_richtext_set_on_link(GuiCtx *ctx, GuiIdx idx,
                               void (*on_link)(GuiIdx node, uint16_t link_id, void *user));
int32_t egui_richtext_hit_link(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);

void egui_msgbox_open(GuiCtx *ctx, const char *title, const char *message,
                      uint8_t buttons_mask, void (*on_result)(uint8_t button, void *user));
void egui_msgbox_close(GuiCtx *ctx);
bool egui_msgbox_is_open(const GuiCtx *ctx);
bool egui_msgbox_rect(const GuiCtx *ctx, GuiRect *out_rect);
bool egui_msgbox_button_rect(const GuiCtx *ctx, uint8_t button, GuiRect *out_rect);

void egui_set_file_dialog_handler(GuiCtx *ctx, GuiFileDialogFn handler, void *user);
bool egui_open_file_dialog(GuiCtx *ctx, const GuiFileDialogOpts *opts,
                           char *out_path, uint16_t out_cap);

/* drawing */
void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2]);
void egui_render_rect(GuiCtx *ctx, GuiRect r, GuiColor *tile_bufs[2]);

/* font */
uint16_t egui_text_width(const GuiFont *f, const char *s);
void egui_measure_text(const GuiCtx *ctx, const char *s, uint8_t font_size, int16_t *w, int16_t *h);
void egui_measure_text_wrapped(const GuiCtx *ctx, const char *s, uint8_t font_size,
                               int16_t max_w, int16_t *w, int16_t *h);
int16_t egui_font_line_height(const GuiCtx *ctx, uint8_t font_size);
/* buf holds the tile whose top-left screen pixel is `tile`->x1/y1; `clip` is a
 * screen-space rect (already inside the tile) that bounds every write. */
void egui_paint_text(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     const GuiNode *n, const CssComputed *st, const GuiFont *f);
void egui_paint_text_ex(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                        const GuiRect *clip, const GuiNode *n, const CssComputed *st);
void egui_paint_str_in_rect(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                            const GuiRect *clip, GuiRect box, const char *text, uint8_t font_size,
                            GuiColor color, uint8_t text_align);
void egui_paint_str_wrapped(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                            const GuiRect *clip, GuiRect box, const char *text, uint8_t font_size,
                            GuiColor color, uint8_t text_align);
void egui_paint_input(const GuiCtx *ctx, GuiColor *buf, int16_t stride, const GuiRect *tile,
                      const GuiRect *clip, const GuiNode *n, const CssComputed *st);
/* intrinsic content size of a node: text box or sum of its children + padding */
void egui_measure(const GuiCtx *ctx, GuiIdx idx, int16_t *w, int16_t *h);

/* HAL helpers shared by real ports and the PC simulator */
void egui_hal_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c);
void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y, GuiColor c);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_H */