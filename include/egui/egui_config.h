/*
 * egui_config.h - compile-time configuration limits, profile defaults,
 * and feature flags (EGUI_USE_*) for eGUI MCU / desktop builds.
 */
#ifndef EGUI_CONFIG_H
#define EGUI_CONFIG_H

/* Optional user configuration override header.
 * Pass -DEGUI_USER_CONFIG=\"my_egui_config.h\" to centralize EGUI_DESKTOP,
 * EGUI_COLOR_DEPTH, EGUI_CLASS_BITS, EGUI_USE_*, and EGUI_MAX_* settings. */
#ifdef EGUI_USER_CONFIG
#include EGUI_USER_CONFIG
#endif

#ifndef EGUI_STATIC_ASSERT
#ifdef __cplusplus
#define EGUI_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#else
#define EGUI_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#endif
#endif

/* Public symbol export / visibility macros for static & shared library builds. */
#ifndef EGUI_API
#if defined(EGUI_SHARED)
#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(EGUI_BUILDING_DLL)
#define EGUI_API __declspec(dllexport)
#else
#define EGUI_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define EGUI_API __attribute__((visibility("default")))
#else
#define EGUI_API
#endif
#else
#define EGUI_API
#endif
#endif

#ifndef EGUI_PORT_API
#if defined(EGUI_SHARED)
#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(EGUI_PORT_BUILDING_DLL)
#define EGUI_PORT_API __declspec(dllexport)
#else
#define EGUI_PORT_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define EGUI_PORT_API __attribute__((visibility("default")))
#else
#define EGUI_PORT_API
#endif
#else
#define EGUI_PORT_API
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

/* Compile-time widget/overlay trim switches (default enabled = 1).
 * Set any switch to 0 via compiler defines (-DEGUI_USE_DOCVIEW=0 ...) on
 * RAM/Flash-constrained MCUs to strip both its GuiCtx slot pool and code. */
#ifndef EGUI_USE_DOCVIEW
#define EGUI_USE_DOCVIEW 1
#endif
#ifndef EGUI_USE_RICHTEXT
#define EGUI_USE_RICHTEXT 1
#endif
#ifndef EGUI_USE_TEXTAREA
#define EGUI_USE_TEXTAREA 1
#endif
#ifndef EGUI_USE_CHART
#define EGUI_USE_CHART 1
#endif
#ifndef EGUI_USE_GAUGE
#define EGUI_USE_GAUGE 1
#endif
#ifndef EGUI_USE_KEYBOARD
#define EGUI_USE_KEYBOARD 1
#endif
#ifndef EGUI_USE_PICKERS
#define EGUI_USE_PICKERS 1
#endif
#ifndef EGUI_USE_GRIDVIEW
#define EGUI_USE_GRIDVIEW 1
#endif
#ifndef EGUI_USE_TREE
#define EGUI_USE_TREE 1
#endif
#ifndef EGUI_USE_OVERLAYS
#define EGUI_USE_OVERLAYS 1 /* Command Palette + Prompt Autocomplete */
#endif
#ifndef EGUI_USE_NAV
#define EGUI_USE_NAV 1 /* Segmented, Chip, Breadcrumb, Pagination */
#endif
#ifndef EGUI_USE_COMBOBOX
#define EGUI_USE_COMBOBOX 1
#endif
#ifndef EGUI_USE_LIST
#define EGUI_USE_LIST 1 /* TAG_LIST virtualized table (keeps TAG_CANVAS) */
#endif
#ifndef EGUI_USE_MENU
#define EGUI_USE_MENU 1 /* Menu & Menubar (keeps TAG_MODAL) */
#endif
#ifndef EGUI_USE_TABS
#define EGUI_USE_TABS 1
#endif
#ifndef EGUI_USE_ARC_LED
#define EGUI_USE_ARC_LED 1 /* TAG_ARC + TAG_LED (keeps egui_draw_arc) */
#endif
#ifndef EGUI_USE_POPOVER_DRAWER
#define EGUI_USE_POPOVER_DRAWER 1 /* TAG_POPOVER + TAG_DRAWER */
#endif
#ifndef EGUI_USE_ACCORDION
#define EGUI_USE_ACCORDION 1
#endif
#ifndef EGUI_USE_PAGEVIEW
#define EGUI_USE_PAGEVIEW 1
#endif
#ifndef EGUI_USE_ROLLER
#define EGUI_USE_ROLLER 1
#endif
#ifndef EGUI_USE_SPLITTER
#define EGUI_USE_SPLITTER 1
#endif
#ifndef EGUI_USE_CUSTOM_WIDGETS
#define EGUI_USE_CUSTOM_WIDGETS 1
#endif
#ifndef EGUI_USE_TRANSITIONS
#define EGUI_USE_TRANSITIONS 1
#endif

