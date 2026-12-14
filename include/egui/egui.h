/*
 * egui.h - embedded, CSS-compatible GUI core for Cortex-M4/M7, ESP32(-S3) and
 * RISC-V MCUs. C11, no float, no malloc, styles pre-compiled by tools/css2c.py.
 *
 * See README.md for the architecture.
 *
 * This is the single public header of the toolkit.  It is self-contained
 * (only <stdbool.h> and <stdint.h> are pulled in) and exposes every type and
 * function the application layer needs:
 *   - configuration limits (EGUI_MAX_*) and the desktop/MCU profile switch
 *   - node tag, state, property and layout enums
 *   - the AOT style-table types (CssRule / CssProp / GuiStylesheet)
 *   - per-widget "slot" structs that live inside GuiCtx
 *   - the whole public egui_* API (layout, input, overlays, widgets, drawing,
 *     fonts, HAL helpers)
 *
 * Conventions used throughout this header:
 *   - All coordinates are integer screen pixels (int16_t); the layout engine
 *     never uses floats or allocates memory.
 *   - Widgets are identified by a pool index (GuiIdx), never by pointer.
 *   - Callbacks receive `node` = the owning GuiIdx and `user` = ctx->user_data
 *     (see egui_set_user_data).
 *   - Functions that return bool report success/failure of the configuration
 *     call itself (e.g. "a slot was available"), not of the widget behaviour.
 */
#ifndef EGUI_H
#define EGUI_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef EGUI_STATIC_ASSERT
#ifdef __cplusplus
#define EGUI_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#else
#define EGUI_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#endif
#endif

/* ------------------------------------------------------------------ config */

#ifndef EGUI_DESKTOP
#define EGUI_DESKTOP 0 /* 1 = PC desktop profile (32-bit color, 32 classes, scroll/input) */
#endif

/* Profile selector. EGUI_DESKTOP=1 builds for the PC simulator: 32-bit color,
 * 32 style classes, more nodes, mouse wheel, IME and larger pools. The
 * default (0) is the MCU profile: 16-bit RGB565 color, 16 classes and static
 * pools sized for small RAM. Every EGUI_MAX_* below branches on it. */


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

/* Shared layout / row-height defaults (px). */
#ifndef EGUI_LAYOUT_ROW_H
#define EGUI_LAYOUT_ROW_H      (EGUI_DESKTOP ? 26 : 20)
#endif
#ifndef EGUI_LAYOUT_LIST_ROW_H
#define EGUI_LAYOUT_LIST_ROW_H (EGUI_DESKTOP ? 28 : 20)
#endif
#ifndef EGUI_LAYOUT_CTRL_MIN_H
#define EGUI_LAYOUT_CTRL_MIN_H (EGUI_DESKTOP ? 28 : 22)
#endif

/* Pool sizes. Each widget family owns a fixed-capacity array inside GuiCtx;
 * the EGUI_MAX_* limits bound how many of that widget may exist at once. */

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
#define EGUI_ACCORDION_MAX_SECTIONS 16  /* max sections per accordion */
#define EGUI_ACCORDION_MULTI        0x01u /* flags: 0x01 allow multiple sections open */

#ifndef EGUI_MAX_TREES
#if EGUI_DESKTOP
#define EGUI_MAX_TREES 16
#else
#define EGUI_MAX_TREES 4
#endif
#endif
#define EGUI_TREE_HAS_CHILDREN 0x01u /* flags (GuiTreeItem.flags): item has children */
#define EGUI_TREE_EXPANDED     0x02u /* flags: subtree currently expanded */
#define EGUI_TREE_DISABLED     0x04u /* flags: item greyed out, not selectable */

#ifndef EGUI_MAX_TEXTAREAS
#if EGUI_DESKTOP
#define EGUI_MAX_TEXTAREAS 16
#else
#define EGUI_MAX_TEXTAREAS 4
#endif
#endif
#define EGUI_TEXTAREA_READONLY     0x01u /* flags: buffer must not be edited */
#define EGUI_TEXTAREA_NOWRAP       0x02u /* flags: single-line, no wrap (horizontal scroll) */
#define EGUI_TEXTAREA_ENTER_SUBMIT 0x04u /* flags: Enter fires on_submit; Shift+Enter inserts '\n' */
#define EGUI_TEXTAREA_MONO         0x08u /* flags: render text using monospace face */
#define EGUI_TEXTAREA_AUTO_GROW    0x10u /* flags: auto-grow height between min_rows..max_rows */

#ifndef EGUI_TEXTAREA_UNDO_MAX
#if EGUI_DESKTOP
#define EGUI_TEXTAREA_UNDO_MAX 64
#else
#define EGUI_TEXTAREA_UNDO_MAX 8
#endif
#endif

#ifndef EGUI_TEXTAREA_UNDO_BYTES
#if EGUI_DESKTOP
#define EGUI_TEXTAREA_UNDO_BYTES 2048
#else
#define EGUI_TEXTAREA_UNDO_BYTES 256
#endif
#endif

#ifndef EGUI_MAX_KEYBOARDS
#if EGUI_DESKTOP
#define EGUI_MAX_KEYBOARDS 4
#else
#define EGUI_MAX_KEYBOARDS 2
#endif
#endif
#define EGUI_KB_AUTO_LOWER 0x01u /* flags: auto-switch to lower mode after each key */

#ifndef EGUI_MAX_ROLLERS
#if EGUI_DESKTOP
#define EGUI_MAX_ROLLERS 16
#else
#define EGUI_MAX_ROLLERS 4
#endif
#endif
#define EGUI_ROLLER_INFINITE 0x01u /* flags: wrap-around wheel (no first/last stop) */

#ifndef EGUI_MAX_PAGEVIEWS
#if EGUI_DESKTOP
#define EGUI_MAX_PAGEVIEWS 8
#else
#define EGUI_MAX_PAGEVIEWS 4
#endif
#endif
#define EGUI_PAGEVIEW_INDICATORS 0x01u /* flags: show page dots */
#define EGUI_PAGEVIEW_LOOP       0x02u /* flags: looping carousel */
#define EGUI_PAGEVIEW_NO_SWIPE   0x04u /* flags: disable swipe gesture (scroll only) */

#ifndef EGUI_MAX_ARCS
#if EGUI_DESKTOP
#define EGUI_MAX_ARCS 16
#else
#define EGUI_MAX_ARCS 6
#endif
#endif
#define EGUI_ARC_READONLY   0x01u /* flags: value cannot be changed by user */
#define EGUI_ARC_SHOW_VALUE 0x02u /* flags: draw the numeric value under the dial */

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
#define EGUI_CHART_MAX_SERIES  4 /* max data series per chart */
#define EGUI_CHART_SHOW_GRID   0x01u /* flags: draw grid lines */
#define EGUI_CHART_SHOW_POINTS 0x02u /* flags: draw point markers */
#define EGUI_CHART_SHOW_AXES   0x04u /* flags: draw X/Y axes */
#define EGUI_CHART_AUTO_RANGE  0x08u /* flags: ignore min_y/max_y, fit to data */

#ifndef EGUI_MAX_GAUGES
#if EGUI_DESKTOP
#define EGUI_MAX_GAUGES 12
#else
#define EGUI_MAX_GAUGES 4
#endif
#endif
#define EGUI_GAUGE_MAX_ZONES   3 /* max colored zones (segments) per gauge */
#define EGUI_GAUGE_SHOW_VALUE  0x01u /* flags: draw the numeric value at dial center */
#define EGUI_GAUGE_SHOW_TICKS  0x02u /* flags: draw major/minor tick marks */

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
#define EGUI_COMBO_STRICT       0x01u /* flags: text must match an item exactly */
#define EGUI_COMBO_READONLY     0x02u /* flags: dropdown only, text field not editable */
#define EGUI_COMBO_OPEN_ON_TYPE 0x04u /* flags: open the popup automatically while typing */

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
#define EGUI_COLORPICKER_SHOW_SWATCHES 0x01u /* flags: draw the preset swatch row */
#define EGUI_COLORPICKER_SHOW_PREVIEW  0x02u /* flags: draw the preview / current color box */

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
#define EGUI_CHIP_CHECKABLE 0x01u /* flags: chip toggles checked state on click */
#define EGUI_CHIP_CLOSABLE  0x02u /* flags: chip shows a close button */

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
#define EGUI_RICH_BOLD      0x01u /* GuiRichSpan.flags: render this span bold */
#define EGUI_RICH_UNDERLINE 0x02u /* GuiRichSpan.flags: underline this span */
#define EGUI_RICH_LINK      0x04u /* GuiRichSpan.flags: span is a link (link_id valid) */
#define EGUI_RICH_HAS_COLOR 0x08u /* GuiRichSpan.flags: span.color overrides text color */
#define EGUI_RICH_NEWLINE   0x10u /* GuiRichSpan.flags: span starts on a new line */
#define EGUI_RICH_MONO      0x20u /* GuiRichSpan.flags: render this span in monospace */
#define EGUI_RICH_CODE      0x40u /* GuiRichSpan.flags: inline code pill (mono + subtle bg) */
#define EGUI_RICH_STRIKE    0x80u /* GuiRichSpan.flags: strikethrough line */
#define EGUI_RICHTEXT_SELECTABLE 0x01u /* GuiRichTextSlot.flags: mouse drag selection & Ctrl+A */

#ifndef EGUI_MAX_DOCVIEWS
#if EGUI_DESKTOP
#define EGUI_MAX_DOCVIEWS 8
#else
#define EGUI_MAX_DOCVIEWS 2
#endif
#endif
#ifndef EGUI_DOCVIEW_CHECKPOINTS
#if EGUI_DESKTOP
#define EGUI_DOCVIEW_CHECKPOINTS 64
#else
#define EGUI_DOCVIEW_CHECKPOINTS 16
#endif
#endif
#ifndef EGUI_DOCVIEW_TOGGLE_WORDS
#if EGUI_DESKTOP
#define EGUI_DOCVIEW_TOGGLE_WORDS 16
#else
#define EGUI_DOCVIEW_TOGGLE_WORDS 4
#endif
#endif

#define EGUI_DOC_HEADING_MASK   0x0003u /* heading level 1..3 */
#define EGUI_DOC_COLLAPSED      0x0004u /* tool-call block starts collapsed */
#define EGUI_DOC_ROLE_USER      0x0010u /* user prompt bubble tint */
#define EGUI_DOC_ROLE_ASSISTANT 0x0020u /* assistant role marker */
#define EGUI_DOC_STATUS_RUNNING 0x0040u /* tool-call status: running */
#define EGUI_DOC_STATUS_OK      0x0080u /* tool-call status: ok */
#define EGUI_DOC_STATUS_ERR     0x0100u /* tool-call status: error */
#define EGUI_DOC_PLAIN_TEXT     0x0200u /* render prose block literally without inline Markdown */
#define EGUI_DOC_ANSI           0x0400u /* interpret ANSI SGR color escape sequences (\x1b[...m) */

/* Action button styles for GuiDocAction (inline block footer buttons). */
#define EGUI_DOC_MAX_ACTIONS    3u
#define EGUI_DOC_ACT_DEFAULT    0u
#define EGUI_DOC_ACT_PRIMARY    1u
#define EGUI_DOC_ACT_DANGER     2u

