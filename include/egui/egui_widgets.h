/*
 * egui_widgets.h - per-widget slot descriptors, overlay state structs,
 * callback typedefs, and GuiCtx definition for eGUI.
 */
#ifndef EGUI_WIDGETS_H
#define EGUI_WIDGETS_H

#include "egui/egui_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* TAG_INPUT slot flags. */
#define EGUI_INPUT_PASSWORD 0x01u /* render all characters as dots */
#define EGUI_INPUT_READONLY 0x02u /* no editing; display only */

/* Codepoint filter for single-line inputs: return false to reject the key. */
typedef bool (*GuiInputFilterFn)(uint32_t codepoint, void *user);

/* Global keyboard shortcut callback (registered via egui_set_on_shortcut).
 * Return true if the shortcut was consumed and should not reach widgets. */
typedef bool (*GuiShortcutFn)(GuiKey key, uint8_t mods, void *user);

/* Drag & Drop event kinds dispatched to GuiDndFn. */
typedef enum {
    EGUI_DND_START = 0,
    EGUI_DND_MOVE = 1,
    EGUI_DND_DROP = 2,
    EGUI_DND_CANCEL = 3
} GuiDndEvent;

/* Drag & Drop callback. For EGUI_DND_MOVE, return true when `target` accepts the drop. */
typedef bool (*GuiDndFn)(GuiIdx source, GuiIdx target, GuiDndEvent ev,
                         int16_t x, int16_t y, uint32_t payload_id,
                         void *payload_ptr, void *user);

/* Zero-malloc Drag & Drop engine state (embedded in GuiCtx). */
typedef struct {
    bool active;
    bool pending;
    bool accepted;
    GuiIdx source;
    GuiIdx target;
    int16_t start_x;
    int16_t start_y;
    int16_t cur_x;
    int16_t cur_y;
    uint32_t payload_id;
    void *payload_ptr;
    char label[EGUI_DND_LABEL_CAP];
    GuiDndFn on_dnd;
} GuiDndState;

/* Single-line text input state (TAG_INPUT). Bound with egui_input_bind;
 * caret / sel_anchor / len are byte offsets into buf (not codepoints). */
typedef struct {
    GuiIdx node;             /* owning node index */
    char *buf;               /* caller-owned NUL-terminated UTF-8 buffer */
    uint16_t cap;            /* buf capacity in bytes, including NUL */
    uint16_t len;            /* current string length in bytes */
    uint16_t caret;          /* caret byte offset, 0..len */
    uint16_t sel_anchor;     /* selection anchor byte offset (sel_anchor..caret) */
    int16_t scroll_x;        /* horizontal scroll offset in px */
    uint8_t flags;           /* EGUI_INPUT_* flags */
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
    uint8_t dual;          /* 1 = dual-thumb range slider */
    uint8_t active_thumb;  /* 0 = low thumb, 1 = high thumb (dual mode) */
    void (*on_change)(GuiIdx node, int16_t value, void *user);
    void (*on_range_change)(GuiIdx node, int16_t low, int16_t high, void *user);
} GuiRangeSlot;