/* Shared layout / row-height defaults (px). */
#ifndef EGUI_LAYOUT_ROW_H
#define EGUI_LAYOUT_ROW_H (EGUI_DESKTOP ? 26 : 20)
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

#ifndef EGUI_INPUT_UNDO_MAX
#if EGUI_DESKTOP
#define EGUI_INPUT_UNDO_MAX 16u
#else
#define EGUI_INPUT_UNDO_MAX 4u
#endif
#endif

#ifndef EGUI_INPUT_UNDO_BYTES
#if EGUI_DESKTOP
#define EGUI_INPUT_UNDO_BYTES 512u
#else
#define EGUI_INPUT_UNDO_BYTES 64u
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

#ifndef EGUI_SELECT_MAX_VISIBLE
#if EGUI_DESKTOP
#define EGUI_SELECT_MAX_VISIBLE 8u
#else
#define EGUI_SELECT_MAX_VISIBLE 6u
#endif
#endif

#ifndef EGUI_TOAST_MAX
#if EGUI_DESKTOP
#define EGUI_TOAST_MAX 4u
#else
#define EGUI_TOAST_MAX 1u
#endif
#endif

#ifndef EGUI_MAX_DIRTY_RECTS
#if EGUI_DESKTOP
#define EGUI_MAX_DIRTY_RECTS 8u
#else
#define EGUI_MAX_DIRTY_RECTS 4u
#endif
#endif

#ifndef EGUI_MODAL_MAX_DEPTH
#if EGUI_DESKTOP
#define EGUI_MODAL_MAX_DEPTH 4
#else
#define EGUI_MODAL_MAX_DEPTH 2
#endif
#endif

#ifndef EGUI_DND_THRESHOLD
#define EGUI_DND_THRESHOLD 6
#endif

#ifndef EGUI_DND_LABEL_CAP
#if EGUI_DESKTOP
#define EGUI_DND_LABEL_CAP 48u
#else
#define EGUI_DND_LABEL_CAP 24u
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

#ifndef EGUI_DBLCLICK_MS
#define EGUI_DBLCLICK_MS 400u
#endif
#ifndef EGUI_DBLCLICK_DIST
#define EGUI_DBLCLICK_DIST 6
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

#ifndef EGUI_MAX_CUSTOM_TYPES
#if EGUI_DESKTOP
#define EGUI_MAX_CUSTOM_TYPES 16
#else
#define EGUI_MAX_CUSTOM_TYPES 4
#endif
#endif

#ifndef EGUI_MAX_CUSTOM_NODES
#if EGUI_DESKTOP
#define EGUI_MAX_CUSTOM_NODES 64
#else
#define EGUI_MAX_CUSTOM_NODES 8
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
#define EGUI_ACCORDION_MAX_SECTIONS 16 /* max sections per accordion */
#define EGUI_ACCORDION_MULTI 0x01u     /* flags: 0x01 allow multiple sections open */