#define EGUI_DOCVIEW_SELECTABLE    0x01u /* GuiDocViewSlot.flags: cross-block selection & Ctrl+A */
#define EGUI_DOCVIEW_FOLLOW_BOTTOM 0x02u /* GuiDocViewSlot.flags: auto-stick to bottom on stream updates */
#define EGUI_DOCVIEW_PLAIN_TEXT    0x04u /* GuiDocViewSlot.flags: disable inline Markdown parsing */
#define EGUI_DOCVIEW_SMOOTH_SCROLL 0x08u /* GuiDocViewSlot.flags: ease scroll_y via egui_anim */

#define EGUI_MSGBOX_OK     0x01u /* button mask: OK button */
#define EGUI_MSGBOX_CANCEL 0x02u /* button mask: Cancel button */
#define EGUI_MSGBOX_YES    0x04u /* button mask: Yes button */
#define EGUI_MSGBOX_NO     0x08u /* button mask: No button */

#define EGUI_MENU_MAX_DEPTH 3 /* maximum cascade depth of context menus */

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

#define EGUI_LIST_MAX_COLS 8 /* max columns per TAG_LIST table */

#define EGUI_NULL_IDX 0xFFFFu /* sentinel GuiIdx: no / invalid pool slot */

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
    PROP_ID_COUNT
} CssPropId;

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

/* ------------------------------------------------------------------- structs */

/* Screen-space rectangle with inclusive, screen-pixel coordinates: the
 * top-left pixel (x1,y1) and bottom-right pixel (x2,y2). */
typedef struct {
    int16_t x1, y1, x2, y2;
} GuiRect; /* inclusive coordinates */

/* -------------------------------------------------------------- structures */

/* One node's fully resolved style. Filled on the caller's stack by
 * egui_resolve_style; all values are final (percent resolved to px). */
typedef struct {
    GuiColor bg_color, text_color, border_color;
    int16_t w, h;
    int16_t max_w, min_w;
    int16_t left, top;
    uint8_t pad, margin, gap, radius, border_w;
    uint8_t justify, align, flex_grow, font_size;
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
    uint8_t elevation : 2;
} CssComputed; /* lives on the caller's stack only (<= 32 bytes on MCU) */


/* Bitmap glyph metrics inside a GuiFont's glyph bitstream. */
typedef struct {
    uint16_t byte_offset;
    uint16_t byte_count;
    uint8_t w, h;
} GuiGlyph;

/* Static 1-bit font atlas generated by the AOT toolchain: every codepoint
 * in [first_code, last_code] has a packed bitmap row and a pixel advance. */
typedef struct {
    const uint8_t *glyphs;  /* 1bpp, row-padded to 8 bits */
    const uint16_t *rows;   /* byte offset per codepoint (FIRST..LAST+1) */
    const uint16_t *adv;    /* pixel advance per codepoint */
    const uint8_t first_code, last_code;
    const uint8_t height, max_width;
} GuiFont;


/* High bit of font_size selects the monospace face (desktop vector backends).
 * Pixel sizes occupy bits 0..6 (0..127; FreeType clamps to 8..96). */
#define EGUI_FONT_MONO      0x80u
#define EGUI_FONT_SIZE_MASK 0x7Fu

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

/* TAG_INPUT slot flags. */
#define EGUI_INPUT_PASSWORD 0x01u /* render all characters as dots */
#define EGUI_INPUT_READONLY 0x02u /* no editing; display only */

/* Codepoint filter for single-line inputs: return false to reject the key. */
typedef bool (*GuiInputFilterFn)(uint32_t codepoint, void *user);

/* Global keyboard shortcut callback (registered via egui_set_on_shortcut).
 * Return true if the shortcut was consumed and should not reach widgets. */
typedef bool (*GuiShortcutFn)(GuiKey key, uint8_t mods, void *user);

/* Single-line text input state (TAG_INPUT). Bound with egui_input_bind;
 * caret / sel_anchor / len are byte offsets into buf (not codepoints). */
typedef struct {
    GuiIdx node;          /* owning node index */
    char *buf;           /* caller-owned NUL-terminated UTF-8 buffer */
    uint16_t cap;        /* buf capacity in bytes, including NUL */
    uint16_t len;        /* current string length in bytes */
    uint16_t caret;      /* caret byte offset, 0..len */
    uint16_t sel_anchor; /* selection anchor byte offset (sel_anchor..caret) */
    int16_t scroll_x;    /* horizontal scroll offset in px */
    uint8_t flags;       /* EGUI_INPUT_* flags */
    const char *placeholder; /* shown when len == 0, may be NULL */
    GuiInputFilterFn filter; /* optional input filter, may be NULL */
    void (*on_change)(GuiIdx node, const char *text, void *user);
    void (*on_submit)(GuiIdx node, const char *text, void *user);
} GuiInputSlot;


/* Progress bar / value slider state (TAG_PROGRESS, TAG_SLIDER).
 * `dual` enables the dual-thumb range variant (value = low, high_value = high,
 * active_thumb = the thumb currently being dragged). */
typedef struct {
    GuiIdx node;           /* owning node index */
    int16_t min_val;       /* lower bound of the value range */
    int16_t max_val;       /* upper bound of the value range */
    int16_t value;         /* current value; low thumb when dual */
    int16_t step;          /* discrete increment per click/drag step */
    int16_t high_value;    /* high thumb value (dual mode only) */
    uint8_t dual;         /* 1 = dual-thumb range slider */
    uint8_t active_thumb; /* 0 = low thumb, 1 = high thumb (dual mode) */
    void (*on_change)(GuiIdx node, int16_t value, void *user);
    void (*on_range_change)(GuiIdx node, int16_t low, int16_t high, void *user);
} GuiRangeSlot;

