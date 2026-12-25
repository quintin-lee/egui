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

---

## [v0.3.0] - 2026-12-25

Versioning & ABI contract with shared-library builds, C++20/Rust/Zig bindings,
Linux fbdev & WebAssembly ports, multi-window desktop & runtime CSS hot-reload,
declarative `ui2c.py`, custom widgets & zero-malloc CSS transitions, 4bpp `A4`
font engine, multi-dirty-rect rendering, expanded MCU trimming & embedded
package manifests, 50 widget demos + `mcu_phone`, and broad safety/CI hardening.

### Added
- Versioning, ABI contract & shared libraries: `include/egui/egui_version.h`,
  `egui_version_string` / `egui_version_number`, `EGUI_INIT_CHECKED` /
  `egui_abi_fingerprint` / `egui_caller_abi_fingerprint` (including `EGUI_TILE_H`),
  `EGUI_API` / `EGUI_PORT_API` visibility macros, `EGUI_BUILD_SHARED`,
  `docs/ABI.md`, and `scripts/check_abi.py`.
- Language bindings & C++20 wrapper: header-only zero-malloc C++20 RAII wrapper
  (`include/egui/egui.hpp`) plus official Rust (`bindings/rust`) and Zig
  (`bindings/zig`) FFI bindings.
- New platform ports & desktop multi-window: Linux fbdev + evdev embedded port
  (`port/linux/`), WebAssembly Emscripten port (`port/wasm/`) + Canvas demo
  (`examples/wasm_demo/`), and desktop multi-window event routing with OpenGL
  context isolation.
- Runtime CSS hot-reload (`egui::css_dev`) and zero-malloc declarative UI
  compiler (`tools/ui2c.py` and CMake `egui_add_ui`).
- Core rendering & style features: zero-malloc `TAG_CUSTOM` widget registry and
  dispatch hooks, horizontal/vertical box model & zero-malloc CSS transitions
  (`EGUI_USE_TRANSITIONS`), and 4bpp `A4` anti-aliased glyph blending with
  Unicode/CJK `font2c.py` subsetting.
- Widget & interaction enhancements: zero-malloc drag-and-drop framework with
  ghost preview, multi-click detection for text selection and list/tree
  activation, unified text selection / word navigation / input undo / `nowrap`
  horizontal scroll across `input`/`textarea`/`combobox`, scrollable
  `select`/`menu` popups, stacked toast queue, nested modal dialog stack,
  in-document `docview` search & `scroll_to_block`, `list`/`tree` horizontal
  scroll / tree multi-select / status badges, and `chart` legend / X-axis labels
  / built-in hover tooltip.
- MCU feature trimming & packaging: 11 additional `EGUI_USE_*` flags (21 total
  in `libegui_core_min`), `EGUI_USER_CONFIG` override hook, CMake install rules
  / `eguiConfig.cmake` / `pkg-config` / `cmake/egui_assets.cmake`, and embedded
  package manifests for PlatformIO (`library.json`), ESP-IDF
  (`idf_component.yml`), and Zephyr (`zephyr/`).
- Examples & benchmarks: 50 standalone per-widget demos (`examples/widgets/`),
  `mcu_phone` demo (swipe carousel, slide transitions, pull-down control center),
  and cross-platform benchmark suite (`benchmarks/bench_egui.c`,
  `scripts/run_benchmarks.py`).

### Performance
- Zero-malloc multi-dirty-rect invalidation pipeline (`dad3e82`).
- Packed `DvMdWalkCtx` struct layout to eliminate padding (`8b5f19d`) and
  bounded `docview` search highlight and markdown/comment scans (`999226d`,
  `05ede6c`).

### Changed
- Extracted `egui_port_desktop` / `egui_port_sim` libraries replacing weak hooks
  and decoupled core libraries from demo assets with subproject defaults.
- Unified widget hover, click, and cursor dispatch into an O(1) vtable (`b12d77c`).
- Added comprehensive inline code documentation across core, input, font, overlay,
  widgets, docview, ports, tools, bindings, and benchmarks.