#ifndef EGUI_MAX_TREES
#if EGUI_DESKTOP
#define EGUI_MAX_TREES 16
#else
#define EGUI_MAX_TREES 4
#endif
#endif
#define EGUI_TREE_HAS_CHILDREN 0x01u /* flags (GuiTreeItem.flags): item has children */
#define EGUI_TREE_EXPANDED 0x02u     /* flags: subtree currently expanded */
#define EGUI_TREE_DISABLED 0x04u     /* flags: item greyed out, not selectable */

#ifndef EGUI_TREE_MAX_MULTI
#if EGUI_DESKTOP
#define EGUI_TREE_MAX_MULTI 64
#else
#define EGUI_TREE_MAX_MULTI 8
#endif
#endif

#ifndef EGUI_MAX_TEXTAREAS
#if EGUI_DESKTOP
#define EGUI_MAX_TEXTAREAS 16
#else
#define EGUI_MAX_TEXTAREAS 4
#endif
#endif
#define EGUI_TEXTAREA_READONLY 0x01u /* flags: buffer must not be edited */
#define EGUI_TEXTAREA_NOWRAP 0x02u   /* flags: single-line, no wrap (horizontal scroll) */
#define EGUI_TEXTAREA_ENTER_SUBMIT \
    0x04u                             /* flags: Enter fires on_submit; Shift+Enter inserts '\n' */
#define EGUI_TEXTAREA_MONO 0x08u      /* flags: render text using monospace face */
#define EGUI_TEXTAREA_AUTO_GROW 0x10u /* flags: auto-grow height between min_rows..max_rows */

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
#define EGUI_PAGEVIEW_LOOP 0x02u       /* flags: looping carousel */
#define EGUI_PAGEVIEW_NO_SWIPE 0x04u   /* flags: disable swipe gesture (scroll only) */

#ifndef EGUI_MAX_ARCS
#if EGUI_DESKTOP
#define EGUI_MAX_ARCS 16
#else
#define EGUI_MAX_ARCS 6
#endif
#endif
#define EGUI_ARC_READONLY 0x01u   /* flags: value cannot be changed by user */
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
#define EGUI_CHART_MAX_SERIES 4       /* max data series per chart */
#define EGUI_CHART_SHOW_GRID 0x01u    /* flags: draw grid lines */
#define EGUI_CHART_SHOW_POINTS 0x02u  /* flags: draw point markers */
#define EGUI_CHART_SHOW_AXES 0x04u    /* flags: draw X/Y axes */
#define EGUI_CHART_AUTO_RANGE 0x08u   /* flags: ignore min_y/max_y, fit to data */
#define EGUI_CHART_SHOW_LEGEND 0x10u  /* flags: draw top legend strip for named series */
#define EGUI_CHART_SHOW_TOOLTIP 0x20u /* flags: draw built-in hover tooltip */