/* Dropdown select state (TAG_SELECT): an NUL-terminated option string array. */
typedef struct {
    GuiIdx node;              /* owning node index */
    const char *const *options; /* option label array, `count` entries */
    uint16_t count;          /* number of options */
    uint16_t selected;       /* currently selected option index */
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiSelectSlot;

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

/* TAG_IMAGE slot: holds a pointer to the currently shown GuiImage. */
typedef struct {
    GuiIdx node;
    const GuiImage *img;
} GuiImageSlot;

/* Hover tooltip registration: text is shown after EGUI_TOOLTIP_DELAY_MS of
 * continuous hover over `node`. */
typedef struct {
    GuiIdx node;
    const char *text;
} GuiTooltipSlot;

/* Toast notification severity (selects color/styling in the paint pass). */
typedef enum {
    EGUI_TOAST_INFO = 0,
    EGUI_TOAST_SUCCESS = 1,
    EGUI_TOAST_WARN = 2,
    EGUI_TOAST_ERROR = 3
} GuiToastKind;

/* Modal dialog state: exactly one modal may be open at a time (stored in
 * GuiCtx.modal). `prev_focus` restores keyboard focus on close. */
typedef struct {
    GuiIdx node;             /* the TAG_MODAL node being shown */
    GuiIdx prev_focus;       /* focused node before the modal opened */
    bool dismiss_backdrop;   /* tapping the backdrop closes the modal */
    void (*on_close)(GuiIdx modal_node, void *user);
} GuiModalState;

/* Popover placement relative to the anchor node. AUTO chooses the side with
 * the most free space at open time. */
typedef enum {
    EGUI_POPOVER_AUTO = 0,
    EGUI_POPOVER_BOTTOM = 1,
    EGUI_POPOVER_TOP = 2,
    EGUI_POPOVER_LEFT = 3,
    EGUI_POPOVER_RIGHT = 4
} GuiPopoverPlacement;

/* Edge of the screen an edge-sliding drawer covers. */
typedef enum {
    EGUI_DRAWER_LEFT = 0,
    EGUI_DRAWER_RIGHT = 1,
    EGUI_DRAWER_TOP = 2,
    EGUI_DRAWER_BOTTOM = 3
} GuiDrawerEdge;

/* Anchored popover state (stored in GuiCtx.popover). `placement` is a
 * GuiPopoverPlacement; `resolved_side` is the side AUTO actually chose. */
typedef struct {
    GuiIdx node;             /* the TAG_POPOVER node */
    GuiIdx anchor;           /* node the popover is anchored to */
    GuiIdx prev_focus;       /* focused node before the popover opened */
    uint8_t placement;       /* requested GuiPopoverPlacement */
    uint8_t resolved_side;   /* side resolved for AUTO placement */
    bool show_arrow;        /* draw the pointer arrow toward the anchor */
    void (*on_close)(GuiIdx popover_node, void *user);
} GuiPopoverState;

/* Edge drawer state (stored in GuiCtx.drawer). `size_px` is how far the
 * drawer extends from its edge; `anim_offset` is the current slide offset
 * during an open/close animation. */
typedef struct {
    GuiIdx node;             /* the TAG_DRAWER node */
    GuiIdx prev_focus;       /* focused node before the drawer opened */
    uint8_t edge;            /* GuiDrawerEdge */
    bool dismiss_backdrop;   /* tapping the backdrop closes the drawer */
    bool closing;           /* a close animation is in flight */
    int16_t size_px;        /* drawer thickness in px */
    int16_t anim_offset;    /* current animation offset in px */
    void (*on_close)(GuiIdx drawer_node, void *user);
} GuiDrawerState;

/* Context menu item flags (GuiMenuItem.flags). */
#define EGUI_MENU_DISABLED  0x01u /* item greyed out, not clickable */
#define EGUI_MENU_SEPARATOR 0x02u /* no label; draws a separator line */
#define EGUI_MENU_CHECKED   0x04u /* item shows a check mark */

/* A (recursively nested) context-menu item. `submenu` points at a static
 * array of `submenu_count` items; both NULL/0 for leaf items. */
typedef struct GuiMenuItem {
    const char *label;        /* item text; ignored when EGUI_MENU_SEPARATOR */
    uint8_t flags;           /* EGUI_MENU_* flags */
    const char *shortcut;    /* optional shortcut hint, e.g. "Ctrl+S" */
    const struct GuiMenuItem *submenu;
    uint16_t submenu_count;  /* number of items in `submenu` */
} GuiMenuItem;

/* One cascade level of an open context menu. `x,y` is the level's
 * top-left screen position; `parent_item` is the item in the previous
 * level that opened this one. */
typedef struct {
    const GuiMenuItem *items;
    uint16_t count;
    int16_t x, y;
    int16_t hover_item;
    uint16_t parent_item;
} GuiMenuLevel;

/* A top-level menu of a menubar: label plus its item array. */
typedef struct {
    const char *label;
    const GuiMenuItem *items;
    uint16_t count;
} GuiMenubarMenu;

/* Menubar leaf-selection callback: `path` indexes the chosen cascade
 * (path[0] = top-level menu index, path[1] = item, ...), `depth` its length. */
typedef void (*GuiMenubarSelectFn)(GuiIdx node, uint16_t menu_idx,
                                   const uint16_t *path, uint8_t depth, void *user);
/* TAG_MENUBAR slot: the static menu definitions plus open/hover state.
 * `hover_idx` is the top-level menu under the pointer; `open_idx` the one
 * with its dropdown open (-1 when closed). */
typedef struct {
    GuiIdx node;                /* owning menubar node */
    const GuiMenubarMenu *menus; /* top-level menu definitions */
    uint16_t count;            /* number of menus */
    int16_t hover_idx;        /* top-level menu under the pointer */
    int16_t open_idx;         /* menu with its dropdown open */
    GuiMenubarSelectFn on_select;
} GuiMenubarSlot;

/* Open context menu state (stored in GuiCtx.menu). `items`/`count` is the
 * first level; `sub[]` holds the deeper cascade levels. `depth` is the
 * current number of open levels (1..EGUI_MENU_MAX_DEPTH). */
typedef struct {
    const GuiMenuItem *items;   /* first-level items */
    uint16_t count;
    int16_t x, y;              /* top-left screen position */
    int16_t hover_item;        /* hovered item in the current level */
    bool open;                /* menu visible */
    void (*on_select)(uint16_t index, void *user);
    uint8_t depth;            /* number of open levels */
    GuiMenuLevel sub[EGUI_MENU_MAX_DEPTH - 1];
    GuiIdx owner_menubar;     /* menubar node that opened this menu, if any */
    int16_t owner_bar_idx;    /* index of the top-level menu item */
    void (*on_select_path)(const uint16_t *path, uint8_t depth, void *user);
} GuiMenuState;

/* Auto-dismissing toast notification state (stored in GuiCtx.toast).
 * `text` is copied from the caller's string (max 95 chars + NUL). */
typedef struct {
    char text[96];            /* message text */
    uint8_t kind;            /* GuiToastKind */
    uint32_t remaining_ms;   /* time left before auto-hide */
    uint16_t elapsed_ms;     /* time since shown (for entrance slide/fade) */
    uint16_t total_ms;       /* initial duration_ms */
    bool visible;            /* currently on screen */
} GuiToastState;

/* TAG_TABS slot flags. */
#define EGUI_TABS_CLOSABLE   0x01u /* each tab shows a close button */
#define EGUI_TABS_VERTICAL   0x02u /* tabs stacked vertically */
#define EGUI_TABS_SCROLLABLE 0x04u /* tab strip scrolls horizontally */

/* Tab strip state (TAG_TABS). `labels`/`count` are the tab headers;
 * `panels`/`panel_count` are the child node per tab. `active` is the
 * currently shown tab; `hover_tab`/`hover_close` track the pointer. */
typedef struct {
    GuiIdx node;                  /* owning node index */
    const char *const *labels;    /* tab header labels */
    uint16_t count;               /* number of tabs */
    uint16_t active;             /* active tab index */
    int16_t hover_tab;           /* hovered tab (-1 = none) */
    int16_t hover_close;         /* hovered tab's close button (-1 = none) */
    uint8_t flags;               /* EGUI_TABS_* flags */
    int16_t scroll_offset;       /* horizontal scroll of the tab strip */
    const GuiIdx *panels;        /* child node per tab */
    uint16_t panel_count;        /* number of panels */
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
    void (*on_close)(GuiIdx node, uint16_t index, void *user);
} GuiTabsSlot;


struct GuiCtx;

/* Integer easing curves used by the pure-integer animation engine
 * (advanced by egui_tick; no floats involved). */
typedef enum {
    EGUI_EASE_LINEAR = 0,
    EGUI_EASE_OUT_QUAD = 1,
    EGUI_EASE_IN_OUT_QUAD = 2
} GuiEase;

/* Per-frame animation step callback: `value` is the interpolated current
 * value (start_val -> end_val according to the curve and elapsed_ms). */
typedef void (*GuiAnimStepFn)(struct GuiCtx *ctx, GuiIdx node, int32_t value, void *user);
/* Fired once when the animation reaches its end. */
typedef void (*GuiAnimDoneFn)(struct GuiCtx *ctx, GuiIdx node, void *user);

/* One running animation. Identifications are (node, tag); a node may run
 * several animations distinguished by tag. */
typedef struct {
    GuiIdx node;                 /* node being animated */
    uint8_t ease;               /* GuiEase */
    uint8_t active;             /* 1 while running */
    uint16_t tag;               /* user tag for (node, tag) lookup */
    int32_t start_val;
    int32_t end_val;
    uint32_t elapsed_ms;        /* time advanced by egui_tick */
    uint32_t duration_ms;       /* total animation duration */
    GuiAnimStepFn on_step;
    GuiAnimDoneFn on_done;
} GuiAnimSlot;

/* Custom canvas draw callback (TAG_CANVAS): egui invokes it each paint
 * frame for the tile covering the canvas; `bounds` is the node's rect in
 * screen pixels, `buf`/`tile`/`clip` are the standard paint context. */
typedef void (*GuiCanvasDrawFn)(const struct GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                                const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                                void *user);

/* TAG_CANVAS slot: the user draw callback plus its owning node. */
typedef struct {
    GuiIdx node;
    GuiCanvasDrawFn on_draw;
} GuiCanvasSlot;


/* Column sort directions for virtualized lists. */
typedef enum {
    EGUI_SORT_NONE = 0,
    EGUI_SORT_ASC = 1,
    EGUI_SORT_DESC = 2
} GuiSortDir;

/* Text-cell provider for lists: fill the cell text into `buf` for (row, col). */
typedef void (*GuiListCellFn)(GuiIdx node, uint32_t row, uint8_t col,
                              char *buf, uint16_t cap, void *user);

/* Custom cell painter for lists: draw `cell_rect` into the tile buffer.
 * Return true to skip the default (text) cell rendering. */
typedef bool (*GuiListDrawCellFn)(const struct GuiCtx *ctx, GuiIdx node, uint32_t row,
                                  uint8_t col, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip, GuiRect cell_rect,
                                  bool selected, void *user);

/* Virtualized table state (TAG_LIST). Rows are not materialized: only
 * `row_count`/row geometry are tracked; cells come from get_cell or the
 * custom draw_cell painter. */
typedef struct {
    GuiIdx node;                       /* owning node index */
    uint32_t row_count;               /* total (virtual) rows */
    uint8_t col_count;                /* number of columns */
    int8_t sort_col;                 /* sorted column index (-1 = none) */
    uint8_t sort_dir;                /* GuiSortDir of sort_col */
    bool resizable;                  /* column dividers can be dragged */
    bool multi_select;               /* multi-row selection enabled */
    uint16_t multi_count;            /* number of entries in multi_rows */
    uint32_t multi_rows[EGUI_LIST_MAX_MULTI]; /* multi-selected row indices */
    int16_t row_height;              /* px height per row */
    int16_t header_height;           /* px height of the header row */
    const char *const *headers;      /* column header labels */
    uint16_t col_widths[EGUI_LIST_MAX_COLS]; /* column widths in px */
    int32_t scroll_y;               /* vertical scroll in px */
    int32_t selected_row;            /* single-selected row (-1 = none) */
    int32_t hover_row;              /* hovered row (-1 = none) */
    GuiListCellFn get_cell;
    GuiListDrawCellFn draw_cell;
    void (*on_select)(GuiIdx node, uint32_t row, void *user);
    void (*on_activate)(GuiIdx node, uint32_t row, void *user);
    void (*on_header_click)(GuiIdx node, uint8_t col, void *user);
} GuiListSlot;

/* Splitter orientation (GuiSplitterSlot.orientation). */
#define EGUI_SPLIT_HORIZONTAL 0u /* panes side by side, sash is vertical */
#define EGUI_SPLIT_VERTICAL   1u /* panes stacked, sash is horizontal */

/* Splitter container state (TAG_SPLITTER). `ratio` is in permille: 0 = pane
 * A at its minimum, 1000 = pane B at its minimum. */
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

/* Accordion container state (TAG_ACCORDION). `titles`/`panels` are per-
 * section; `open_mask` holds the expanded sections (bit i = section i). */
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

/* One item of a virtualized tree. `depth` is the nesting level;
 * `flags` carries the EGUI_TREE_* bits (see above). */
typedef struct {
    const char *label;
    uint8_t depth;
    uint8_t flags;
} GuiTreeItem;

/* Virtualized tree view state (TAG_TREE). Items are a flat pre-order array;
 * hidden (collapsed) subtrees are skipped by the paint pass. */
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

/* Single edit record stored in a textarea's fixed-capacity undo ring. */
typedef struct {
    uint16_t pos;
    uint16_t old_len;
    uint16_t new_len;
    uint16_t data_off;
    uint16_t caret_before;
    uint16_t anchor_before;
    uint16_t caret_after;
} GuiTextAreaUndoOp;

/* Multi-line textarea state (TAG_TEXTAREA). Bound with egui_textarea_bind;
 * byte offsets, like GuiInputSlot. `flags` is EGUI_TEXTAREA_*. */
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
    uint8_t min_rows;
    uint8_t max_rows;
    const char *placeholder;
    void (*on_change)(GuiIdx node, const char *text, void *user);
    void (*on_submit)(GuiIdx node, const char *text, void *user);
    GuiTextAreaUndoOp undo_ops[EGUI_TEXTAREA_UNDO_MAX];
    char undo_buf[EGUI_TEXTAREA_UNDO_BYTES];
    uint16_t undo_count;
    uint16_t undo_cursor;
    uint16_t undo_bytes_used;
} GuiTextAreaSlot;

/* On-screen keyboard layouts (GuiKeyboardSlot.mode). */
typedef enum {
    EGUI_KB_LOWER = 0,
    EGUI_KB_UPPER = 1,
    EGUI_KB_SYMBOLS = 2,
    EGUI_KB_NUMPAD = 3
} GuiKeyboardMode;

/* On-screen keyboard state (TAG_KEYBOARD). Types into `target` (a
 * TAG_INPUT or TAG_TEXTAREA node); `flags` is EGUI_KB_*. */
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

/* Roller picker wheel state (TAG_ROLLER). `visible_rows` is how many
 * option rows the wheel shows; drag_* fields track a fling. */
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

/* Swipeable page carousel state (TAG_PAGEVIEW). `flags` is EGUI_PAGEVIEW_*;
 * drag_* fields track an in-progress swipe. */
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

/* Circular arc dial/knob state (TAG_ARC). Angles are in integer degrees,
 * 0 = up, increasing clockwise; `flags` is EGUI_ARC_*. */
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

/* Status LED state (TAG_LED). `blink_ms` is the on/off period; 0 = solid. */
typedef struct {
    GuiIdx node;
    GuiColor color;
    uint8_t brightness;
    bool on;
    uint16_t blink_ms;
} GuiLedSlot;

/* Chart plot styles. */
typedef enum {
    EGUI_CHART_LINE = 0,
    EGUI_CHART_BAR = 1,
    EGUI_CHART_AREA = 2,
    EGUI_CHART_SCATTER = 3
} GuiChartType;

/* One data series of a chart: a flat int16 sample array. */
typedef struct {
    const int16_t *values;
    uint16_t count;
    GuiColor color;
    uint8_t active;
} GuiChartSeries;

/* Multi-series chart state (TAG_CHART). `type` is a GuiChartType,
 * `flags` is EGUI_CHART_*; up to EGUI_CHART_MAX_SERIES series. */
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

/* A colored value zone on a gauge (drawn as an arc segment). */
typedef struct {
    int16_t from_val;
    int16_t to_val;
    GuiColor color;
    uint8_t active;
} GuiGaugeZone;

