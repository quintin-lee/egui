# eGUI

Cross-platform, CSS-styled GUI core in C11 for both **embedded MCUs** (Cortex-M4/M7, ESP32(-S3), RISC-V) and **native PC desktops** (`EGUI_DESKTOP=1`).

- **Dual compile-time profiles** over one core codebase:
  - **MCU profile (default, `EGUI_DESKTOP=0`)**: **zero `malloc`**, **zero floating-point**, and **zero `<stdio.h>`** in runtime `src/` code, 16-bit RGB565 colors, 16 CSS classes, compact static pools (`EGUI_MAX_NODES=128`, `EGUI_TILE_H=24`), and strict footprint budgets enforced by tests (`sizeof(GuiNode) <= 40`, `sizeof(CssComputed) <= 32`, `sizeof(CssRule) == 10`, `sizeof(CssProp) == 4`).
  - **PC Desktop profile (`EGUI_DESKTOP=1`)**: 32-bit ARGB8888 alpha blending, 4x4 integer-only anti-aliased rounded rects/borders, 32 CSS classes, expanded static pools (`EGUI_MAX_NODES=1024`, `EGUI_TILE_H=64`), resizable HiDPI windows (`egui_resize`), `:hover` + native OS cursor tracking, `overflow: auto/scroll` containers, UTF-8 clipboard/IME editing, drag-and-drop file intake (`SDL_DROPFILE`), and an optional FreeType2 + Fontconfig UTF-8 / CJK / Monospace font backend (`egui_ft_create_ex`).
- **42 built-in widgets, unified overlays & AI Worker GUI stack**: covers embedded HMI instruments, desktop split panes/trees/forms, cascading menus, command palette (`Ctrl+K`), prompt `/` & `@` autocomplete, streaming Markdown/diff/table document view (`TAG_DOCVIEW`), and a zero-malloc lock-free C11 SPSC async worker ring queue (`include/egui/async.h`).
- **AOT CSS compiler** (`tools/css2c.py`): expands `:root` variables, resolves RGB565 (`--color-format rgb565`) or ARGB8888 (`--color-format argb8888`) colors, sorts rules by `(specificity, source_order)`, and emits `const` C tables.
- **1bpp bitmap font baker** (`tools/font2c.py`): bakes TTF fonts via Pillow or falls back to a built-in pure-stdlib 5x7 ASCII font (`--fallback-mono`).
- **AOT image asset compiler** (`tools/img2c.py`): converts binary `P6` PPMs (pure stdlib) or PNG/JPG images (via Pillow) and procedural built-in icons (`logo`/`info`/`warn`/`check`) into `const GuiImage` C headers (`RGB565`, `ARGB8888`, `A8`).
- **Tile-based double-buffer rendering**: renders only invalidated dirty rectangles in `EGUI_TILE_H`-pixel horizontal strips through `hal.flush_cb` (with optional `hal.fill_rect_cb` hardware acceleration).

## Documentation

For deeper reference beyond this overview, see:

- [Architecture & Internals](doc/ARCHITECTURE.md) — zero-heap model, dual profile, tile rasterizer, dispatch vtables, `sizeof` budgets
- [Porting Guide](doc/PORTING.md) — implementing `GuiHal` on STM32 / ESP32 / RISC-V, tile buffers, event intake, PC desktop
- [CSS Reference](doc/CSS.md) — full property subset, pseudo-classes, variables, multi-theme builds & worked examples
- [Changelog](CHANGELOG.md) — release history & notable changes

## Built-in Widgets (42) & Unified Overlays

All node types are defined in `include/egui/egui.h` (`TAG_ANY = 0`, `TAG_BOX = 1` .. `TAG_DOCVIEW = 42`):