#ifndef EGUI_MAX_GAUGES
#if EGUI_DESKTOP
#define EGUI_MAX_GAUGES 12
#else
#define EGUI_MAX_GAUGES 4
#endif
#endif
#define EGUI_GAUGE_MAX_ZONES 3      /* max colored zones (segments) per gauge */
#define EGUI_GAUGE_SHOW_VALUE 0x01u /* flags: draw the numeric value at dial center */
#define EGUI_GAUGE_SHOW_TICKS 0x02u /* flags: draw major/minor tick marks */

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
#define EGUI_COMBO_STRICT 0x01u       /* flags: text must match an item exactly */
#define EGUI_COMBO_READONLY 0x02u     /* flags: dropdown only, text field not editable */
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
#define EGUI_COLORPICKER_SHOW_PREVIEW 0x02u  /* flags: draw the preview / current color box */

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
#define EGUI_CHIP_CLOSABLE 0x02u  /* flags: chip shows a close button */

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
#define EGUI_RICH_BOLD 0x01u           /* GuiRichSpan.flags: render this span bold */
#define EGUI_RICH_UNDERLINE 0x02u      /* GuiRichSpan.flags: underline this span */
#define EGUI_RICH_LINK 0x04u           /* GuiRichSpan.flags: span is a link (link_id valid) */
#define EGUI_RICH_HAS_COLOR 0x08u      /* GuiRichSpan.flags: span.color overrides text color */
#define EGUI_RICH_NEWLINE 0x10u        /* GuiRichSpan.flags: span starts on a new line */
#define EGUI_RICH_MONO 0x20u           /* GuiRichSpan.flags: render this span in monospace */
#define EGUI_RICH_CODE 0x40u           /* GuiRichSpan.flags: inline code pill (mono + subtle bg) */
#define EGUI_RICH_STRIKE 0x80u         /* GuiRichSpan.flags: strikethrough line */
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
#ifndef EGUI_DOCVIEW_SEARCH_CAP
#if EGUI_DESKTOP
#define EGUI_DOCVIEW_SEARCH_CAP 64u
#else
#define EGUI_DOCVIEW_SEARCH_CAP 24u
#endif
#endif

#define EGUI_DOC_HEADING_MASK 0x0003u   /* heading level 1..3 */
#define EGUI_DOC_COLLAPSED 0x0004u      /* tool-call block starts collapsed */
#define EGUI_DOC_ROLE_USER 0x0010u      /* user prompt bubble tint */
#define EGUI_DOC_ROLE_ASSISTANT 0x0020u /* assistant role marker */
#define EGUI_DOC_STATUS_RUNNING 0x0040u /* tool-call status: running */
#define EGUI_DOC_STATUS_OK 0x0080u      /* tool-call status: ok */
#define EGUI_DOC_STATUS_ERR 0x0100u     /* tool-call status: error */
#define EGUI_DOC_PLAIN_TEXT 0x0200u     /* render prose block literally without inline Markdown */
#define EGUI_DOC_ANSI 0x0400u           /* interpret ANSI SGR color escape sequences (\x1b[...m) */

/* Action button styles for GuiDocAction (inline block footer buttons). */
#define EGUI_DOC_MAX_ACTIONS 3u
#define EGUI_DOC_ACT_DEFAULT 0u
#define EGUI_DOC_ACT_PRIMARY 1u
#define EGUI_DOC_ACT_DANGER 2u

#define EGUI_DOCVIEW_SELECTABLE 0x01u /* GuiDocViewSlot.flags: cross-block selection & Ctrl+A */
#define EGUI_DOCVIEW_FOLLOW_BOTTOM \
    0x02u /* GuiDocViewSlot.flags: auto-stick to bottom on stream updates */
#define EGUI_DOCVIEW_PLAIN_TEXT 0x04u    /* GuiDocViewSlot.flags: disable inline Markdown parsing */
#define EGUI_DOCVIEW_SMOOTH_SCROLL 0x08u /* GuiDocViewSlot.flags: ease scroll_y via egui_anim */

#define EGUI_MSGBOX_OK 0x01u     /* button mask: OK button */
#define EGUI_MSGBOX_CANCEL 0x02u /* button mask: Cancel button */
#define EGUI_MSGBOX_YES 0x04u    /* button mask: Yes button */
#define EGUI_MSGBOX_NO 0x08u     /* button mask: No button */

#define EGUI_MENU_MAX_DEPTH 3 /* maximum cascade depth of context menus */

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

#ifndef EGUI_MAX_ANIMS
#if EGUI_DESKTOP
#define EGUI_MAX_ANIMS 32
#else
#define EGUI_MAX_ANIMS 8
#endif
#endif

#ifndef EGUI_MAX_TRANSITIONS
#if EGUI_DESKTOP
#define EGUI_MAX_TRANSITIONS 32
#else
#define EGUI_MAX_TRANSITIONS 8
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

#endif /* EGUI_CONFIG_H */