/* Instrument dial/gauge state (TAG_GAUGE). Degrees follow the arc
 * convention (0 = up, clockwise); `flags` is EGUI_GAUGE_*. */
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

/* Editable, filterable combobox state (TAG_COMBOBOX). `buf` holds the
 * typed text (byte offsets); `items` is the candidate list; `selected`
 * is the chosen item index (-1 = none); `last_valid` is the last index
 * that matched the filter; `flags` is EGUI_COMBO_*. */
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

/* Calendar datepicker state (TAG_DATEPICKER). The chosen date is
 * (year, month, day) with month 1-12; (view_year, view_month) is the
 * month currently displayed; min/max bound the selectable range. */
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

/* Color picker state (TAG_COLORPICKER): integer HSV (hue 0-359, sat/val
 * 0-255) plus preset swatches; `flags` is EGUI_COLORPICKER_*. */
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

/* Segmented control state (TAG_SEGMENTED): one option of a row of
 * mutually exclusive buttons. */
typedef struct {
    GuiIdx node;
    const char *const *options;
    uint16_t count;
    uint16_t selected;
    int16_t hover_idx;
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiSegmentedSlot;

/* Chip state (TAG_CHIP): a compact tag token; `flags` is EGUI_CHIP_*. */
typedef struct {
    GuiIdx node;
    uint8_t flags;
    uint8_t hover_close;
    void (*on_close)(GuiIdx node, void *user);
} GuiChipSlot;

/* Breadcrumb trail state (TAG_BREADCRUMB): `items` are the path segments,
 * separated by `separator` (e.g. "/"). */
typedef struct {
    GuiIdx node;
    const char *const *items;
    uint16_t count;
    int16_t hover_idx;
    const char *separator;
    void (*on_select)(GuiIdx node, uint16_t index, void *user);
} GuiBreadcrumbSlot;

/* Pagination control state (TAG_PAGINATION). */
typedef struct {
    GuiIdx node;
    uint16_t total_pages;
    uint16_t current_page;
    int8_t hover_slot;
    void (*on_change)(GuiIdx node, uint16_t page, void *user);
} GuiPaginationSlot;

/* Gridview cell label provider: fill the label for `item_idx` into `buf`. */
typedef void (*GuiGridLabelFn)(uint32_t item_idx, char *buf, uint16_t cap, void *user);
/* Gridview custom cell painter: draw `cell_rect` into the tile buffer;
 * return true to skip the default rendering. */
typedef bool (*GuiGridDrawCellFn)(const struct GuiCtx *ctx, GuiIdx node, uint32_t item_idx,
                                  GuiRect cell_rect, const GuiRect *tile, const GuiRect *clip,
                                  GuiColor *buf, int16_t stride, bool selected, bool hovered,
                                  void *user);

/* Virtualized 2D tile gridview state (TAG_GRIDVIEW): a uniform-cell grid
 * over `item_count` virtual items; only visible cells are materialized. */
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

/* One run of inline rich text. `flags` carries the EGUI_RICH_* bits;
 * when EGUI_RICH_LINK is set, `link_id` is passed to on_link on click. */
typedef struct {
    const char *text;
    GuiColor color;
    uint8_t flags;
    uint16_t link_id;
} GuiRichSpan;

/* Inline rich text state (TAG_RICHTEXT): a sequence of styled spans. */
typedef struct {
    GuiIdx node;
    const GuiRichSpan *spans;
    uint16_t count;
    uint8_t flags;
    int32_t hover_link_id;
    uint32_t sel_anchor;
    uint32_t sel_caret;
    void (*on_link)(GuiIdx node, uint16_t link_id, void *user);
} GuiRichTextSlot;

/* Block kind for virtualized streaming documents (TAG_DOCVIEW). */
typedef enum {
    EGUI_DOC_PARAGRAPH = 0,
    EGUI_DOC_HEADING   = 1,
    EGUI_DOC_CODE      = 2,
    EGUI_DOC_QUOTE     = 3,
    EGUI_DOC_LIST_ITEM = 4,
    EGUI_DOC_TOOL_CALL = 5,
    EGUI_DOC_DIVIDER   = 6,
    EGUI_DOC_DIFF      = 7,
    EGUI_DOC_TABLE     = 8,
    EGUI_DOC_IMAGE     = 9
} GuiDocBlockKind;

/* Caller-owned inline action button descriptor attached to a GuiDocBlock. */
typedef struct {
    const char *label;  /* button caption (NUL-terminated) */
    uint32_t id;        /* caller-defined action id */
    uint8_t style;      /* EGUI_DOC_ACT_* */
    uint8_t disabled;   /* non-zero dims button and ignores clicks */
} GuiDocAction;

/* Caller-owned block descriptor rendered inside TAG_DOCVIEW (zero-malloc).
 * If `text_len == 0` and `text != NULL`, text is NUL-terminated. */
typedef struct {
    uint8_t kind;
    uint8_t action_count;
    uint16_t flags;
    const char *title;
    uint16_t title_len;
    uint16_t _pad;
    const char *text;
    uint32_t text_len;
    uint32_t id;
    const GuiImage *image;
    const GuiDocAction *actions;
} GuiDocBlock;

/* Virtualized streaming AI document state (TAG_DOCVIEW). */
typedef struct {
    GuiIdx node;
    const GuiDocBlock *blocks;
    uint32_t count;
    uint8_t flags;
    bool sticky_bottom;
    bool layout_dirty;
    uint8_t cached_font_size;
    int16_t cached_w;
    int32_t scroll_y;
    int32_t total_h_cache;
    uint32_t cp_stride;
    uint16_t cp_count;
    int32_t cp_y[EGUI_DOCVIEW_CHECKPOINTS];
    uint32_t toggle_xor[EGUI_DOCVIEW_TOGGLE_WORDS];
    int32_t hover_copy_block;
    int32_t hover_tool_block;
    int32_t hover_link_block;
    int32_t hover_action_block;
    int8_t hover_action_idx;
    uint32_t hover_link_s;
    bool dragging_sel;
    uint32_t sel_anchor_block;
    uint32_t sel_anchor_off;
    uint32_t sel_caret_block;
    uint32_t sel_caret_off;
#if EGUI_DESKTOP
    int32_t target_scroll_y;
#endif
    void (*on_copy_code)(GuiIdx node, uint32_t block_idx, const char *code, uint32_t len,
                         void *user);
    void (*on_toggle_block)(GuiIdx node, uint32_t block_idx, bool collapsed, void *user);
    void (*on_link_click)(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                          const char *label, uint32_t label_len, void *user);
    void (*on_block_action)(GuiIdx node, uint32_t block_idx, uint32_t block_id,
                            uint32_t action_id, void *user);
} GuiDocViewSlot;

/* MessageBox overlay state (stored in GuiCtx.msgbox). `buttons` is the
 * EGUI_MSGBOX_* button mask; btn_ids[] lists the visible button ids in
 * display order; focus/hover/press track the keyboard and pointer. */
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

/* Command Palette & Prompt Autocomplete capacity limits. */
#ifndef EGUI_CMDPALETTE_QUERY_CAP
#define EGUI_CMDPALETTE_QUERY_CAP 64u
#endif
#ifndef EGUI_CMDPALETTE_MAX_MATCHES
#define EGUI_CMDPALETTE_MAX_MATCHES 64u
#endif
#ifndef EGUI_AUTOCOMPLETE_MAX_ITEMS
#define EGUI_AUTOCOMPLETE_MAX_ITEMS 32u
#endif

/* Command Palette entry (caller-owned const/static array). */
typedef struct {
    const char *label;     /* primary command title (required) */
    const char *category;  /* optional category tag (may be NULL) */
    const char *shortcut;  /* optional right-aligned shortcut badge (may be NULL) */
    uint32_t id;           /* caller-defined command id */
} GuiCmdItem;

typedef void (*GuiCmdSelectFn)(uint16_t item_idx, uint32_t id, void *user);

/* Modal Command Palette overlay state (stored in GuiCtx.cmdpalette). */
typedef struct {
    bool open;
    const GuiCmdItem *items;
    uint16_t count;
    const char *placeholder;
    char query[EGUI_CMDPALETTE_QUERY_CAP];
    uint16_t query_len;
    uint16_t matches[EGUI_CMDPALETTE_MAX_MATCHES];
    uint16_t scores[EGUI_CMDPALETTE_MAX_MATCHES];
    uint16_t match_count;
    int16_t selected;     /* index into matches[], -1 if match_count == 0 */
    int16_t hover_row;    /* index into matches[], -1 if none */
    int16_t press_row;    /* index into matches[], -1 if none */
    uint16_t scroll_row;  /* first visible row in matches[] */
    GuiCmdSelectFn on_select;
    void (*on_close)(void *user);
} GuiCmdPaletteState;

/* Prompt / input autocomplete suggestion entry. */
typedef struct {
    const char *label;   /* display text (e.g. "/diff", "@src/egui_docview.c") */
    const char *detail;  /* optional muted description (may be NULL) */
    const char *insert;  /* optional replacement text (NULL -> uses label) */
    uint32_t id;         /* caller-defined id */
} GuiAutoItem;

typedef void (*GuiAutoSelectFn)(uint16_t item_idx, const GuiAutoItem *item, void *user);

/* Anchored autocomplete popup state (stored in GuiCtx.autocomplete). */
typedef struct {
    bool open;
    GuiIdx owner_node;
    GuiRect anchor;
    const GuiAutoItem *items;
    uint16_t count;
    uint16_t matches[EGUI_AUTOCOMPLETE_MAX_ITEMS];
    uint16_t scores[EGUI_AUTOCOMPLETE_MAX_ITEMS];
    uint16_t match_count;
    int16_t selected;
    int16_t hover_row;
    int16_t press_row;
    uint16_t scroll_row;
    char header[32];
    GuiAutoSelectFn on_select;
    void (*on_close)(void *user);
} GuiAutoCompleteState;

/* Platform file-dialog modes requested via egui_open_file_dialog. */
typedef enum {
    EGUI_FILE_OPEN = 0,
    EGUI_FILE_SAVE = 1,
    EGUI_FILE_DIR = 2
} GuiFileDialogMode;

/* Request options for a platform file dialog. All strings are optional. */
typedef struct {
    GuiFileDialogMode mode;
    const char *title;
    const char *default_path;
    const char *filter;
} GuiFileDialogOpts;

/* Platform file-dialog handler (set via egui_set_file_dialog_handler).
 * Fill `out_path` (NUL-terminated, < out_cap) and return true on OK. */
typedef bool (*GuiFileDialogFn)(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap,
                                void *user);

/* `reserved` bit 0: this node's w/h were set directly (not by the stylesheet),
 * so layout keeps the caller's size instead of re-resolving it from `auto`. */
#define EGUI_SIZE_PINNED 0x01u /* w/h pinned by the caller (see above) */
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

/* The single GUI context. One instance per screen; allocate it (plus the
 * node tree it owns) once, initialize with egui_init, and pass it to all
 * egui_* calls. Not thread-safe: drive it from a single thread or task. */
typedef struct GuiCtx {
    GuiNode nodes[EGUI_MAX_NODES];   /* static node pool */
    uint16_t node_count;            /* high-water mark of used slots */
    GuiIdx root;                    /* root node (EGUI_NULL_IDX if empty) */
    GuiIdx free_head;              /* head of the free-list chain */
    GuiIdx pressed_node;           /* node under a pressed pointer */
    GuiIdx touch_node;             /* node that started the touch */
    GuiIdx focused_node;           /* node with keyboard focus */
    GuiIdx hovered_node;           /* node under the pointer */
    const GuiStylesheet *sheet;    /* active AOT stylesheet */
    const GuiFont *font;           /* active static font atlas */
#if EGUI_DESKTOP
    const GuiFontBackend *font_backend; /* optional dynamic backend (FreeType) */
    const struct GuiRenderBackend *render_backend; /* optional GPU render backend */
    char ime_comp[128];          /* IME composition buffer (desktop) */
    uint16_t dpi_scale_q8;       /* HiDPI scale in Q8 (256 = 1.0x; 0 = 1.0x) */
    uint32_t sb_clock_ms;        /* desktop monotonic clock for scrollbar fade */
    uint32_t sb_last_ms;         /* last scroll/hover/drag timestamp */
    GuiIdx sb_active_node;       /* node with active overlay scrollbar */
    uint8_t sb_alpha;            /* overlay scrollbar alpha (0..255) */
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
    GuiDocViewSlot docviews[EGUI_MAX_DOCVIEWS];
    GuiMsgBoxState msgbox;            /* message-box overlay state */
    GuiCmdPaletteState cmdpalette;    /* modal command palette overlay state */
    GuiAutoCompleteState autocomplete;/* anchored prompt autocomplete popup */
    GuiShortcutFn on_shortcut;        /* optional global key shortcut hook */
    GuiFileDialogFn file_dialog_fn;  /* platform file-dialog handler */
    void *file_dialog_user;          /* its user pointer */
    GuiAnimSlot anims[EGUI_MAX_ANIMS]; /* running animations */
    GuiIdx open_select;              /* open TAG_SELECT node (or EGUI_NULL_IDX) */
    int16_t select_hover_item;      /* hovered item of the open select */
    GuiIdx open_combo;              /* open TAG_COMBOBOX node */
    int8_t spin_hover_part;         /* spinbox part under hover (-1 = none) */
    int8_t spin_press_part;         /* spinbox part pressed */
    GuiIdx sb_drag_node;            /* scrollbar node being dragged */
    GuiIdx sb_hover_node;          /* scrollbar node under the pointer */
    int16_t sb_drag_offset;        /* pointer offset inside the thumb */
    uint8_t sb_drag_axis;  /* 0 = vertical, 1 = horizontal */
    uint8_t sb_hover_axis; /* 0 = vertical, 1 = horizontal */
    GuiIdx list_resize_node;       /* list with a column being resized */
    int8_t list_resize_col;        /* the column being resized */
    int8_t list_hover_div;         /* hovered column divider */
    int16_t list_resize_start_x;   /* drag start x */
    uint16_t list_resize_start_w; /* column width at drag start */
    GuiIdx split_drag_node;        /* splitter being dragged */
    GuiIdx split_hover_node;      /* splitter under the pointer */
    int16_t split_drag_offset;    /* pointer offset inside the sash */
    GuiIdx pv_drag_node;          /* pageview being swiped */
    GuiModalState modal;          /* modal dialog state */
    GuiPopoverState popover;      /* popover state */
    GuiDrawerState drawer;        /* drawer state */
    GuiMenuState menu;           /* open context menu state */
    void (*on_context_menu)(GuiIdx hit_node, int16_t x, int16_t y, void *user);
    GuiIdx tooltip_node;         /* node whose tooltip is shown */
    uint16_t tooltip_hover_ms;   /* continuous hover time on that node */
    int16_t pointer_x, pointer_y; /* last pointer position (screen px) */
    GuiToastState toast;         /* toast state */
    uint32_t anim_ms;            /* accumulated time driving egui_tick */
    GuiHal hal;                 /* hardware abstraction (from egui_init) */
    void *user_data;            /* app pointer passed to every callback */
    GuiRect dirty_rect;         /* union of invalidated regions */
    bool has_dirty;             /* a repaint is pending */
    bool relayout;             /* a re-layout is pending */
    bool touch_active;         /* a touch is in flight */
    uint8_t key_mods;          /* active EGUI_MOD_* mask during key dispatch */
} GuiCtx;

/* ------------------------------------------------------------------- API */

/* Core lifecycle and node management.
 *
 * egui_init initializes a zeroed GuiCtx: sets up the free list, stores hal,
 * sheet and user_data. Call once before any other egui_* function.
 *
 * egui_clear tears down the node tree and frees all slots, but keeps hal,
 * sheet, font and widget pools. Safe to call between sessions.
 *
 * egui_resize updates the viewport size and marks the root dirty.
 *
 * egui_set_theme swaps the active stylesheet at runtime.
 *
 * egui_set_font selects the static font atlas; egui_set_font_backend
 * (desktop only) selects a dynamic backend (e.g. FreeType).
 *
 * egui_add_node allocates a slot from the pool and attaches it as the last
 * child of `parent`. Returns the GuiIdx, or EGUI_NULL_IDX if the pool is
 * exhausted. The node is in "hidden" state until layout makes it visible.
 *
 * egui_remove_node detaches and returns the slot to the free list.
 *
 * egui_set_size pins the node's w/h (sets EGUI_SIZE_PINNED) so layout will
 * not re-resolve them from the stylesheet `auto` values.
 *
 * egui_add_class / egui_remove_class / egui_toggle_class modify the node's
 * class_mask, which affects style resolution on the next layout pass.
 *
 * egui_set_state / egui_toggle_state set or flip a single ST_* state bit.
 *
 * egui_set_visible marks a node and its subtree hidden/visible.
 *
 * egui_invalidate unions a screen rect into the dirty region for the next
 * paint. egui_invalidate_node does the same for the node's bounding box.
 *
 * egui_request_relayout forces a full layout pass on the next frame;
 * returns true if a relayout was actually needed (and requested). */
void egui_init(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet);
void egui_clear(GuiCtx *ctx);
void egui_resize(GuiCtx *ctx, int16_t w, int16_t h);
void egui_set_theme(GuiCtx *ctx, const GuiStylesheet *sheet);
void egui_set_font(GuiCtx *ctx, const GuiFont *font);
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

void egui_set_font_backend(GuiCtx *ctx, const GuiFontBackend *backend);
void egui_set_render_backend(GuiCtx *ctx, const GuiRenderBackend *backend);
void egui_set_dpi_scale(GuiCtx *ctx, uint16_t scale_q8);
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
#if EGUI_DESKTOP
void egui_set_icon(GuiCtx *ctx, GuiIdx idx, GuiIconId icon);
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

/* Style resolution and layout.
 *
 * egui_resolve_style walks the active stylesheet rules (pre-scan + full
 * pass) and fills `out` (a stack-allocated CssComputed) with the node's
 * final computed values.
 *
 * egui_layout performs a full measure + place pass over the visible tree,
 * updating every node's x/y/w/h.
 *
 * egui_layout_subtree re-lays out only the subtree rooted at `idx`. */
void egui_resolve_style(const GuiCtx *ctx, const GuiNode *n, CssComputed *out);
void egui_layout(GuiCtx *ctx);
void egui_layout_subtree(GuiCtx *ctx, GuiIdx idx);

/* Input dispatch.
 *
 * egui_input_touch delivers a touch up/down event at screen pixel (x, y).
 * All widget interactions (click, drag, hover) are driven by these.
 *
 * egui_input_pointer_move updates the hover position (no press).
 *
 * egui_input_pointer_leave clears all hover state.
 *
 * egui_get_cursor returns the cursor shape the app should show for the
 * hovered node (desktop only; MCU callers ignore this).
 *
 * egui_input_focus_next / prev cycle keyboard focus in tree order.
 *
 * egui_input_key dispatches a logical key event to the focused widget.
 *
 * egui_focus_next_from / prev_from are the non-mutating query versions.
 *
 * egui_hit_test returns the deepest visible node at (x, y), or EGUI_NULL_IDX. */
void egui_input_touch(GuiCtx *ctx, int16_t x, int16_t y, bool pressed);
void egui_input_pointer_move(GuiCtx *ctx, int16_t x, int16_t y);
void egui_input_pointer_leave(GuiCtx *ctx);
GuiCursor egui_get_cursor(const GuiCtx *ctx);
void egui_input_focus_next(GuiCtx *ctx);
void egui_input_focus_prev(GuiCtx *ctx);
void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed);
void egui_input_key_mod(GuiCtx *ctx, GuiKey key, uint8_t mods, bool pressed);
uint8_t egui_input_get_mods(const GuiCtx *ctx);
void egui_set_on_shortcut(GuiCtx *ctx, GuiShortcutFn cb);
GuiIdx egui_focus_next_from(const GuiCtx *ctx, GuiIdx from);
GuiIdx egui_focus_prev_from(const GuiCtx *ctx, GuiIdx from);
GuiIdx egui_hit_test(GuiCtx *ctx, int16_t x, int16_t y);