| Category | Count | CSS / Node Tags | Highlights |
| :--- | :---: | :--- | :--- |
| **Layout & Containers** | 9 | `box`, `divider`, `modal`, `tabs`, `splitter`, `accordion`, `pageview`, `popover`, `drawer` | Single-axis integer flexbox, draggable scrollbars, split panes, collapsible sections, swipe/paged container, anchor popover with arrow, 4-edge slide drawer |
| **Basic & Display** | 8 | `btn`, `label`, `image`, `progress`, `canvas`, `spinner`, `led`, `richtext` | Wrapping text (`white-space: normal`), 2D vector draw callbacks, tick-driven spinner & blinking LED, selectable/clickable inline rich spans |
| **Forms & Text Entry** | 11 | `input`, `textarea`, `checkbox`, `switch`, `radio`, `slider`, `spinbox`, `select`, `combobox`, `datepicker`, `colorpicker` | UTF-8/IME single & multi-line entry with undo/redo, dropdown select, filterable combobox, calendar picker, integer HSV/RGB/swatch color picker |
| **Embedded HMI & Visualization** | 5 | `keyboard`, `roller`, `arc`, `chart`, `gauge` | On-screen touch keyboard, wheel picker roller, radial arc slider/ring, line/bar/area/scatter charts, dial needle gauge |
| **Navigation, Data & AI Document** | 9 | `list`, `menubar`, `tree`, `segmented`, `chip`, `breadcrumb`, `pagination`, `gridview`, `docview` | Virtualized multi-column table, top menubar + cascading menus, tree view, segmented control, closable/checkable chips, virtualized 2D grid, streaming Markdown/diff/table document view |

**Unified Overlays & System Helpers:**

- **Popups & Dialogs**: `Modal` (`egui_modal_open`), `Popover` (`egui_popover_open` with `AUTO` placement & optional pointer arrow), `Drawer` (`egui_drawer_open` / `egui_drawer_open_animated`), cascading `Menu` & `Menubar`, and `MessageBox` (`egui_msgbox_open`).
- **Productivity Overlays**: `Command Palette` (`egui_cmdpalette_open`, `Ctrl+K` fuzzy command search) and caret-anchored `Prompt Autocomplete` (`egui_autocomplete_open`, `/` slash commands & `@` file mentions).
- **Feedback, Timing & Platform Hooks**: delayed hover `Tooltip`, timed `Toast`, easing/tick animation engine (`egui_anim_start`, `egui_tick`), and platform file-dialog hook (`egui_set_file_dialog_handler`, `egui_open_file_dialog`).

## AI Worker GUI Stack

eGUI includes dedicated primitives for building responsive AI coding/agent workbenches on desktop (and streaming text/status on MCU) without dynamic heap allocation inside the core GUI library:

- **Streaming AI Document View (`TAG_DOCVIEW`, `src/widgets/egui_docview.c`)**:
  - Virtualized variable-height block layout with checkpoint caching (`EGUI_DOCVIEW_CHECKPOINTS`), auto-scroll follow mode (`EGUI_DOCVIEW_FOLLOW_BOTTOM`), cross-block drag selection, and `Ctrl+A` / `Ctrl+C` copy (`egui_docview_copy_selection`).
  - **9 block kinds**: `EGUI_DOC_PARAGRAPH`, `EGUI_DOC_HEADING` (H1–H3), `EGUI_DOC_CODE` (monospace block with header + copy callback), `EGUI_DOC_QUOTE`, `EGUI_DOC_LIST_ITEM`, `EGUI_DOC_TOOL_CALL` (collapsible cards with `EGUI_DOC_STATUS_RUNNING` / `EGUI_DOC_STATUS_OK` / `EGUI_DOC_STATUS_ERR` pills), `EGUI_DOC_DIVIDER`, `EGUI_DOC_DIFF` (unified diff `+` / `-` / `@@` coloring & hunk metadata), and `EGUI_DOC_TABLE` (GFM Markdown tables with header & column alignment).
  - **Inline Markdown & Incremental Parser**: renders `**bold**`, `*italic*`, `` `inline code` ``, `~~strikethrough~~`, and `[link](url)` (with hover pointer cursor and `egui_docview_set_on_link_click`; opt out per block/view via `EGUI_DOC_PLAIN_TEXT` / `EGUI_DOCVIEW_PLAIN_TEXT`), backed by zero-malloc `egui_md_parse_blocks()`.