/* Dropdown select state (TAG_SELECT): an NUL-terminated option string array. */
typedef struct {
    GuiIdx node;                /* owning node index */
    const char *const *options; /* option label array, `count` entries */
    uint16_t count;             /* number of options */
    uint16_t selected;          /* currently selected option index */
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiSelectSlot;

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

/* Modal dialog stack entry (stored in GuiCtx.modal_stack). `prev_focus`
 * restores keyboard focus when this modal pops. */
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
    bool show_arrow;         /* draw the pointer arrow toward the anchor */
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
    bool closing;            /* a close animation is in flight */
    int16_t size_px;         /* drawer thickness in px */
    int16_t anim_offset;     /* current animation offset in px */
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
    uint8_t flags;            /* EGUI_MENU_* flags */
    const char *shortcut;     /* optional shortcut hint, e.g. "Ctrl+S" */
    const struct GuiMenuItem *submenu;
    uint16_t submenu_count;   /* number of items in `submenu` */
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
    uint16_t scroll_item;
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

/* TAG_MENUBAR slot: the static menu definitions plus open/hover state. */
typedef struct {
    GuiIdx node;                 /* owning menubar node */
    const GuiMenubarMenu *menus; /* top-level menu definitions */
    uint16_t count;              /* number of menus */
    int16_t hover_idx;           /* top-level menu under the pointer */
    int16_t open_idx;            /* menu with its dropdown open */
    GuiMenubarSelectFn on_select;
} GuiMenubarSlot;

/* Open context menu state (stored in GuiCtx.menu). */
typedef struct {
    const GuiMenuItem *items;   /* first-level items */
    uint16_t count;
    int16_t x, y;               /* top-left screen position */
    int16_t hover_item;         /* hovered item in the current level */
    bool open;                  /* menu visible */
    void (*on_select)(uint16_t index, void *user);
    uint8_t depth;              /* number of open levels */
    GuiMenuLevel sub[EGUI_MENU_MAX_DEPTH - 1];
    GuiIdx owner_menubar;       /* menubar node that opened this menu, if any */
    int16_t owner_bar_idx;      /* index of the top-level menu item */
    uint16_t scroll_item;       /* first visible item index when menu overflows */
    void (*on_select_path)(const uint16_t *path, uint8_t depth, void *user);
} GuiMenuState;

/* Auto-dismissing toast notification state (stored in GuiCtx.toast). */
typedef struct {
    char text[96];            /* message text */
    uint8_t kind;             /* GuiToastKind */
    uint32_t remaining_ms;    /* time left before auto-hide */
    uint16_t elapsed_ms;      /* time since shown (for entrance slide/fade) */
    uint16_t total_ms;        /* initial duration_ms */
    bool visible;             /* currently on screen */
} GuiToastState;

/* TAG_TABS slot flags. */
#define EGUI_TABS_CLOSABLE   0x01u /* each tab shows a close button */
#define EGUI_TABS_VERTICAL   0x02u /* tabs stacked vertically */
#define EGUI_TABS_SCROLLABLE 0x04u /* tab strip scrolls horizontally */

/* Tab strip state (TAG_TABS). */
typedef struct {
    GuiIdx node;                  /* owning node index */
    const char *const *labels;    /* tab header labels */
    uint16_t count;               /* number of tabs */
    uint16_t active;              /* active tab index */
    int16_t hover_tab;            /* hovered tab (-1 = none) */
    int16_t hover_close;          /* hovered tab's close button (-1 = none) */
    uint8_t flags;                /* EGUI_TABS_* flags */
    int16_t scroll_offset;        /* horizontal scroll of the tab strip */
    const GuiIdx *panels;         /* child node per tab */
    uint16_t panel_count;         /* number of panels */
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
    void (*on_close)(GuiIdx node, uint16_t index, void *user);
} GuiTabsSlot;

/* Integer easing curves used by the pure-integer animation engine. */
typedef enum {
    EGUI_EASE_LINEAR = 0,
    EGUI_EASE_OUT_QUAD = 1,
    EGUI_EASE_IN_OUT_QUAD = 2
} GuiEase;

typedef void (*GuiAnimStepFn)(struct GuiCtx *ctx, GuiIdx node, int32_t value, void *user);
typedef void (*GuiAnimDoneFn)(struct GuiCtx *ctx, GuiIdx node, void *user);

/* One running animation. Identifications are (node, tag). */
typedef struct {
    GuiIdx node;                 /* node being animated */
    uint8_t ease;                /* GuiEase */
    uint8_t active;              /* 1 while running */
    uint16_t tag;                /* user tag for (node, tag) lookup */
    uint16_t gen;                /* generation ID to guard tick slot reuse */
    int32_t start_val;
    int32_t end_val;
    uint32_t elapsed_ms;         /* time advanced by egui_tick */
    uint32_t duration_ms;        /* total animation duration */
    GuiAnimStepFn on_step;
    GuiAnimDoneFn on_done;
} GuiAnimSlot;

/* Custom canvas draw callback (TAG_CANVAS). */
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

typedef void (*GuiListCellFn)(GuiIdx node, uint32_t row, uint8_t col,
                              char *buf, uint16_t cap, void *user);

typedef bool (*GuiListDrawCellFn)(const struct GuiCtx *ctx, GuiIdx node, uint32_t row,
                                  uint8_t col, GuiColor *buf, int16_t stride,
                                  const GuiRect *tile, const GuiRect *clip, GuiRect cell_rect,
                                  bool selected, void *user);

/* Virtualized table state (TAG_LIST). */
typedef struct {
    GuiIdx node;                       /* owning node index */
    uint32_t row_count;                /* total (virtual) rows */
    uint8_t col_count;                 /* number of columns */
    int8_t sort_col;                   /* sorted column index (-1 = none) */
    uint8_t sort_dir;                  /* GuiSortDir of sort_col */
    bool resizable;                    /* column dividers can be dragged */
    bool multi_select;                 /* multi-row selection enabled */
    uint16_t multi_count;              /* number of entries in multi_rows */
    uint32_t multi_rows[EGUI_LIST_MAX_MULTI]; /* multi-selected row indices */
    int16_t row_height;                /* px height per row */
    int16_t header_height;             /* px height of the header row */
    const char *const *headers;        /* column header labels */
    uint16_t col_widths[EGUI_LIST_MAX_COLS]; /* column widths in px */
    int32_t scroll_y;                  /* vertical scroll in px */
    int32_t scroll_x;                  /* horizontal scroll in px */
    int32_t selected_row;              /* single-selected row (-1 = none) */
    int32_t hover_row;                 /* hovered row (-1 = none) */
    GuiListCellFn get_cell;
    GuiListDrawCellFn draw_cell;
    void (*on_select)(GuiIdx node, uint32_t row, void *user);
    void (*on_activate)(GuiIdx node, uint32_t row, void *user);
    void (*on_header_click)(GuiIdx node, uint8_t col, void *user);
} GuiListSlot;

/* Splitter orientation (GuiSplitterSlot.orientation). */
#define EGUI_SPLIT_HORIZONTAL 0u /* panes side by side, sash is vertical */
#define EGUI_SPLIT_VERTICAL   1u /* panes stacked, sash is horizontal */

/* Splitter container state (TAG_SPLITTER). */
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

/* Accordion container state (TAG_ACCORDION). */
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

/* One item of a virtualized tree. */
typedef struct {
    const char *label;
    uint8_t depth;
    uint8_t flags;
    const char *badge;     /* optional status tag drawn right-aligned (NULL = none) */
    GuiColor badge_color;  /* badge pill color (0 = theme accent) */
} GuiTreeItem;

/* Virtualized tree view state (TAG_TREE). */
typedef struct {
    GuiIdx node;
    GuiTreeItem *items;
    uint16_t count;
    int16_t row_height;
    int16_t indent_px;
    int32_t scroll_y;
    int32_t scroll_x;
    int32_t selected_item;
    int32_t hover_item;
    bool multi_select;
    uint16_t multi_count;
    uint16_t multi_items[EGUI_TREE_MAX_MULTI];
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

/* Multi-line textarea state (TAG_TEXTAREA). */
typedef struct {
    GuiIdx node;
    char *buf;
    uint16_t cap;
    uint16_t len;
    uint16_t caret;
    uint16_t sel_anchor;
    int32_t scroll_y;
    int16_t scroll_x;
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

/* On-screen keyboard state (TAG_KEYBOARD). */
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

/* Roller picker wheel state (TAG_ROLLER). */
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

/* Swipeable page carousel state (TAG_PAGEVIEW). */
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

/* Circular arc dial/knob state (TAG_ARC). */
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

/* Status LED state (TAG_LED). */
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
    const char *name;
} GuiChartSeries;

/* Multi-series chart state (TAG_CHART). */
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
    const char *const *x_labels;
    uint16_t x_label_count;
    void (*on_select)(GuiIdx node, uint16_t point_idx, void *user);
} GuiChartSlot;

/* A colored value zone on a gauge (drawn as an arc segment). */
typedef struct {
    int16_t from_val;
    int16_t to_val;
    GuiColor color;
    uint8_t active;
} GuiGaugeZone;

/* Instrument dial/gauge state (TAG_GAUGE). */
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

/* Editable, filterable combobox state (TAG_COMBOBOX). */
typedef struct {
    GuiIdx node;
    char *buf;
    uint16_t cap;
    uint16_t len;
    uint16_t caret;
    uint16_t sel_anchor;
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

/* Calendar datepicker state (TAG_DATEPICKER). */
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

/* Color picker state (TAG_COLORPICKER). */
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

/* Segmented control state (TAG_SEGMENTED). */
typedef struct {
    GuiIdx node;
    const char *const *options;
    uint16_t count;
    uint16_t selected;
    int16_t hover_idx;
    void (*on_change)(GuiIdx node, uint16_t index, void *user);
} GuiSegmentedSlot;

/* Chip state (TAG_CHIP). */
typedef struct {
    GuiIdx node;
    uint8_t flags;
    uint8_t hover_close;
    void (*on_close)(GuiIdx node, void *user);
} GuiChipSlot;

/* Breadcrumb trail state (TAG_BREADCRUMB). */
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

typedef void (*GuiGridLabelFn)(uint32_t item_idx, char *buf, uint16_t cap, void *user);
typedef bool (*GuiGridDrawCellFn)(const struct GuiCtx *ctx, GuiIdx node, uint32_t item_idx,
                                  GuiRect cell_rect, const GuiRect *tile, const GuiRect *clip,
                                  GuiColor *buf, int16_t stride, bool selected, bool hovered,
                                  void *user);

/* Virtualized 2D tile gridview state (TAG_GRIDVIEW). */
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

/* One run of inline rich text. */
typedef struct {
    const char *text;
    GuiColor color;
    uint8_t flags;
    uint16_t link_id;
} GuiRichSpan;

/* Inline rich text state (TAG_RICHTEXT). */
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

/* Caller-owned block descriptor rendered inside TAG_DOCVIEW (zero-malloc). */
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
    char search_query[EGUI_DOCVIEW_SEARCH_CAP];
    uint16_t search_len;
    uint32_t search_total;
    int32_t search_current;
    int32_t search_match_block;
    uint32_t search_match_off;
    void (*on_copy_code)(GuiIdx node, uint32_t block_idx, const char *code, uint32_t len,
                         void *user);
    void (*on_toggle_block)(GuiIdx node, uint32_t block_idx, bool collapsed, void *user);
    void (*on_link_click)(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                          const char *label, uint32_t label_len, void *user);
    void (*on_block_action)(GuiIdx node, uint32_t block_idx, uint32_t block_id,
                            uint32_t action_id, void *user);
} GuiDocViewSlot;

/* MessageBox overlay state (stored in GuiCtx.msgbox). */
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

typedef bool (*GuiFileDialogFn)(const GuiFileDialogOpts *opts, char *out_path, uint16_t out_cap,
                                void *user);

#if EGUI_USE_CUSTOM_WIDGETS
/* Touch event phases passed to GuiCustomWidgetOps.on_touch. */
enum {
    EGUI_TOUCH_DOWN = 0,
    EGUI_TOUCH_DRAG = 1,
    EGUI_TOUCH_UP = 2
};

/* Sentinel returned by egui_custom_register / egui_custom_get_type on error. */
#define EGUI_CUSTOM_TYPE_INVALID 0xFFu

/* Zero-malloc custom widget vtable (typically static const in Flash/rodata). */
typedef struct {
    const char *name;
    int16_t default_w;
    int16_t default_h;
    bool interactive;
    bool focusable;
    void (*measure)(const struct GuiCtx *ctx, GuiIdx node, const CssComputed *st,
                    int16_t avail_w, int32_t *out_w, int32_t *out_h, void *widget_user);
    void (*paint)(const struct GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                  const GuiRect *tile, const GuiRect *clip, GuiRect bounds,
                  const CssComputed *st, void *widget_user);
    bool (*on_touch)(struct GuiCtx *ctx, GuiIdx node, int16_t x, int16_t y, uint8_t phase,
                     void *widget_user);
    bool (*on_hover)(struct GuiCtx *ctx, GuiIdx node, int16_t x, int16_t y, void *widget_user);
    void (*on_clear_hover)(struct GuiCtx *ctx, GuiIdx node, void *widget_user);
    bool (*on_key)(struct GuiCtx *ctx, GuiIdx node, GuiKey key, bool pressed, void *widget_user);
    GuiCursor (*cursor)(const struct GuiCtx *ctx, GuiIdx node, void *widget_user);
    void (*on_destroy)(GuiIdx node, void *widget_user, void *ctx_user);
} GuiCustomWidgetOps;

/* Per-instance binding slot for a TAG_CUSTOM node inside GuiCtx. */
typedef struct {
    GuiIdx node;
    uint8_t type_id;
    uint8_t reserved;
    void *widget_user;
} GuiCustomSlot;
#endif

#if EGUI_USE_TRANSITIONS
/* Active CSS property transition slot (fixed pool, zero malloc). */
typedef struct {
    GuiIdx node;
    uint8_t mask;
    uint8_t from_opinv;
    GuiColor from_bg;
    GuiColor from_fg;
    GuiColor from_border;
    uint16_t elapsed_ms;
    uint16_t duration_ms;
} GuiTransitionSlot;
#endif

/* Shared fixed-capacity undo/redo ring for the actively edited TAG_INPUT. */
typedef struct {
    GuiIdx node;
    GuiTextAreaUndoOp ops[EGUI_INPUT_UNDO_MAX];
    char buf[EGUI_INPUT_UNDO_BYTES];
    uint16_t count;
    uint16_t cursor;
    uint16_t bytes_used;
} GuiInputUndoState;

/* The single GUI context. One instance per screen; allocate it (plus the
 * node tree it owns) once, initialize with egui_init, and pass it to all
 * egui_* calls. Contains no pointers to heap memory. */
typedef struct GuiCtx {
    GuiNode nodes[EGUI_MAX_NODES];   /* static node pool */
    uint16_t node_count;             /* high-water mark of used slots */
    GuiIdx root;                     /* root node (EGUI_NULL_IDX if empty) */
    GuiIdx free_head;                /* head of the free-list chain */
    GuiIdx pressed_node;             /* node under a pressed pointer */
    GuiIdx touch_node;               /* node that started the touch */
    GuiIdx focused_node;             /* node with keyboard focus */
    GuiIdx hovered_node;             /* node under the pointer */
    const GuiStylesheet *sheet;      /* active AOT stylesheet */
    const GuiFont *font;             /* active static font atlas */
#if EGUI_DESKTOP
    const GuiFontBackend *font_backend; /* optional dynamic backend (FreeType) */
    const struct GuiRenderBackend *render_backend; /* optional GPU render backend */
    char ime_comp[128];              /* IME composition buffer (desktop) */
    uint16_t ime_cursor;             /* byte offset of caret inside ime_comp */
    uint16_t ime_sel_len;            /* byte length of target clause in ime_comp */
    uint16_t dpi_scale_q8;           /* HiDPI scale in Q8 (256 = 1.0x; 0 = 1.0x) */
    uint32_t sb_clock_ms;            /* desktop monotonic clock for scrollbar fade */
    uint32_t sb_last_ms;             /* last scroll/hover/drag timestamp */
    GuiIdx sb_active_node;           /* node with active overlay scrollbar */
    uint8_t sb_alpha;                /* overlay scrollbar alpha (0..255) */
#endif
    GuiInputSlot inputs[EGUI_MAX_INPUTS];
    GuiInputUndoState input_undo;
    GuiRangeSlot ranges[EGUI_MAX_RANGES];
    GuiSelectSlot selects[EGUI_MAX_SELECTS];
    GuiImageSlot images[EGUI_MAX_IMAGES];
    GuiTooltipSlot tooltips[EGUI_MAX_TOOLTIPS];
#if EGUI_USE_TABS
    GuiTabsSlot tabs[EGUI_MAX_TABS];
#endif
    GuiCanvasSlot canvases[EGUI_MAX_CANVASES];
#if EGUI_USE_LIST
    GuiListSlot lists[EGUI_MAX_LISTS];
#endif
#if EGUI_USE_MENU
    GuiMenubarSlot menubars[EGUI_MAX_MENUBARS];
#endif
#if EGUI_USE_SPLITTER
    GuiSplitterSlot splitters[EGUI_MAX_SPLITTERS];
#endif
#if EGUI_USE_ACCORDION
    GuiAccordionSlot accordions[EGUI_MAX_ACCORDIONS];
#endif
#if EGUI_USE_TREE
    GuiTreeSlot trees[EGUI_MAX_TREES];
#endif
#if EGUI_USE_TEXTAREA
    GuiTextAreaSlot textareas[EGUI_MAX_TEXTAREAS];
#endif
#if EGUI_USE_KEYBOARD
    GuiKeyboardSlot keyboards[EGUI_MAX_KEYBOARDS];
#endif
#if EGUI_USE_ROLLER
    GuiRollerSlot rollers[EGUI_MAX_ROLLERS];
#endif
#if EGUI_USE_PAGEVIEW
    GuiPageViewSlot pageviews[EGUI_MAX_PAGEVIEWS];
#endif
#if EGUI_USE_ARC_LED
    GuiArcSlot arcs[EGUI_MAX_ARCS];
    GuiLedSlot leds[EGUI_MAX_LEDS];
#endif
#if EGUI_USE_CHART
    GuiChartSlot charts[EGUI_MAX_CHARTS];
#endif
#if EGUI_USE_GAUGE
    GuiGaugeSlot gauges[EGUI_MAX_GAUGES];
#endif
#if EGUI_USE_COMBOBOX
    GuiComboboxSlot comboboxes[EGUI_MAX_COMBOBOXES];
#endif
#if EGUI_USE_PICKERS
    GuiDatePickerSlot datepickers[EGUI_MAX_DATEPICKERS];
    GuiColorPickerSlot colorpickers[EGUI_MAX_COLORPICKERS];
#endif
#if EGUI_USE_NAV
    GuiSegmentedSlot segmenteds[EGUI_MAX_SEGMENTEDS];
    GuiChipSlot chips[EGUI_MAX_CHIPS];
    GuiBreadcrumbSlot breadcrumbs[EGUI_MAX_BREADCRUMBS];
    GuiPaginationSlot paginations[EGUI_MAX_PAGINATIONS];
#endif
#if EGUI_USE_GRIDVIEW
    GuiGridViewSlot gridviews[EGUI_MAX_GRIDVIEWS];
#endif
#if EGUI_USE_RICHTEXT
    GuiRichTextSlot richtexts[EGUI_MAX_RICHTEXTS];
#endif
#if EGUI_USE_DOCVIEW
    GuiDocViewSlot docviews[EGUI_MAX_DOCVIEWS];
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    const GuiCustomWidgetOps *custom_types[EGUI_MAX_CUSTOM_TYPES];
    uint8_t custom_type_count;
    GuiCustomSlot custom_slots[EGUI_MAX_CUSTOM_NODES];
#endif
    GuiMsgBoxState msgbox;            /* message-box overlay state */
#if EGUI_USE_OVERLAYS
    GuiCmdPaletteState cmdpalette;    /* modal command palette overlay state */
    GuiAutoCompleteState autocomplete;/* anchored prompt autocomplete popup */
#endif
    GuiShortcutFn on_shortcut;        /* optional global key shortcut hook */
    GuiFileDialogFn file_dialog_fn;   /* platform file-dialog handler */
    void *file_dialog_user;           /* its user pointer */
    GuiAnimSlot anims[EGUI_MAX_ANIMS]; /* running animations */
    uint16_t anim_gen;                 /* monotonic generation counter for anim slots */
    GuiIdx anim_tick_node;             /* node of currently executing anim on_step */
    bool anim_tick_node_removed;       /* true if anim_tick_node was freed in on_step */
#if EGUI_USE_TRANSITIONS
    GuiTransitionSlot transitions[EGUI_MAX_TRANSITIONS];
    uint8_t trans_active_count;
#endif
    GuiIdx open_select;               /* open TAG_SELECT node (or EGUI_NULL_IDX) */
    int16_t select_hover_item;        /* hovered item of the open select */
    uint16_t select_scroll;           /* first visible item index of open select */
#if EGUI_USE_COMBOBOX
    GuiIdx open_combo;                /* open TAG_COMBOBOX node */
#endif
    int8_t spin_hover_part;           /* spinbox part under hover (-1 = none) */
    int8_t spin_press_part;           /* spinbox part pressed */
    GuiIdx sb_drag_node;              /* scrollbar node being dragged */
    GuiIdx sb_hover_node;             /* scrollbar node under the pointer */
    int16_t sb_drag_offset;           /* pointer offset inside the thumb */
    uint8_t sb_drag_axis;             /* 0 = vertical, 1 = horizontal */
    uint8_t sb_hover_axis;            /* 0 = vertical, 1 = horizontal */
#if EGUI_USE_LIST
    GuiIdx list_resize_node;          /* list with a column being resized */
    int8_t list_resize_col;           /* the column being resized */
    int8_t list_hover_div;            /* hovered column divider */
    int16_t list_resize_start_x;      /* drag start x */
    uint16_t list_resize_start_w;     /* column width at drag start */
#endif
#if EGUI_USE_SPLITTER
    GuiIdx split_drag_node;           /* splitter being dragged */
    GuiIdx split_hover_node;          /* splitter under the pointer */
    int16_t split_drag_offset;        /* pointer offset inside the sash */
#endif
#if EGUI_USE_PAGEVIEW
    GuiIdx pv_drag_node;              /* pageview being swiped */
#endif
    GuiModalState modal_stack[EGUI_MODAL_MAX_DEPTH]; /* stacked modal dialogs */
    uint8_t modal_depth;              /* active modal depth (0..EGUI_MODAL_MAX_DEPTH) */
#if EGUI_USE_POPOVER_DRAWER
    GuiPopoverState popover;          /* popover state */
    GuiDrawerState drawer;            /* drawer state */
#endif
#if EGUI_USE_MENU
    GuiMenuState menu;                /* open context menu state */
    void (*on_context_menu)(GuiIdx hit_node, int16_t x, int16_t y, void *user);
#endif
    GuiIdx tooltip_node;              /* node whose tooltip is shown */
    uint16_t tooltip_hover_ms;        /* continuous hover time on that node */
    int16_t pointer_x, pointer_y;     /* last pointer position (screen px) */
    uint32_t click_age_ms;            /* elapsed ms since previous pointer press */
    int16_t last_click_x, last_click_y; /* coordinates of previous press */
    GuiIdx last_click_node;           /* node hit on previous press */
    uint8_t click_count;              /* multi-click count: 1=single, 2=double, 3=triple */
    GuiToastState toasts[EGUI_TOAST_MAX]; /* toast stack queue (oldest=0 .. newest=toast_count-1) */
    uint8_t toast_count;              /* active toast count in toasts[] */
    GuiDndState dnd;                  /* drag & drop session state */
    uint32_t anim_ms;                 /* accumulated time driving egui_tick */
    GuiHal hal;                       /* hardware abstraction (from egui_init) */
    void *user_data;                  /* app pointer passed to every callback */
    GuiRect dirty_rect;               /* bounding union of invalidated regions */
    GuiRect dirty_rects[EGUI_MAX_DIRTY_RECTS]; /* coalesced disjoint dirty sub-regions */
    uint8_t dirty_count;              /* active entries in dirty_rects[] */
    bool has_dirty;                   /* a repaint is pending */
    bool relayout;                    /* a re-layout is pending */
    bool touch_active;                /* a touch is in flight */
    uint8_t key_mods;                 /* active EGUI_MOD_* mask during key dispatch */
    uint8_t debug_flags;              /* EGUI_DEBUG_* overlay flags */
    uint8_t tile_buf_idx;             /* persistent ping-pong tile buffer index across frames */
} GuiCtx;

#ifdef __cplusplus
}
#endif

#endif /* EGUI_WIDGETS_H */