/* Single-line text input (TAG_INPUT) configuration and query.
 *
 * egui_input_bind attaches a caller-owned buffer to the input node.
 * Returns true if a slot was available. `placeholder` may be NULL.
 *
 * egui_input_set_callbacks registers on_change and on_submit.
 *
 * egui_input_set_flags / get_flags read/write the EGUI_INPUT_* flags.
 *
 * egui_input_set_filter installs a codepoint filter (may be NULL to clear).
 *
 * egui_input_text appends UTF-8 text to the focused input (bypasses
 * the keyboard). The text is filtered through the active GuiInputFilterFn.
 *
 * egui_input_get_selection returns the current byte-offset selection range. */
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
/* Desktop-only mouse wheel and IME input.
 *
 * egui_input_wheel delivers a scroll event at (x, y) with delta (dx, dy).
 * Scrolls the widget under the pointer or scrolls the layout if no widget
 * claims it.
 *
 * egui_input_set_composition feeds an IME composition string (e.g. CJK
 * pre-edit text).
 *
 * egui_input_get_ime_rect returns the screen rect for the composition
 * window. Returns true if the focused widget supports IME. */
void egui_input_wheel(GuiCtx *ctx, int16_t x, int16_t y, int16_t dx, int16_t dy);
void egui_input_set_composition(GuiCtx *ctx, const char *utf8);
bool egui_input_get_ime_rect(const GuiCtx *ctx, GuiRect *out);
#endif

/* Range / progress widgets (TAG_PROGRESS, TAG_SLIDER).
 *
 * egui_set_range configures the value range and current value.
 * Returns true if a slot was available.
 *
 * egui_set_value / egui_get_value read/write the current value.
 *
 * egui_set_on_value_change registers the on_change callback. */
bool egui_set_range(GuiCtx *ctx, GuiIdx idx, int16_t min_val, int16_t max_val,
                    int16_t value, int16_t step);
void egui_set_value(GuiCtx *ctx, GuiIdx idx, int16_t value);
int16_t egui_get_value(const GuiCtx *ctx, GuiIdx idx);
void egui_set_on_value_change(GuiCtx *ctx, GuiIdx idx,
                              void (*on_change)(GuiIdx node, int16_t value, void *user));