- **Prompt & Code Editor (`TAG_TEXTAREA`, `src/widgets/egui_textarea.c`)**:
  - Multi-line editor with `EGUI_TEXTAREA_ENTER_SUBMIT` (`Enter` submits, `Shift+Enter` inserts `\n`), `EGUI_TEXTAREA_MONO`, `EGUI_TEXTAREA_NOWRAP`, `EGUI_TEXTAREA_READONLY`, ring-buffer Undo/Redo (`Ctrl+Z` / `Ctrl+Y`), streaming `egui_textarea_append(..., follow_bottom)`, `egui_textarea_caret_rect()`, `egui_textarea_replace_range()`, and underlined desktop IME composition preedit (`ctx->ime_comp`) rendering at the active caret.
- **Command Palette & Prompt Autocomplete (`src/overlay/egui_palette.c`)**:
  - `Ctrl+K` fuzzy command palette (`egui_cmdpalette_*`) and caret-anchored `/` & `@` popup (`egui_autocomplete_*`).
- **Lock-Free Async Worker Bridge (`include/egui/async.h`, `src/async/egui_async.c`, `examples/pc_workbench/pc_worker.h`)**:
  - Zero-malloc C11 `<stdatomic.h>` bounded SPSC ring queue (`GuiWorkerQueue`) over caller-owned power-of-2 `GuiWorkerEvent` slots (`TOOL_START`, `TOOL_OUTPUT`, `TEXT_DELTA`, `STATUS`, `DONE`, `CANCELLED`, `ERROR`, plus structured agent events `THINKING`, `APPROVAL_REQ`, `USAGE`, `DIFF`, `PLAN`).
  - UTF-8 multi-byte safe chunking (`egui_worker_queue_push_chunked`), bounded GUI drain (`egui_worker_queue_poll`), backpressure `dropped` tracking, wake callback (`pc_wake()` waking `SDL_WaitEventTimeout`), cooperative `GuiCancelToken`, structured JSONL `--backend-cmd` streaming with bidirectional approval round-trip (`pc_worker_submit_ex`, `pc_worker_respond_approval`), and `SDL_DROPFILE` drag-and-drop file attachment support (`pc_set_drop_file_cb`).

## Directory Layout

