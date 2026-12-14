# Changelog

All notable changes to the **eGUI** project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and the project adheres to
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). Commit subjects
follow [Conventional Commits](https://www.conventionalcommits.org/), so the
categories below map to the `feat` / `fix` / `refactor` / `perf` / `test` /
`style` prefixes.

> eGUI is a C11, zero-malloc GUI library with a dual MCU / PC-desktop profile.
> For the full per-commit history run `git log --oneline`; this changelog
> records releases and the highlights worth tracking.

## [Unreleased]

Commits landed after the `v0.1.0` tag but not yet released:

### Added
- Tag-dispatch table guards: `EGUI_STATIC_ASSERT` checks that every widget
  dispatch table (`k_widget_paint_ops`, `k_widget_key_handlers`,
  `k_layout_specs`) stays sized to `TAG_COUNT`, so a new widget that forgets a
  table fails the build instead of silently mis-dispatching. (`9ff0559`)

### Changed
- Documentation: added `doc/ARCHITECTURE.md`, `doc/PORTING.md`, `doc/CSS.md`
  (maintainer architecture reference, platform porting guide, and full CSS
  subset reference) and refreshed the README directory layout to match the
  split input layer (`egui_input_{hit,pointer,touch,scroll,focus,key,edit}.c`).

---

## [v0.1.0] - 2026-12-14

First public release: 42 built-in widgets, unified overlays, an AI worker GUI
stack, an AOT asset toolchain, and dual MCU/Desktop compile profiles, with a
zero-malloc / zero-float core, a strict footprint budget, and 2100+ automated
checks. Tag `v0.1.0` (`6e1c016`).

### Added

#### Widgets & overlays
- Core container & form primitives: scroll containers, text `input`,
  `checkbox` / `switch` / `radio` / `divider`, `progress` bar, interactive
  `slider`, `select` dropdown, `tabs` & `spinbox`, and a native SDL2 desktop
  port + PC workbench demo. (`29a68a3`, `4a7b5c1`, `c289c78`, `a0ae73c`, `12b6895`)
- 2D vector drawing: `canvas` widget with primitives and an animated
  `spinner`. (`5256c2b`)
- `image` widget, blitter, and the `img2c.py` asset compiler. (`692dc07`)
- Virtualized `list` / multi-column table with column sorting, resizable
  columns, custom cells, and multi-select. (`da95917`)
- Resizable horizontal/vertical `splitter` (`2d22554`), collapsible
  `accordion` (`029eaff`), virtualized `tree` with keyboard + disclosure
  (`44ba179`), multi-line scrollable `textarea` (`03d0450`).
- On-screen `keyboard` (`bdbe462`), swipeable `pageview` carousel (`d0acbca`),
  touch `roller` picker (`f4f5cd5`), interactive `arc` knob + status `led`
  (`7784ddf`), multi-series integer `chart` (line/bar/area/scatter)
  (`28fe0dc`), instrument `gauge` with ticks/zones/needle (`6d0751a`).
- Editable filterable `combobox` (`0baf8ea`), dual-thumb range slider +
  calendar `datepicker` + integer `colorpicker` (`125d70a`), anchored
  `popover` and edge-sliding `drawer` (`1eb6b2f`), `segmented` / `chip` /
  `breadcrumb` / `pagination` navigation set (`550994f`), virtualized 2D
  `gridview` (`da99d9f`).
- `modal` / `tooltip` / `toast` overlays and the `egui_tick` scheduler
  (`728a15c`), `menubar` with cascading submenus, checkmarks and shortcuts
  (`3808661`).

#### AI worker & streaming document stack
- Virtualized streaming `docview` widget + incremental Markdown parser
  (`a65c8b7`): inline Markdown formatting & clickable links (`55b5253`),
  unified-diff and GFM-table blocks (`642104d`), a `Ctrl+K` command palette
  and caret-anchored prompt autocomplete (`812b377`), and the lock-free
  ring-queue async worker bridge (`96aae3d`).
- Streaming / IDE features: interactive AI worker workspace in the PC demo
  (`dae19ca`), textarea undo/redo history + FreeType monospace font
  (`aa5a960`), inline rich-text spans, `messagebox` overlay and file-dialog
  hook (`587768b`), auto-grow composer and inline tool actions
  (`73668fc`).
- Desktop polish: HiDPI scaling, gamma-corrected text blending, light
  hinting (`64e4360`); max/min-width centering and soft box-shadow elevation
  (`c5df4b8`); auto-fading overlay scrollbars (`fbb17de`); vector icons,
  smooth scroll/toast/sidebar animations, CSD & shortcuts (`9483330`).
- Optional OpenGL 3.3 2D SDF render backend with a glyph atlas (`591c8c6`).

#### Fonts, input & rendering
- FreeType2 + Fontconfig UTF-8 / CJK multi-size font backend (`e30116b`).
- 32-bit ARGB alpha blending, anti-aliased rounded rects and overflow
  clipping (`cab2199`).
- Key modifiers, `textarea` submit/append, and SDL2 wake/drop plumbing
  (`cf14a49`); extended cursors and draggable horizontal scrollbars
  (`c11e4f3`, `233d508`).

### Changed
- Repository reorganized into layered modules with modularized CMake
  (`7a5ea94`); `egui_core` split into modular core / input / anim / menu /
  tabs / list units (`528ca88`); draw primitives and docview markdown/block
  units split out (`1fd32a6`); MCU & desktop test suites modularized by
  domain (`2daf732`).
- Input layer split from a single `egui_input.c` into modules each under
  600 lines, with a key-dispatch vtable (`9fdcaba`).
- Widget painters extracted from `egui_draw.c` behind an O(1) paint vtable
  (`fe63882`); the `measure_with_width` tag chain replaced with an O(1) spec
  table (`943d32d`); row/control heights centralized into `EGUI_LAYOUT_*`
  macros (`6e1c016`).
- `EGUI_DECLARE_SLOT` and `EGUI_COL` adopted across widgets (`0c35195`);
  palette scoring moved into `GuiCtx` (`d5521bd`); `dv_col` literals
  replaced with `EGUI_COL` (`9c3824b`).
- `combo_copy` / `combo_move` converted to `__builtin_memcpy`/`memmove`
  intrinsics (`003a306`).
- Codex-style desktop agent example and CMake target added, with polished
  light/dark CSS themes and a workspace tree scan (`01ea3c7`, `eabe56b`,
  `c1dd642`).

### Fixed
- `docview` user/quote/tool/divider blocks adapted to dark mode (`68486a4`).
- Virtual docview height test made font-independent (`7c88662`).
- CI: LeakSanitizer disabled for desktop tests (fontconfig/expat false
  positives) (`3044795`); SDL2/FreeType discovery hardened with pkg-config
  fallback and a libfreetype-dev path for Ubuntu 26.04 (`9b4b750`, `2078490`).

### Tests
- `EGUI_STATIC_ASSERT` macro and memory-budget checks added
  (`sizeof(GuiNode) <= 40`, `sizeof(CssComputed) <= 32`, `sizeof(CssRule) == 10`)
  (`49b4cde`).
- MCU & desktop test coverage for DocView extensions and `textarea`
  auto-grow (`9bc912b`).

### Build & tooling
- Release build, verification, and packaging script added (`0170d8e`).
- CMake SDL2 target discovery corrected; Python/sanitizer setup hardened
  (`dd94c14`, `d08ecbd`).

---

## [0.0.1] - 2026-12-12

Pre-release foundation (initial commit `22b3cc3` through `c54f41b`):

- Initial embedded CSS-compatible GUI core: zero-malloc node pool, tree
  topology, CSS cascade, single-axis integer flexbox layout, and 16-bit
  RGB565 tile rendering with a simulator HAL (`22b3cc3`).
- Layout/rendering repairs in the simulator and border-box / z-order
  fixes (`f8aba84`, `8ed15bb`, `4c25636`), node-pooling, focus and disabled-input
  fixes.
- Core class / size / key APIs, callback user-data, `text-align` and
  `flex-grow` (`3fe18a1`).
- CSS class/size support, `css2c` / `font2c` tool fallback hardening
  (`d08ecbd`); README and expanded test suites (`03d465a`).
- First rendered light/dark/pressed/focus/dialog screenshots (`4d8e07e`),
  demo painting the first frame before input (`836067e`).