/* Dual-thumb range slider helpers (TAG_SLIDER).
 *
 * egui_slider_set_dual enables dual-thumb mode; returns true on success.
 *
 * egui_slider_set_values / get_values read/write both thumbs at once.
 *
 * egui_slider_set_on_range_change registers the dual-thumb callback. */
bool egui_slider_set_dual(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high);
bool egui_slider_is_dual(const GuiCtx *ctx, GuiIdx idx);
void egui_slider_set_values(GuiCtx *ctx, GuiIdx idx, int16_t low, int16_t high);
bool egui_slider_get_values(const GuiCtx *ctx, GuiIdx idx, int16_t *out_low, int16_t *out_high);
void egui_slider_set_on_range_change(GuiCtx *ctx, GuiIdx idx,
                                     void (*on_change)(GuiIdx node, int16_t low, int16_t high,
                                                       void *user));

/* Select dropdown (TAG_SELECT).
 *
 * egui_select_set_options installs the option array and initial selection.
 * Returns true if a slot was available.
 *
 * egui_select_get_index returns the current selection index.
 *
 * egui_select_set_index changes the selection (clamped to count-1).
 *
 * egui_select_set_on_change registers the on_change callback.
 *
 * egui_has_open_popup returns true if any select/combo popup is open.
 *
 * egui_select_popup_rect returns the screen rect of the open popup and
 * the per-item row height. Returns true if the popup is open. */
bool egui_select_set_options(GuiCtx *ctx, GuiIdx idx, const char *const *options,
                             uint16_t count, uint16_t selected);
uint16_t egui_select_get_index(const GuiCtx *ctx, GuiIdx idx);
void egui_select_set_index(GuiCtx *ctx, GuiIdx idx, uint16_t index);
void egui_select_set_on_change(GuiCtx *ctx, GuiIdx idx,
                               void (*on_change)(GuiIdx node, uint16_t index, void *user));
bool egui_has_open_popup(const GuiCtx *ctx);
bool egui_select_popup_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect, int16_t *out_item_h);

/* Image widget (TAG_IMAGE) & bitmap blitter.
 *
 * egui_image_set installs a GuiImage pointer on the node; returns true
 * if a slot was available.
 *
 * egui_image_get returns the current image (or NULL).
 *
 * egui_draw_image blits a bitmap into a tile buffer at the given
 * destination, with an optional tint color. The tile/clip context is
 * the standard paint context. */
bool egui_image_set(GuiCtx *ctx, GuiIdx idx, const GuiImage *img);
const GuiImage *egui_image_get(const GuiCtx *ctx, GuiIdx idx);
void egui_draw_image(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     int16_t dst_x, int16_t dst_y, const GuiImage *img, GuiColor tint);

/* Unified overlay layer: modal, popover, drawer, tooltip, toast & timer tick.
 *
 * egui_modal_open shows the modal node; saves focus; optionally dismisses
 * on backdrop tap. egui_modal_close / is_open manage the state.
 *
 * egui_popover_open anchors a popover to a node; AUTO placement picks
 * the side with the most free space. egui_popover_set_arrow toggles the
 * pointer arrow. egui_popover_rect returns the screen rect.
 *
 * egui_drawer_open slides a drawer from the given edge; the _animated
 * variants add a slide transition (duration_ms).
 *
 * egui_menu_open opens a context menu at screen position (x, y) with the
 * given item array. egui_menu_level_rect returns the rect of cascade
 * level `level`. egui_menu_depth returns how many levels are open.
 *
 * egui_menubar_set_menus installs the menubar menus on a TAG_MENUBAR node.
 *
 * egui_set_on_context_menu / egui_input_context_menu handle long-press
 * context-menu dispatch.
 *
 * egui_set_tooltip / get_tooltip / tooltip_rect manage hover tooltips.
 *
 * egui_toast_show displays an auto-dismissing toast; egui_toast_hide
 * dismisses it early.
 *
 * egui_tick advances all time-based state: toasts, animations, LED
 * blinking, drawer slides. Call once per frame with the frame delta.
 * Returns true if any state changed (a repaint may be needed). */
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

/* Pure-integer easing animations (driven by egui_tick).
 *
 * egui_ease_eval returns the interpolated value at elapsed_ms along a
 * start_val -> end_val path using the given easing curve. No context
 * needed; a free function.
 *
 * egui_anim_start registers an animation on (node, tag). Advances each
 * tick; calls on_step with the interpolated value and on_done at the end.
 * Returns true if a slot was available.
 *
 * egui_anim_stop cancels one (node, tag); egui_anim_stop_node cancels
 * all animations on a node.
 *
 * egui_anim_is_running queries whether (node, tag) has an active anim. */
int32_t egui_ease_eval(GuiEase ease, int32_t start_val, int32_t end_val,
                       uint32_t elapsed_ms, uint32_t duration_ms);
bool egui_anim_start(GuiCtx *ctx, GuiIdx node, uint16_t tag,
                     int32_t start_val, int32_t end_val, uint32_t duration_ms,
                     GuiEase ease, GuiAnimStepFn on_step, GuiAnimDoneFn on_done);
void egui_anim_stop(GuiCtx *ctx, GuiIdx node, uint16_t tag);
void egui_anim_stop_node(GuiCtx *ctx, GuiIdx node);
bool egui_anim_is_running(const GuiCtx *ctx, GuiIdx node, uint16_t tag);

/* Tabs widget (TAG_TABS).
 *
 * egui_tabs_set_items installs the tab labels and initial active tab.
 * Returns true if a slot was available.
 *
 * egui_tabs_set_panels maps each tab to a child node.
 *
 * egui_tabs_get_active / set_active read/write the active tab.
 *
 * egui_tabs_set_flags / get_flags manage EGUI_TABS_* flags.
 *
 * egui_tabs_set_on_change / set_on_close register callbacks.
 *
 * egui_tabs_set_scroll / get_scroll manage horizontal scroll of the strip.
 *
 * egui_tabs_scroll_info returns the viewport rect, prev/next arrow rects,
 * and the max scroll value.
 *
 * egui_tabs_item_rect returns the screen rect of a tab header and its
 * close button (if any). */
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

/* Custom canvas widget (TAG_CANVAS) & 2D integer vector primitives.
 *
 * egui_canvas_set_draw registers the user draw callback for the canvas.
 *
 * The egui_draw_* primitives write into a tile buffer (buf, stride)
 * clipped by `clip` within the tile `tile`. All coordinates are screen
 * pixels. `color` is the fill/stroke color.
 *
 * egui_draw_rect fills a rectangle.
 *
 * egui_draw_rrect fills a rounded rectangle.
 *
 * egui_draw_rrect_border strokes a rounded rectangle border.
 *
 * egui_draw_line draws a line segment with integer thickness.
 *
 * egui_draw_circle draws (filled or stroked) a circle.
 *
 * egui_draw_arc draws an arc segment (degrees, 0=up, clockwise). */
bool egui_canvas_set_draw(GuiCtx *ctx, GuiIdx idx, GuiCanvasDrawFn on_draw);
void egui_draw_rect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    GuiRect r, GuiColor color);
void egui_draw_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     GuiRect r, uint8_t radius, GuiColor color);
void egui_draw_rrect_border(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            GuiRect r, uint8_t radius, uint8_t border_w, GuiColor color);
void egui_draw_shadow_rrect(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                            GuiRect r, uint8_t radius, uint8_t elevation);
void egui_paint_icon(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                     GuiRect box, GuiIconId icon, GuiColor color);
void egui_draw_line(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                    int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t thickness,
                    GuiColor color);
void egui_draw_circle(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                      int16_t cx, int16_t cy, int16_t radius, GuiColor color, bool filled);
void egui_draw_arc(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                   int16_t cx, int16_t cy, int16_t radius, uint8_t thickness,
                   int16_t start_deg, int16_t sweep_deg, GuiColor color);

/* Virtualized list / multi-column table widget (TAG_LIST).
 *
 * egui_list_configure sets the row count, row height and the cell text
 * provider. Returns true if a slot was available.
 *
 * egui_list_set_columns installs the column headers and widths.
 *
 * egui_list_set_row_count / set_selected / get_selected manage the
 * virtual row count and single-row selection.
 *
 * egui_list_scroll_to_row scrolls so the given row is visible.
 *
 * egui_list_set_scroll / get_scroll read/write the scroll position.
 *
 * egui_list_set_callbacks registers on_select and on_activate.
 *
 * egui_list_set_sort / get_sort_col / get_sort_dir manage column sort.
 *
 * egui_list_set_resizable toggles column-resize handles.
 *
 * egui_list_set_draw_cell installs a custom cell painter.
 *
 * egui_list_set_multi_select / is_row_selected / toggle_row_selected /
 * clear_selection / get_selected_count manage multi-row selection.
 *
 * egui_list_col_rects fills out_x/out_w arrays with the current column
 * x-positions and widths (returns the number of columns).
 *
 * egui_list_viewport returns the list body rect and max scroll value.
 *
 * egui_scrollbar_rects / scrollbar_h_rects return the track and thumb
 * screen rects for vertical/horizontal scrollbars. */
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

/* Splitter container (TAG_SPLITTER).
 *
 * egui_splitter_configure sets orientation (EGUI_SPLIT_HORIZONTAL/VERTICAL)
 * and initial ratio (0..1000 permille). Returns true if a slot was
 * available.
 *
 * egui_splitter_set_ratio / get_ratio read/write the split position.
 *
 * egui_splitter_set_min_sizes sets the minimum pane sizes.
 *
 * egui_splitter_set_sash_size sets the sash thickness in px.
 *
 * egui_splitter_set_on_change registers the ratio-change callback.
 *
 * egui_splitter_reset restores the default ratio.
 *
 * egui_splitter_sash_rect returns the sash screen rect. */
bool egui_splitter_configure(GuiCtx *ctx, GuiIdx idx, uint8_t orientation, int16_t ratio);
void egui_splitter_set_ratio(GuiCtx *ctx, GuiIdx idx, int16_t ratio);
int16_t egui_splitter_get_ratio(const GuiCtx *ctx, GuiIdx idx);
void egui_splitter_set_min_sizes(GuiCtx *ctx, GuiIdx idx, int16_t min_a, int16_t min_b);
void egui_splitter_set_sash_size(GuiCtx *ctx, GuiIdx idx, int16_t sash_size);
void egui_splitter_set_on_change(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_change)(GuiIdx node, int16_t ratio, void *user));
void egui_splitter_reset(GuiCtx *ctx, GuiIdx idx);
bool egui_splitter_sash_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_sash);

/* Accordion container (TAG_ACCORDION).
 *
 * egui_accordion_set_sections installs the section titles and panel nodes.
 * Returns true if a slot was available.
 *
 * egui_accordion_set_flags / get_flags manage EGUI_ACCORDION_* flags.
 *
 * egui_accordion_set_expanded / is_expanded / toggle manage section state.
 *
 * egui_accordion_set_header_height sets the header row height.
 *
 * egui_accordion_set_on_toggle registers the section-toggle callback.
 *
 * egui_accordion_header_rect returns the screen rect of a section header. */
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