```text
include/
  egui.h, egui_async.h, egui_ft.h   Compatibility forwarding headers
  egui/
    egui.h            Umbrella C11 API (plus EGUI_DEBUG_* overlay helpers)
    egui_config.h     Profile limits, EGUI_DESKTOP, and EGUI_USE_* MCU trim flags
    egui_types.h      Core types, widget tags, stylesheet/CSS property & HAL structs
    egui_widgets.h    Per-widget state slots, overlay states, and GuiCtx
    async.h           Zero-malloc C11 lock-free SPSC worker event ring queue & GuiCancelToken
    ft.h              FreeType2 + Fontconfig UTF-8 / CJK / Mono font backend API (PC desktop)
cmake/
  egui_sources.cmake  Subsystem source groups (core, font, async, overlay, widgets)
  egui_deps.cmake     Python/Pillow, SDL2, and FreeType2/Fontconfig discovery helpers
src/
  core/
    egui_internal.h   Internal cross-module declarations
    egui_core.c       Node pool, tree topology, dirty rects & lifecycle
    egui_input_hit.c  Hit-testing, z-order & focusable-node resolution
    egui_input_pointer.c  Pointer move/leave/drag, hover & cursor tracking
    egui_input_touch.c    Touch down/up events, multi-touch & gesture intake
    egui_input_scroll.c   Wheel/scroll delta, scroll offsets & scrollbar drag
    egui_input_focus.c    Tab/Shift+Tab focus traversal & focusable policy
    egui_input_key.c      Key dispatch via O(1) widget vtable, overlay/menu key routing
    egui_input_edit.c     IME composition, UTF-8 editing, text/caret/selection ops
    egui_range_api.c      input/range/select/scrollbar public value & range accessors
    egui_utf8.c           UTF-8/IME byte-UTF-8 codepoint helpers
    egui_gamma_lut.h      8-bit sRGB<->linear LUT tables (32-bit alpha blending)
    egui_anim.c           Tooltips, toasts, easing animations & tick loop
    egui_style.c          Stack-only CSS rule cascade with specificity early-exit
    egui_layout.c         Single-axis integer flexbox, wrapping, absolute overlays, scroll offsets
    egui_primitives.c     2D raster primitives, 16/32-bit rounded-rect AA & image blit
    egui_draw.c           Tile rasterizer, widget/overlay painter dispatch & render loops
  font/
    egui_font.c       1bpp bitmap text, single-line input rendering, font backend dispatch
    egui_font_ft.c    FreeType2 + Fontconfig UTF-8 / CJK / Mono glyph cache (EGUI_DESKTOP)
  async/
    egui_async.c      Lock-free SPSC GuiWorkerQueue & GuiCancelToken implementation
  overlay/
    egui_menu.c       Modal dialogs, cascading menus & menubar controller
    egui_overlays.c   Popover, drawer, msgbox & file-dialog hooks
    egui_palette.c    Command palette (Ctrl+K) & caret-anchored prompt autocomplete overlays
    egui_overlay_paint.c  Shared painters for modal, popover, drawer, tooltip, toast, menu & palette overlays
  widgets/
    egui_tabs.c       TAG_TABS tabbed container widget
    egui_list.c       TAG_CANVAS & virtualized TAG_LIST table widget
    egui_splitter.c   TAG_SPLITTER resizable split panes
    egui_accordion.c  TAG_ACCORDION collapsible sections
    egui_tree.c       TAG_TREE expandable hierarchical tree
    egui_textarea.c   TAG_TEXTAREA multi-line editor, caret/selection, undo/redo, mono mode
    egui_keyboard.c   TAG_KEYBOARD on-screen touch keyboard
    egui_roller.c     TAG_ROLLER wheel selector
    egui_pageview.c   TAG_PAGEVIEW paged/swipe container
    egui_arc_led.c    TAG_ARC & TAG_LED HMI widgets
    egui_chart.c      TAG_CHART line/bar/area/scatter plots
    egui_gauge.c      TAG_GAUGE dial/needle gauge
    egui_combobox.c   TAG_COMBOBOX filterable dropdown combo
    egui_pickers.c    TAG_DATEPICKER & TAG_COLORPICKER
    egui_nav_widgets.c TAG_SEGMENTED, TAG_CHIP, TAG_BREADCRUMB & TAG_PAGINATION
    egui_gridview.c   TAG_GRIDVIEW virtualized 2D tile grid
    egui_richtext.c   TAG_RICHTEXT selectable inline rich-text spans
    egui_docview_internal.h Shared internal types, inline helpers & cross-TU hooks for DocView
    egui_docview.c    TAG_DOCVIEW layout cache, scrolling, hit-testing & public API
    egui_docview_md.c TAG_DOCVIEW inline Markdown rich-text renderer & block parser
    egui_docview_blocks.c TAG_DOCVIEW unified diff & GFM table renderers
    egui_basic_paint.c  Shared painters for display/input widgets (image, canvas, progress, spinner, checkbox, switch, radio, slider, divider, scrollbar)
    egui_form_paint.c   Shared painters for list, tabs, select (dropdown) & spinbox
port/
  mcu/
    port_stm32.c      STM32 SPI DMA + DMA2D HAL integration template (stub-checkable)
    port_esp32.c      ESP32 / ESP32-S3 esp_lcd integration template (stub-checkable)
  sim/
    sim_port.h        320x240 MCU simulator HAL interface
    port_sdl2.c       320x240 SDL2 MCU simulator
  desktop/
    pc_port.h         Native PC desktop HAL interface (resize, wake, drop-file, clipboard)
    port_pc_sdl2.c    Native resizable SDL2 desktop port (HiDPI, wheel, cursors, IME, drop-file)
tools/
  css2c.py            AOT .css -> .h stylesheet compiler (16/32-bit colors & 16/32 classes)
  font2c.py           TTF / stdlib 5x7 -> .h 1bpp font compiler
  img2c.py            PPM / image / built-in icons -> .h GuiImage compiler (RGB565/ARGB8888/A8)
doc/
  ARCHITECTURE.md   Internal architecture reference (zero-heap model, dispatch vtables, budgets)
  PORTING.md        Platform porting guide (MCU HAL & PC desktop)
  CSS.md            Full CSS subset reference & worked examples
scripts/
  release.sh        Release verification (C++ header, Release/ASan CTest) & tarball packaging script
examples/
  agent/
    agent_main.c      Codex-style 3-pane AI coding agent desktop app (agent_light.css, agent_dark.css)
    agent_store.{h,c} Multi-session store, dynamic buffers, prompt queue & JSONL state persistence
    agent_git.{h,c}   POSIX git status/diff/stage/revert & workspace command runner
  mcu_demo/
    main.c            MCU demo UI (ui.css, ui_dark.css)
    shots/*.png       Headless simulator screenshots (light, dark, pressed, focus, dialog)
  pc_workbench/
    pc_main.c         Native PC 42-widget workbench demo (pc_light.css, pc_dark.css)
    pc_worker.h       Background SDL2 AI worker thread bridge header
    pc_worker.c       Background SDL2 thread streaming tool calls & Markdown over GuiWorkerQueue
tests/
  mcu/                MCU suite runner & modules (test_egui.c, test_mcu_{core,widgets,hmi,ai}.c, test_mcu_common.h)
  desktop/            PC desktop suite runner & modules (test_desktop.c, test_desktop_{core,widgets,hmi,ai}.c, test_desktop_common.h)
  tools/test_tools.py Python unit tests for css2c.py, font2c.py, and img2c.py
```