### Fixed
- Broad memory-safety, integer-overflow, re-entrancy, bounds, and teardown
  lifecycle hardening across core, layout, animation, async SPSC queue,
  rasterizer, FreeType/UTF-8, overlays, widgets, docview,
  desktop/SDL2/GPU/fbdev/WASM/STM32/ESP32 ports, agent/worker JSONL protocol,
  and Python codegen tools.
- Cross-platform build & CI fixes for Windows MSVC (static + shared DLLs),
  macOS, Linux, Clang, and ARM Cortex-M4 cross-compilation.

### Tests & CI
- Expanded MCU, desktop, C++20, Rust, worker JSONL, agent store/git, mock
  STM32/ESP32 HAL, tools, visual regression, ASan/UBSan safety, and
  richtext/markdown/utf8 fuzz test suites.
- Added CI jobs for Windows MSVC, ARM Cortex-M4 cross-compile + footprint gates
  (`scripts/check_footprint.py`), shared-library ABI export & Rust FFI checks,
  `clang-tidy`, and expanded `cppcheck` across
  `src/{core,overlay,widgets,async,font}/`.

---

## [v0.2.0] - 2026-12-14

Desktop IME, FreeType2 CJK/kerning typography, two-sided Nova AI agent UI,
modular headers & MCU feature-trimming flags, OpenGL SDF capsules, and
hardened CI + fuzzing gates.

### Added
- Modular public headers & MCU compile-time trim flags (`include/egui/egui_config.h`,
  `egui_types.h`, `egui_widgets.h`, plus umbrella `egui.h`): 10 `EGUI_USE_*` flags
  (`DOCVIEW`, `RICHTEXT`, `TEXTAREA`, `CHART`, `GAUGE`, `KEYBOARD`, `PICKERS`,
  `GRIDVIEW`, `TREE`, `OVERLAYS`) plus `egui_core_min` / `egui_mcu_minimal` tests
  shrinking MCU `sizeof(GuiCtx)` from 15,152 B to 10,840 B.
- `PcPort` handle API (`pc_port_create`, `pc_port_destroy`, `pc_port_*`) alongside
  backwards-compatible `pc_*` global wrappers (`port/desktop/pc_port.h`).
- CSS `opacity` property (`0..1` / `%`) with subtree alpha inheritance (`PROP_OPACITY`,
  `CssComputed.opacity_inv` preserving 32 B MCU `CssComputed` budget).
- Runtime Debug Inspector HUD (`egui_set_debug_flags` / `egui_get_debug_flags` with
  `EGUI_DEBUG_BOUNDS | EGUI_DEBUG_DIRTY | EGUI_DEBUG_HUD`, toggled in desktop apps
  with `F12`).
- Pluggable `--backend-cmd <cmd>` POSIX streaming subprocess adapter in `PcWorker`
  and `examples/agent/agent_main.c` (`fork`/`exec`/`poll`, UTF-8 chunking, `SIGTERM`
  cancellation), extended with `EGUI_WORKER_EV_{THINKING,APPROVAL_REQ,USAGE,DIFF,PLAN}`,
  `pc_worker_submit_ex`, and bidirectional `--jsonl` approval round-trip
  (`pc_worker_respond_approval` / `pc_worker_reset_session_approval`).
- Multi-session persistence and git/file/terminal workspace inspector for
  `examples/agent`: `agent_store.{h,c}` (dynamic block buffers, JSONL `--state-file`
  save/load, session switching, prompt queue, `Ctrl+Up/Down` prompt history),
  `agent_git.{h,c}` (git status/numstat/diff/stage/revert and workspace runner),
  3-pane inspector layout (`Ctrl+I`, `--cwd`, `--toggle-inspector`), `Ctrl+F`
  transcript find bar, smart `Jump to latest`, multi-attachment composer bar, and
  Send/Stop toggle.