/* Virtualized tree view widget (TAG_TREE).
 *
 * egui_tree_set_items installs the flat pre-order item array.
 * Returns true if a slot was available.
 *
 * egui_tree_set_row_height / set_indent configure row geometry.
 *
 * egui_tree_set_selected / get_selected manage item selection.
 *
 * egui_tree_set_expanded / is_expanded / toggle manage expansion state.
 *
 * egui_tree_set_scroll / get_scroll / scroll_to_item manage scrolling.
 *
 * egui_tree_visible_count returns how many items are currently visible.
 *
 * egui_tree_set_callbacks registers on_select, on_toggle, on_activate.
 *
 * egui_tree_viewport returns the body rect and max scroll.
 *
 * egui_tree_item_rect returns the row and chevron screen rects. */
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

/* Multi-line scrollable textarea widget (TAG_TEXTAREA).
 *
 * egui_textarea_bind attaches a caller-owned buffer; returns true if a
 * slot was available. `placeholder` may be NULL.
 *
 * egui_textarea_set_text / get_text read/write the text content.
 *
 * egui_textarea_set_flags / get_flags manage EGUI_TEXTAREA_* flags.
 *
 * egui_textarea_set_caret / get_caret read/write the caret byte offset.
 *
 * egui_textarea_get_selection returns the byte-offset selection range.
 *
 * egui_textarea_set_scroll / get_scroll manage vertical scroll.
 *
 * egui_textarea_set_on_change registers the text-change callback.
 *
 * egui_textarea_viewport returns the body rect and max scroll. */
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
void egui_textarea_set_on_submit(GuiCtx *ctx, GuiIdx idx,
                                 void (*on_submit)(GuiIdx node, const char *text, void *user));
bool egui_textarea_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                            int32_t *out_max_scroll);
bool egui_textarea_is_at_bottom(const GuiCtx *ctx, GuiIdx idx);
void egui_textarea_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx);
bool egui_textarea_append(GuiCtx *ctx, GuiIdx idx, const char *utf8, bool follow_bottom);
bool egui_textarea_undo(GuiCtx *ctx, GuiIdx idx);
bool egui_textarea_redo(GuiCtx *ctx, GuiIdx idx);
bool egui_textarea_can_undo(const GuiCtx *ctx, GuiIdx idx);
bool egui_textarea_can_redo(const GuiCtx *ctx, GuiIdx idx);
void egui_textarea_clear_history(GuiCtx *ctx, GuiIdx idx);
bool egui_textarea_caret_rect(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_rect);
bool egui_textarea_replace_range(GuiCtx *ctx, GuiIdx idx, uint16_t start, uint16_t end,
                                 const char *utf8);
void egui_textarea_set_auto_grow(GuiCtx *ctx, GuiIdx idx, bool enable,
                                 uint8_t min_rows, uint8_t max_rows);

/* On-screen virtual keyboard widget (TAG_KEYBOARD).
 *
 * egui_keyboard_configure sets the initial mode and target node.
 * Returns true if a slot was available.
 *
 * egui_keyboard_set_mode / get_mode switch between layouts.
 *
 * egui_keyboard_set_target / get_target redirect input to another node.
 *
 * egui_keyboard_set_flags / get_flags manage EGUI_KB_* flags.
 *
 * egui_keyboard_set_callbacks registers on_key and on_submit.
 *
 * egui_keyboard_row_count / col_count query the layout geometry for a mode.
 *
 * egui_keyboard_key_label returns the text of a key in a given position.
 *
 * egui_keyboard_key_rect returns the screen rect of a key position. */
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

/* Touch-friendly roller picker wheel widget (TAG_ROLLER).
 *
 * egui_roller_set_options installs the option array and initial selection.
 * Returns true if a slot was available.
 *
 * egui_roller_set_selected / get_selected read/write the selection.
 *
 * egui_roller_set_visible_rows sets how many rows the wheel shows.
 *
 * egui_roller_set_flags / get_flags manage EGUI_ROLLER_* flags.
 *
 * egui_roller_set_on_change registers the selection-change callback.
 *
 * egui_roller_row_rect returns the screen rect of a visible row
 * (rel_row: 0 = top, centered on selected). */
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

/* Swipeable multi-page carousel container (TAG_PAGEVIEW).
 *
 * egui_pageview_configure sets the initial flags; returns true if a
 * slot was available. Children are the pages.
 *
 * egui_pageview_set_page / get_page read/write the current page.
 *
 * egui_pageview_scroll_to animates to a page over duration_ms.
 *
 * egui_pageview_get_count returns the number of child pages.
 *
 * egui_pageview_set_flags / get_flags manage EGUI_PV_* flags.
 *
 * egui_pageview_set_on_change registers the page-change callback.
 *
 * egui_pageview_dot_rect returns the indicator-dot rect for a page. */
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

/* Circular arc dial/knob widget (TAG_ARC).
 *
 * egui_arc_configure sets the value range and initial value.
 * Returns true if a slot was available.
 *
 * egui_arc_set_value / get_value read/write the current value.
 *
 * egui_arc_set_angles sets the arc start angle and sweep (degrees).
 *
 * egui_arc_set_thickness sets the ring thickness in px.
 *
 * egui_arc_set_flags / get_flags manage EGUI_ARC_* flags.
 *
 * egui_arc_set_on_change registers the value-change callback.
 *
 * egui_arc_geometry returns the center, radius and thumb position. */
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

/* Status indicator LED widget (TAG_LED).
 *
 * egui_led_configure sets the initial color, on-state and brightness.
 * Returns true if a slot was available.
 *
 * egui_led_set_on / is_on read/write the lit state.
 *
 * egui_led_set_color / get_color read/write the LED color.
 *
 * egui_led_set_brightness / get_brightness read/write the intensity
 * (0-255, affects rendered alpha).
 *
 * egui_led_set_blink enables a periodic blink with the given period.
 * A period of 0 disables blinking. */
bool egui_led_configure(GuiCtx *ctx, GuiIdx idx, GuiColor color, bool on, uint8_t brightness);
void egui_led_set_on(GuiCtx *ctx, GuiIdx idx, bool on);
bool egui_led_is_on(const GuiCtx *ctx, GuiIdx idx);
void egui_led_set_color(GuiCtx *ctx, GuiIdx idx, GuiColor color);
GuiColor egui_led_get_color(const GuiCtx *ctx, GuiIdx idx);
void egui_led_set_brightness(GuiCtx *ctx, GuiIdx idx, uint8_t brightness);
uint8_t egui_led_get_brightness(const GuiCtx *ctx, GuiIdx idx);
void egui_led_set_blink(GuiCtx *ctx, GuiIdx idx, uint16_t period_ms);

/* Multi-series integer chart widget (TAG_CHART).
 *
 * egui_chart_configure sets the chart type, y-range and flags.
 * Returns true if a slot was available.
 *
 * egui_chart_set_series installs a data series (values + count + color).
 *
 * egui_chart_clear_series removes a series.
 *
 * egui_chart_set_type / get_type switch the chart type (line, bar, etc.).
 *
 * egui_chart_set_range sets the y-axis range.
 *
 * egui_chart_set_grid sets the horizontal/vertical grid line count.
 *
 * egui_chart_set_flags / get_flags manage EGUI_CHART_* flags.
 *
 * egui_chart_set_selected / get_selected manage the active data point.
 *
 * egui_chart_set_on_select registers the point-select callback.
 *
 * egui_chart_plot_rect returns the plot area rect and effective y-range.
 *
 * egui_chart_point_pos returns the screen position of a data point. */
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

/* Instrument dial / gauge widget (TAG_GAUGE).
 *
 * egui_gauge_configure sets the value range and initial value.
 * Returns true if a slot was available.
 *
 * egui_gauge_set_value / get_value read/write the current value.
 *
 * egui_gauge_animate_to animates the needle to a target value.
 *
 * egui_gauge_set_angles sets the gauge arc start and sweep.
 *
 * egui_gauge_set_ticks sets the major and minor tick counts.
 *
 * egui_gauge_set_zone adds a colored zone (from_val to to_val).
 *
 * egui_gauge_clear_zones removes all zones.
 *
 * egui_gauge_set_unit sets the unit label text.
 *
 * egui_gauge_set_needle_color sets the needle color.
 *
 * egui_gauge_set_flags / get_flags manage EGUI_GAUGE_* flags.
 *
 * egui_gauge_geometry returns the center, radius and needle tip position. */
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

/* Editable filterable combobox dropdown widget (TAG_COMBOBOX).
 *
 * egui_combobox_bind attaches a text buffer; returns true if a slot
 * was available.
 *
 * egui_combobox_set_items installs the dropdown item list.
 *
 * egui_combobox_set_text / get_text read/write the text field.
 *
 * egui_combobox_set_selected / get_selected manage the selected item.
 *
 * egui_combobox_set_flags / get_flags manage EGUI_CBO_* flags.
 *
 * egui_combobox_open / close / is_open manage the popup state.
 *
 * egui_combobox_filtered_count returns how many items match the filter.
 *
 * egui_combobox_filtered_item returns the item at visible index.
 *
 * egui_combobox_popup_rect returns the popup screen rect, row height
 * and visible item count.
 *
 * egui_combobox_set_callbacks registers on_select and on_change. */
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

/* Calendar datepicker widget (TAG_DATEPICKER).
 *
 * egui_datepicker_configure sets the initial date; returns true if a
 * slot was available.
 *
 * egui_datepicker_set_date / get_date read/write the selected date.
 *
 * egui_datepicker_set_view / get_view manage the visible month.
 *
 * egui_datepicker_set_bounds sets the min/max selectable dates.
 *
 * egui_datepicker_set_on_change registers the date-change callback.
 *
 * egui_datepicker_nav_rect returns the rect of the prev/next month button.
 *
 * egui_datepicker_day_rect returns the rect of a specific day cell. */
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

/* Integer HSV/RGB/swatch colorpicker widget (TAG_COLORPICKER).
 *
 * egui_colorpicker_configure sets the initial color and flags;
 * returns true if a slot was available.
 *
 * egui_colorpicker_set_color / get_color read/write the color.
 *
 * egui_colorpicker_set_hsv / get_hsv read/write in HSV space
 * (hue 0-360, sat/val 0-255).
 *
 * egui_colorpicker_set_swatches installs the swatch row.
 *
 * egui_colorpicker_set_flags / get_flags manage EGUI_CP_* flags.
 *
 * egui_colorpicker_set_on_change registers the color-change callback.
 *
 * egui_colorpicker_rects returns the SV plane, hue bar and preview
 * screen rects.
 *
 * egui_colorpicker_swatch_rect returns the rect of a swatch. */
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