## Build & Run

### Configure, Build, and Test

```bash
cmake -B build-sim
cmake --build build-sim -j
ctest --test-dir build-sim --output-on-failure
```

Build options:

| Option | Default | Description |
| :--- | :--- | :--- |
| `EGUI_BUILD_TESTS` | `ON` | Build `egui_tests`, `egui_desktop_tests`, and register all 7 `ctest` targets |
| `EGUI_BUILD_SIM` | `ON` | Build the 320x240 SDL2 MCU simulator (`egui_sim`) |
| `EGUI_BUILD_DESKTOP` | `ON` | Build `egui_desktop`, `egui_pc_demo`, `egui_agent`, and `egui_desktop_tests` |
| `EGUI_USE_FREETYPE` | `ON` | Enable FreeType2 + Fontconfig UTF-8 / CJK / Mono font engine for PC desktop |
| `EGUI_ENABLE_SANITIZERS` | `OFF` | Compile & link with `-fsanitize=address,undefined` (GCC/Clang) |
| `EGUI_CHECK_MCU_PORTS` | `ON` | Syntax/warning check `port_stm32.c` and `port_esp32.c` stub builds |

Registered `ctest` suite (7 targets):
- `egui_tests` — MCU core, layout, rendering, widget, Markdown/DocView, and lock-free worker queue tests
- `egui_tools_tests` — `tools/css2c.py`, `tools/font2c.py`, and `tools/img2c.py` unit tests
- `egui_sim_headless` — 320x240 MCU simulator headless PPM smoke test
- `egui_desktop_tests` — PC desktop 32-bit AA, resize, scroll, FreeType2, widget, and real multi-thread async streaming tests
- `egui_pc_demo_headless` — PC workbench headless interaction & resize smoke test
- `egui_pc_ai_headless` — AI Worker tab (`--tab 7`), `--drop`, `--ai-prompt`, streaming `--tick`, and dark-theme PPM smoke test
- `egui_agent_headless` — Codex-style AI agent desktop app headless smoke test (`--drop`, `--ai-prompt`, `--wait-ai`, `--toggle-sidebar`, `--cmd-palette`, `--theme dark`)
- `egui_fuzz_markdown_smoke` / `egui_fuzz_utf8_smoke` & `egui_visual_regression` — libFuzzer smoke inputs and deterministic headless PPM regression checks (`tests/fuzz/`, `tests/tools/test_visual_regression.py`)