- Native bold typography (`EGUI_FONT_BOLD`, `PROP_FONT_WEIGHT`, CSS `font-weight`,
  `egui_ft_has_bold` FreeType bold face discovery with +1 px faux-bold fallback),
  curated UI/CJK/Mono Fontconfig discovery (`discover_preferred_family`), variable-font
  named instance `FC_INDEX` support, `FT_GlyphSlot_Embolden` synthetic bold for
  CJK/fallback faces, `FT_Get_Kerning` pair kerning, raised desktop type scale in
  `examples/agent`, and `--font` / `--cjk-font` / `--mono-font` CLI options
  (`EGUI_FONT` / `EGUI_CJK_FONT` / `EGUI_MONO_FONT` env fallbacks).
- Full PC desktop IME composition support across all 4 text controls (`TAG_INPUT`,
  `TAG_TEXTAREA`, `TAG_COMBOBOX`, Command Palette): SDL2 IME hints, composition key
  guard, `SDL_SetTextInputRect` deduplication, `SDL_TEXTEDITING_EXT`, UTF-8
  codepoint-to-byte sub-composition cursor & target clause highlight via
  `egui_input_set_composition_ex`, and unified `egui__paint_ime_comp` preedit rendering.
- Two-sided conversation layout in `docview` and `examples/agent`: right-aligned
  shrink-wrapped user prompt bubbles (`EGUI_DOC_ROLE_USER`) and left-aligned assistant
  output (`EGUI_DOC_ROLE_ASSISTANT`) with matching block rect and drag-selection hit-testing.
- `egui_clear_size()` API to clear `EGUI_SIZE_PINNED` and restore CSS-driven sizing.
- Quality & regression gates: `.clang-format`, `cppcheck` (`src/core/`), Clang + macOS
  CI matrix jobs, `tests/tools/test_visual_regression.py` (`egui_visual_regression`),
  and libFuzzer + smoke harnesses (`tests/fuzz/{fuzz_markdown,fuzz_utf8}.c`).

### Performance
- OpenGL 3.3 SDF backend (`port/desktop/port_pc_gpu.c`): single-quad `mode == 4`
  `sdSegment` SDF capsule diagonal lines, VBO preallocation + orphaning via
  `glBufferSubData`, luminance-adapted glyph gamma curve, and LRU 32-entry image cache.

### Fixed
- GPU batch flush (`gpu_flush`) before glyph-atlas clears and image-cache texture
  evictions to prevent stale draw reads; replaced shell `popen` in `pc_open_file_dialog`
  with safe `fork`/`execvp` (Linux/macOS) and `GetOpenFileNameA` (Windows).
- Upgraded `port/mcu/port_esp32.c` and `port/mcu/port_stm32.c` hardware paths with
  ping-pong DMA tile buffer synchronization (`on_color_trans_done` / `HAL_SPI_TxCpltCallback`).
- Wayland/Sway + Fcitx5 IME activation: prefer `wayland,x11` SDL video driver when
  `WAYLAND_DISPLAY` is set, call `setlocale(LC_CTYPE, "")`, set
  `SDL_IME_IMPLEMENTED_UI=composition`, and re-sync IME on window focus events.
- Blank sidebar after collapse/reopen in `examples/agent` (preserve parent height during
  collapse/expand animation and clear pinned size on completion).
- Debug HUD overlay and text rasterizer tile-bounds clipping (`6f5a6b8`).
- CI stability & portability: Ubuntu apt mirror 403 guard, macOS FreeType/Fontconfig
  fallback discovery, headless `--wait-ai` determinism in `egui_visual_regression`,
  and GCC `-Werror=conversion` ternary promotion fixes in `egui_docview.c` and
  `agent_main.c`.

### Changed
- Renamed desktop agent branding from Codex to **Nova** (`Nova Agent`,
  `Nova-Pro` / `Nova-Fast` / `Nova-Mini`, `nova_agent.ppm`, `/tmp/nova_session_%u.md`).
- Split monolithic modules into focused TUs: `egui_datepicker.c` + `egui_colorpicker.c`,
  `egui_primitives.c` + `egui_vector.c`, and `egui_docview.c` + `egui_docview_input.c`.
- Added `EGUI_STATIC_ASSERT` dispatch table size guards (`k_widget_paint_ops`,
  `k_widget_key_handlers`, `k_layout_specs`) and documentation guides (`doc/`).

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