/* Segmented control, chip, breadcrumb and pagination widgets.
 *
 * egui_segmented_set_options installs the option labels and initial
 * selection. Returns true if a slot was available.
 *
 * egui_segmented_set_selected / get_selected read/write the active
 * segment.
 *
 * egui_segmented_set_on_change registers the segment-change callback.
 *
 * egui_segmented_item_rect returns the screen rect of a segment.
 *
 * egui_chip_set_flags manages the chip flags.
 *
 * egui_chip_set_checked / is_checked read/write the checked state.
 *
 * egui_chip_set_on_close registers the close-button callback.
 *
 * egui_chip_close_rect returns the close-button screen rect.
 *
 * egui_breadcrumb_set_items installs the breadcrumb path segments.
 *
 * egui_breadcrumb_set_separator sets the separator string.
 *
 * egui_breadcrumb_set_on_select registers the segment-click callback.
 *
 * egui_breadcrumb_item_rect returns the screen rect of a segment.
 *
 * egui_pagination_set_total sets the total page count and current page.
 *
 * egui_pagination_set_page / get_page read/write the current page.
 *
 * egui_pagination_set_on_change registers the page-change callback.
 *
 * egui_pagination_btn_rect returns the screen rect of a button by id. */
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

/* Virtualized 2D tile gridview widget (TAG_GRIDVIEW).
 *
 * egui_gridview_set_model sets the item count and label provider.
 * Returns true if a slot was available.
 *
 * egui_gridview_set_cell_size sets cell dimensions and gap.
 *
 * egui_gridview_set_cols sets the column count.
 *
 * egui_gridview_set_draw_cell installs a custom cell painter.
 *
 * egui_gridview_set_on_select / set_on_activate register callbacks.
 *
 * egui_gridview_set_selected / get_selected manage the selection.
 *
 * egui_gridview_set_scroll / get_scroll manage vertical scroll.
 *
 * egui_gridview_scroll_to scrolls to make an item visible.
 *
 * egui_gridview_effective_cols returns the actual column count.
 *
 * egui_gridview_viewport returns the body rect and max scroll.
 *
 * egui_gridview_item_rect returns the screen rect of an item. */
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

/* Inline rich text, MessageBox overlay & platform file-dialog hook.
 *
 * egui_richtext_set_spans installs the rich-text span array.
 * Returns true if a slot was available.
 *
 * egui_richtext_set_on_link registers the link-click callback.
 *
 * egui_richtext_hit_link returns the link_id under (x, y) or -1.
 *
 * egui_msgbox_open shows a message box with the given button mask.
 *
 * egui_msgbox_close / is_open manage the message-box state.
 *
 * egui_msgbox_rect / button_rect return screen rects.
 *
 * egui_set_file_dialog_handler installs the platform file-dialog handler.
 *
 * egui_open_file_dialog requests a file dialog; returns true if the
 * user confirmed. */
bool egui_richtext_set_spans(GuiCtx *ctx, GuiIdx idx, const GuiRichSpan *spans, uint16_t count);
void egui_richtext_set_on_link(GuiCtx *ctx, GuiIdx idx,
                               void (*on_link)(GuiIdx node, uint16_t link_id, void *user));
int32_t egui_richtext_hit_link(const GuiCtx *ctx, GuiIdx idx, int16_t x, int16_t y);
void egui_richtext_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_richtext_get_flags(const GuiCtx *ctx, GuiIdx idx);
bool egui_richtext_get_selection(const GuiCtx *ctx, GuiIdx idx,
                                 uint32_t *out_start, uint32_t *out_end);
void egui_richtext_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start, uint32_t end);
void egui_richtext_clear_selection(GuiCtx *ctx, GuiIdx idx);
uint16_t egui_richtext_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out, uint16_t cap);

/* Virtualized variable-height streaming AI document widget (TAG_DOCVIEW) &
 * zero-malloc incremental Markdown parser. */
bool egui_docview_set_blocks(GuiCtx *ctx, GuiIdx idx, const GuiDocBlock *blocks, uint32_t count);
void egui_docview_notify_changed(GuiCtx *ctx, GuiIdx idx, bool follow_bottom);
void egui_docview_set_flags(GuiCtx *ctx, GuiIdx idx, uint8_t flags);
uint8_t egui_docview_get_flags(const GuiCtx *ctx, GuiIdx idx);
void egui_docview_set_on_copy_code(GuiCtx *ctx, GuiIdx idx,
                                   void (*on_copy_code)(GuiIdx node, uint32_t block_idx,
                                                        const char *code, uint32_t len,
                                                        void *user));
void egui_docview_set_on_toggle_block(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_toggle_block)(GuiIdx node, uint32_t block_idx,
                                                              bool collapsed, void *user));
void egui_docview_set_on_link_click(GuiCtx *ctx, GuiIdx idx,
                                    void (*on_link_click)(GuiIdx node, uint32_t block_idx,
                                                          const char *url, uint32_t url_len,
                                                          const char *label, uint32_t label_len,
                                                          void *user));
void egui_docview_set_on_block_action(GuiCtx *ctx, GuiIdx idx,
                                      void (*on_block_action)(GuiIdx node, uint32_t block_idx,
                                                              uint32_t block_id, uint32_t action_id,
                                                              void *user));
bool egui_docview_action_btn_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                  uint8_t action_idx, GuiRect *out_rect);
void egui_docview_set_scroll(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
void egui_docview_scroll_to(GuiCtx *ctx, GuiIdx idx, int32_t scroll_y);
int32_t egui_docview_get_scroll(const GuiCtx *ctx, GuiIdx idx);
void egui_docview_scroll_to_bottom(GuiCtx *ctx, GuiIdx idx);
bool egui_docview_is_at_bottom(const GuiCtx *ctx, GuiIdx idx);
bool egui_docview_viewport(const GuiCtx *ctx, GuiIdx idx, GuiRect *out_body,
                           int32_t *out_max_scroll, int32_t *out_total_h);
bool egui_docview_block_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx, GuiRect *out_rect);
bool egui_docview_copy_btn_rect(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx,
                                GuiRect *out_rect);
bool egui_docview_is_block_collapsed(const GuiCtx *ctx, GuiIdx idx, uint32_t block_idx);
void egui_docview_set_block_collapsed(GuiCtx *ctx, GuiIdx idx, uint32_t block_idx, bool collapsed);
bool egui_docview_get_selection(const GuiCtx *ctx, GuiIdx idx, uint32_t *out_start_block,
                                uint32_t *out_start_off, uint32_t *out_end_block,
                                uint32_t *out_end_off);
void egui_docview_set_selection(GuiCtx *ctx, GuiIdx idx, uint32_t start_block, uint32_t start_off,
                                uint32_t end_block, uint32_t end_off);
void egui_docview_clear_selection(GuiCtx *ctx, GuiIdx idx);
uint32_t egui_docview_copy_selection(const GuiCtx *ctx, GuiIdx idx, char *out, uint32_t cap);
uint32_t egui_md_parse_blocks(const char *src, uint32_t len, GuiDocBlock *out_blocks,
                              uint32_t max_blocks);

void egui_msgbox_open(GuiCtx *ctx, const char *title, const char *message,
                      uint8_t buttons_mask, void (*on_result)(uint8_t button, void *user));
void egui_msgbox_close(GuiCtx *ctx);
bool egui_msgbox_is_open(const GuiCtx *ctx);
bool egui_msgbox_rect(const GuiCtx *ctx, GuiRect *out_rect);
bool egui_msgbox_button_rect(const GuiCtx *ctx, uint8_t button, GuiRect *out_rect);

/* Stage 8: Command Palette (Ctrl+K) & Prompt Autocomplete Popup overlays. */
void egui_cmdpalette_open(GuiCtx *ctx, const GuiCmdItem *items, uint16_t count,
                          const char *placeholder, GuiCmdSelectFn on_select,
                          void (*on_close)(void *user));
void egui_cmdpalette_close(GuiCtx *ctx);
bool egui_cmdpalette_is_open(const GuiCtx *ctx);
void egui_cmdpalette_set_query(GuiCtx *ctx, const char *query);
const char *egui_cmdpalette_get_query(const GuiCtx *ctx);
uint16_t egui_cmdpalette_match_count(const GuiCtx *ctx);
int16_t egui_cmdpalette_selected_item(const GuiCtx *ctx);
bool egui_cmdpalette_rect(const GuiCtx *ctx, GuiRect *out_rect);
bool egui_cmdpalette_item_rect(const GuiCtx *ctx, uint16_t visible_row, GuiRect *out_rect);

void egui_autocomplete_open(GuiCtx *ctx, GuiIdx owner_node, GuiRect anchor,
                            const char *header, const GuiAutoItem *items, uint16_t count,
                            const char *filter, GuiAutoSelectFn on_select,
                            void (*on_close)(void *user));
void egui_autocomplete_update(GuiCtx *ctx, GuiRect anchor, const char *filter);
void egui_autocomplete_close(GuiCtx *ctx);
bool egui_autocomplete_is_open(const GuiCtx *ctx);
uint16_t egui_autocomplete_match_count(const GuiCtx *ctx);
int16_t egui_autocomplete_selected_item(const GuiCtx *ctx);
bool egui_autocomplete_rect(const GuiCtx *ctx, GuiRect *out_rect);
bool egui_autocomplete_item_rect(const GuiCtx *ctx, uint16_t visible_row, GuiRect *out_rect);

void egui_set_file_dialog_handler(GuiCtx *ctx, GuiFileDialogFn handler, void *user);
bool egui_open_file_dialog(GuiCtx *ctx, const GuiFileDialogOpts *opts,
                           char *out_path, uint16_t out_cap);

/* Rendering: paints the dirty region into tile buffers.
 *
 * egui_render_frame renders all dirty tiles in the ctx.
 *
 * egui_render_rect renders a specific screen rect. */
void egui_render_frame(GuiCtx *ctx, GuiColor *tile_bufs[2]);
void egui_render_rect(GuiCtx *ctx, GuiRect r, GuiColor *tile_bufs[2]);

/* Text measurement and paint.
 *
 * egui_text_width returns the pixel width of a string at the font's
 * current size (uses the static atlas only, no ctx needed). */
uint16_t egui_text_width(const GuiFont *f, const char *s);
void egui_measure_text(const GuiCtx *ctx, const char *s, uint8_t font_size, int16_t *w, int16_t *h);
void egui_measure_text_wrapped(const GuiCtx *ctx, const char *s, uint8_t font_size,
                               int16_t max_w, int16_t *w, int16_t *h);
int16_t egui_font_line_height(const GuiCtx *ctx, uint8_t font_size);
/* buf holds the tile whose top-left screen pixel is `tile`->x1/y1;
 * `clip` is a screen-space rect (already inside the tile) that bounds
 * every write.
 *
 * egui_paint_text renders a node's text using a specific font.
 *
 * egui_paint_text_ex renders a node's text using the ctx's active font.
 *
 * egui_paint_str_in_rect renders a raw string in a box with alignment.
 *
 * egui_paint_str_wrapped renders a raw string with word-wrap.
 *
 * egui_paint_input renders an input node with caret and selection. */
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
/* Intrinsic content size of a node: text box or sum of its children + padding. */
void egui_measure(const GuiCtx *ctx, GuiIdx idx, int16_t *w, int16_t *h);

/* HAL helpers shared by real ports and the PC simulator.
 *
 * egui_hal_fill_rect fills a screen-space rectangle in the tile buffer.
 *
 * egui_hal_draw_hline draws a horizontal line in the tile buffer. */
void egui_hal_fill_rect(GuiColor *buf, int16_t stride, GuiRect r, GuiColor c);
void egui_hal_draw_hline(GuiColor *buf, int16_t stride, int16_t x1, int16_t x2, int16_t y, GuiColor c);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_H */