Run with AddressSanitizer + UndefinedBehaviorSanitizer:

```bash
cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DEGUI_ENABLE_SANITIZERS=ON
cmake --build build-san -j
ctest --test-dir build-san --output-on-failure
```

### Run the Native PC Desktop Workbench (`egui_pc_demo`)

Interactive resizable window (`1080x720` default, min `600x440`) showcasing 8 feature tabs (`Table`, `Charts`, `IDE`, `Pickers`, `Grid & Nav`, `HMI`, `Overlays`, and `AI Worker`), with `Ctrl+K` Command Palette, `F2`/`Ctrl+D` theme switch, `Tab`/`Shift+Tab` focus, `Ctrl+A/C/V/X/Z/Y` editing, drag-and-drop file attachment, and `Esc` dismiss/quit:

```bash
./build-sim/egui_pc_demo
```

Headless scripted mode supports:
- Window/theme/script actions: `--headless`, `--size WxH`, `--resize WxH`, `--theme dark|light`, `--tick MS`, `--dump PATH`
- Navigation & controls: `--tab N`, `--chart-type N`, `--slider N`, `--spin N`, `--select N`, `--list-row N`, `--wheel DY`, `--click X,Y`, `--focus-search`, `--type UTF8`, `--key tab|shift-tab|enter|up|down|escape|backspace|select-all|page-down|page-up|cmd-palette`
- Overlays & AI Worker workbench: `--menu`, `--modal`, `--popover`, `--drawer`, `--msgbox`, `--cmd-palette`, `--toast`, `--focus-ai-prompt`, `--drop PATH`, `--ai-prompt TEXT`, `--wait-ai`, `--stop-ai`

```bash
./build-sim/egui_pc_demo --headless --size 960x640 --tab 7 --drop examples/pc_workbench/pc_worker.c --ai-prompt "/diff inspect async bridge" --wait-ai --theme dark --dump pc_ai_out.ppm
```

### Run the Codex-Style AI Agent Desktop App (`egui_agent`)

Standalone 3-pane AI coding agent workspace (`examples/agent/agent_main.c`) featuring a collapsible multi-session sidebar & workspace file tree, git/file/terminal right inspector (`--toggle-inspector`, `Ctrl+I`), streaming Markdown/thinking/diff/plan/approval `TAG_DOCVIEW` with `Ctrl+F` transcript find and smart `Jump to latest`, 4-slot drag-and-drop attachment chips, elevated Codex composer bar (`Model` / `Effort` / `Sandbox`, token usage, Send/Stop toggle, prompt queue & `Ctrl+Up/Down` prompt history), JSONL state persistence (`--state-file`), and pluggable `--backend-cmd <cmd>` POSIX streaming / bidirectional JSONL adapters:

```bash
./build-sim/egui_agent --cwd . --state-file ~/.cache/egui_agent.jsonl --backend-cmd "claude -p"
```

Headless verification & screenshot dump:

```bash
./build-sim/egui_agent --headless --size 1200x760 --toggle-inspector --ai-prompt "/diff" --wait-ai --theme dark --dump agent_out.ppm
```

### Release Verification & Packaging (`scripts/release.sh`)

Run C++ header compatibility, Release + ASan/UBSan `ctest` suites, and generate source/binary tarballs + `.sha256` checksums in `dist/`:

```bash
./scripts/release.sh 0.1.0 --dry-run
```

### Run the 320x240 MCU Simulator (`egui_sim`)

Interactive mode (`Tab` / `Shift+Tab` focus, `Enter` / `Space` click, `D` toggle dark/light theme, `Esc` quit):

```bash
./build-sim/egui_sim
```

Headless scripted mode renders deterministic 320x240 PPM frames without opening a window (`--headless`, `--frames N`, `--click X,Y`, `--press X,Y`, `--key tab|shift-tab|enter|space|d`, `--dump PATH`):

```bash
./build-sim/egui_sim --headless --key tab --key enter --key d --dump out.ppm
```

## Supported CSS Subset (`tools/css2c.py`)

- **Tags**: `*`, `box`, `btn`, `label`, `input`, `checkbox`, `switch`, `radio`, `progress`, `slider`, `select`, `divider`, `image`, `modal`, `tabs`, `spinbox`, `canvas`, `spinner`, `list`, `menubar`, `splitter`, `accordion`, `tree`, `textarea`, `keyboard`, `roller`, `pageview`, `arc`, `led`, `chart`, `gauge`, `combobox`, `datepicker`, `colorpicker`, `popover`, `drawer`, `segmented`, `chip`, `breadcrumb`, `pagination`, `gridview`, `richtext`, `docview`
- **Classes**: up to 16 classes (`--class-bits 16`, MCU default) or 32 classes (`--class-bits 32`, PC desktop)
- **Pseudo-classes**: `:pressed`, `:focused`, `:checked`, `:disabled`, `:hover`
- **Variables**: `:root { --name: value; }` with static nested `var(--name)` expansion (cycle-checked)
- **Properties**:
  - Colors (`#RGB`, `#RRGGBB` -> RGB565; plus `#RGBA`, `#RRGGBBAA`, `rgb(...)`, `rgba(...)`, `transparent` under `--color-format argb8888`): `background-color`, `color`, `border-color`
  - Dimensions (`px`, `%`, `auto`): `width`, `height`
  - Box spacing/borders (`0..255` `px`): `padding`, `margin`, `gap`, `border-radius`, `border-width`
  - Layout & scrolling: `flex-direction` (`row` | `column`), `flex-wrap` (`nowrap` | `wrap`), `justify-content` (`start` | `center` | `end` | `space-between`), `align-items` (`start` | `center` | `end` | `stretch`), `flex-grow` (`0..255`), `display` (`flex` | `none`), `position` (`static` | `absolute`), `left`, `top` (`px`), `overflow` (`visible` | `hidden` | `scroll` | `auto`)
  - Effects & UX: `elevation` (`0..3`), `opacity` (`0..1` / `%`), `text-align` (`auto` | `left` | `center` | `right`), `white-space` (`nowrap` | `normal`), `font-size` (`px`), `font-weight` (`normal` | `bold` | numeric `100..900`), `cursor` (`default` | `pointer` | `text` | `ew-resize` | `col-resize` | `ns-resize` | `row-resize` | `grab` | `not-allowed`)

Multi-theme builds share identical class bit masks by seeding secondary stylesheets from the base theme:

```bash
python3 tools/css2c.py examples/pc_workbench/pc_dark.css --classes-from examples/pc_workbench/pc_light.css --no-class-macros --color-format argb8888 --class-bits 32 --prefix g_pc_dark > pc_style_dark.h
```

## Core API Overview

- **Lifecycle & tree (`include/egui/egui.h`)**: `egui_init`, `egui_clear`, `egui_resize`, `egui_add_node`, `egui_remove_node` (reclaims subtrees into a static free-list), `egui_set_theme`, `egui_set_font`, `egui_set_font_backend`, `egui_set_user_data`, `egui_set_debug_flags` / `egui_get_debug_flags`
- **Desktop port (`port/desktop/pc_port.h`)**: handle-based `pc_port_create` / `pc_port_destroy` / `pc_port_*` API plus legacy `pc_*` wrappers, `F12` Debug Inspector HUD toggle
- **Node properties**: `egui_set_text`, `egui_set_on_click`, `egui_set_size`, `egui_set_visible`, `egui_is_visible`, `egui_add_class`, `egui_remove_class`, `egui_toggle_class`, `egui_set_state`, `egui_toggle_state`
- **Layout & rendering**: `egui_layout`, `egui_layout_subtree`, `egui_measure`, `egui_measure_text_wrapped`, `egui_paint_str_wrapped`, `egui_draw_image`, `egui_draw_rect`, `egui_draw_rrect`, `egui_draw_rrect_border`, `egui_draw_line`, `egui_draw_circle`, `egui_draw_arc`, `egui_invalidate`, `egui_invalidate_node`, `egui_request_relayout`, `egui_render_frame`, `egui_render_rect`
- **Input, text & editors**: `egui_input_touch`, `egui_input_pointer_move`, `egui_input_pointer_leave`, `egui_input_context_menu`, `egui_set_on_context_menu`, `egui_get_cursor`, `egui_input_focus_next`, `egui_input_focus_prev`, `egui_input_key`, `egui_input_key_mod`, `egui_hit_test`, `egui_input_wheel`, `egui_scrollbar_rects`, `egui_input_bind`, `egui_input_text`, `egui_input_set_composition`, `egui_textarea_*` (binding, flags, caret/selection, `append`, `undo`/`redo`, `replace_range`, `on_submit`)
- **Widgets & data views**: `egui_set_range`, `egui_set_value`, `egui_get_value`, `egui_select_*`, `egui_image_*`, `egui_tabs_*`, `egui_canvas_*`, `egui_list_*`, `egui_splitter_*`, `egui_accordion_*`, `egui_tree_*`, `egui_keyboard_*`, `egui_roller_*`, `egui_pageview_*`, `egui_arc_*`, `egui_led_*`, `egui_chart_*`, `egui_gauge_*`, `egui_combobox_*`, `egui_datepicker_*`, `egui_colorpicker_*`, `egui_segmented_*`, `egui_chip_*`, `egui_breadcrumb_*`, `egui_pagination_*`, `egui_gridview_*`, `egui_richtext_*`
- **Document & Markdown (`TAG_DOCVIEW`)**: `egui_docview_set_blocks`, `egui_docview_notify_changed`, `egui_docview_set_flags`, `egui_docview_set_on_copy_code`, `egui_docview_set_on_toggle_block`, `egui_docview_set_on_link_click`, `egui_docview_set_scroll` / `scroll_to_bottom`, `egui_docview_set_block_collapsed`, `egui_docview_copy_selection`, `egui_md_parse_blocks`
- **Overlays, palettes & animation**: `egui_modal_*`, `egui_popover_*`, `egui_drawer_*`, `egui_menu_*`, `egui_menubar_*`, `egui_msgbox_*`, `egui_cmdpalette_*`, `egui_autocomplete_*`, `egui_set_file_dialog_handler`, `egui_open_file_dialog`, `egui_set_tooltip`, `egui_toast_show` / `hide`, `egui_anim_start` / `stop`, `egui_tick`
- **Lock-free async worker queue (`include/egui/async.h`)**: `egui_worker_queue_init`, `egui_worker_queue_reset`, `egui_worker_queue_push`, `egui_worker_queue_push_chunked`, `egui_worker_queue_pop`, `egui_worker_queue_poll`, `egui_worker_queue_count` / `free` / `dropped` / `wake_count`, `egui_cancel_init` / `request` / `reset` / `is_requested`
- **PC FreeType2 font backend (`include/egui/ft.h`)**: `egui_ft_create`, `egui_ft_create_ex`, `egui_ft_has_mono`, `egui_ft_backend`, `egui_ft_destroy`

## MCU Porting Notes

1. Implement `GuiHal` (`screen_w`, `screen_h`, `flush_cb`, and optional `fill_rect_cb`) following [port/mcu/port_stm32.c](port/mcu/port_stm32.c) or [port/mcu/port_esp32.c](port/mcu/port_esp32.c).
2. Allocate two static tile buffers `GuiColor tile_bufs[2][SCREEN_W * EGUI_TILE_H]` to overlap DMA flush of one tile with CPU rasterization of the next.
3. Feed touch/keypad events into `egui_input_touch` / `egui_input_key`, optionally drain background RTOS task events via `GuiWorkerQueue`, advance timers with `egui_tick`, and call `egui_render_frame(&ctx, tile_bufs)` in your tick loop.
