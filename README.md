# eGUI

Cross-platform, CSS-styled GUI core in C11 for both **embedded MCUs** (Cortex-M4/M7, ESP32(-S3), RISC-V) and **native PC desktops** (`EGUI_DESKTOP=1`).

- **Dual compile-time profiles** over one core codebase:
  - **MCU profile (default, `EGUI_DESKTOP=0`)**: **zero `malloc`**, **zero floating-point** in runtime C code, 16-bit RGB565 colors, 16 CSS classes, compact footprint budgets enforced by tests (`sizeof(GuiNode) <= 40`, `sizeof(CssComputed) <= 32`, `sizeof(CssRule) == 10`, `sizeof(CssProp) == 4`).
  - **PC Desktop profile (`EGUI_DESKTOP=1`)**: 32-bit ARGB8888 alpha blending, 4x4 integer-only anti-aliased rounded rects/borders, 32 CSS classes, resizable windows (`egui_resize`), `:hover` + native OS cursor tracking, `overflow: auto/scroll` containers, UTF-8 text input widget (selection, clipboard, IME composition), and an optional FreeType2 + Fontconfig UTF-8 / CJK multi-size font backend.
- **AOT CSS compiler** (`tools/css2c.py`): expands `:root` variables, resolves RGB565 (`--color-format rgb565`) or ARGB8888 (`--color-format argb8888`) colors, sorts rules by `(specificity, source_order)`, and emits `const` C tables.
- **1bpp bitmap font baker** (`tools/font2c.py`): bakes TTF fonts via Pillow or falls back to a built-in pure-stdlib 5x7 ASCII font (`--fallback-mono`).
- **AOT image asset compiler** (`tools/img2c.py`): converts binary `P6` PPMs (pure stdlib) or PNG/JPG images (via Pillow) and procedural built-in icons (`logo`/`info`/`warn`/`check`) into `const GuiImage` C headers (`RGB565`, `ARGB8888`, `A8`).
- **18 built-in widgets & unified overlays**: `box` (draggable scrollbars), `btn`, `label` (with `white-space: normal` multi-line wrapping), `input` (UTF-8/IME & drag selection), `checkbox`, `switch`, `radio`, `progress`, `slider`, `select`, `divider`, `image`, `modal`, `tabs`, `spinbox`, `canvas` (2D vector draw callback), `spinner` (tick-driven animation), `list` (virtualized multi-column table), plus context menus, delayed hover `Tooltip`, timed `Toast`, and `egui_tick(dt_ms)`.
- **Tile-based double-buffer rendering**: renders only invalidated dirty rectangles in `EGUI_TILE_H`-pixel horizontal strips through `hal.flush_cb` (with optional `hal.fill_rect_cb` hardware acceleration).

## Directory Layout

```text
include/
  egui.h              Public C11 API, MCU/Desktop profile macros & node/style types
  egui_ft.h           FreeType2 + Fontconfig UTF-8 font backend API (PC desktop)
src/
  egui_core.c         Node pool, dirty rects, touch/hover/wheel/key/IME input routing
  egui_style.c        Stack-only CSS rule cascade with specificity early-exit
  egui_layout.c       Single-axis integer flexbox, absolute overlays, scroll offsets
  egui_draw.c         Tile rasterizer, 16/32-bit rounded-rect AA, overflow clipping & scrollbars
  egui_font.c         1bpp bitmap text, input widget rendering, font backend dispatch
  egui_font_ft.c      FreeType2 + Fontconfig UTF-8 / CJK glyph cache (EGUI_DESKTOP)
port/
  sim_port.h          320x240 MCU simulator HAL interface
  port_sdl2.c         320x240 SDL2 MCU simulator
  pc_port.h           Native PC desktop HAL interface
  port_pc_sdl2.c      Native resizable SDL2 desktop port (HiDPI, wheel, cursors, IME, clipboard)
  port_stm32.c        STM32 SPI DMA + DMA2D HAL integration template (stub-checkable)
  port_esp32.c        ESP32 / ESP32-S3 esp_lcd integration template (stub-checkable)
tools/
  css2c.py            AOT .css -> .h stylesheet compiler (16/32-bit colors & 16/32 classes)
  font2c.py           TTF / stdlib 5x7 -> .h 1bpp font compiler
  img2c.py            PPM / image / built-in icons -> .h GuiImage compiler (RGB565/ARGB8888/A8)
examples/
  main.c              MCU demo UI (ui.css, ui_dark.css)
  pc_main.c           Native PC workbench demo (pc_light.css, pc_dark.css)
  shots/*.png         Headless simulator screenshots (light, dark, pressed, focus, dialog)
tests/
  test_egui.c         MCU core correctness and pixel-level test suite
  test_desktop.c      PC desktop correctness suite (32-bit AA, resize, scroll, UTF-8, FT2, widgets)
  test_tools.py       Python unit tests for css2c.py, font2c.py, and img2c.py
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
| `EGUI_BUILD_TESTS` | `ON` | Build `egui_tests`, `egui_desktop_tests`, and register `ctest` targets |
| `EGUI_BUILD_SIM` | `ON` | Build the 320x240 SDL2 MCU simulator (`egui_sim`) |
| `EGUI_BUILD_DESKTOP` | `ON` | Build `egui_desktop`, `egui_pc_demo`, and `egui_desktop_tests` |
| `EGUI_USE_FREETYPE` | `ON` | Enable FreeType2 + Fontconfig UTF-8 multi-size font engine for PC desktop |
| `EGUI_ENABLE_SANITIZERS` | `OFF` | Compile & link with `-fsanitize=address,undefined` (GCC/Clang) |
| `EGUI_CHECK_MCU_PORTS` | `ON` | Syntax/warning check `port_stm32.c` and `port_esp32.c` stub builds |

Run with AddressSanitizer + UndefinedBehaviorSanitizer:

```bash
cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DEGUI_ENABLE_SANITIZERS=ON
cmake --build build-san -j
ctest --test-dir build-san --output-on-failure
```

### Run the Native PC Desktop Workbench (`egui_pc_demo`)

Interactive resizable window (`960x640` default, `Tab`/`Shift+Tab` navigation, mouse wheel scroll, UTF-8 search input with IME & `Ctrl+A/C/V/X`, `F2`/`Ctrl+D` dark theme, `Esc` quit):

```bash
./build-sim/egui_pc_demo
```

Headless scripted mode (supports `--headless`, `--size WxH`, `--resize WxH`, `--theme dark|light`, `--click X,Y`, `--focus-search`, `--type UTF8`, `--slider N`, `--spin N`, `--select N`, `--list-row N`, `--tab N`, `--tick MS`, `--menu`, `--modal`, `--toast`, `--wheel DY`, `--key ...`, `--dump PATH`):

```bash
./build-sim/egui_pc_demo --headless --size 960x640 --focus-search --type "UTF8" --list-row 42 --tab 1 --tick 180 --menu --modal --toast --wheel 72 --resize 640x480 --dump pc_out.ppm
```

### Run the 320x240 MCU Simulator (`egui_sim`)

Interactive mode (`Tab` / `Shift+Tab` focus, `Enter` / `Space` click, `D` toggle dark/light theme, `Esc` quit):

```bash
./build-sim/egui_sim
```

Headless scripted mode (renders deterministic 320x240 PPM frames without opening a window):

```bash
./build-sim/egui_sim --headless --key tab --key enter --key d --dump out.ppm
```

Supported scripted flags: `--headless`, `--frames N`, `--click X,Y`, `--press X,Y`, `--key tab|shift-tab|enter|space|d`, `--dump PATH`.

## Supported CSS Subset (`tools/css2c.py`)

- **Tags**: `*`, `box`, `btn`, `label`, `input`, `checkbox`, `switch`, `radio`, `progress`, `slider`, `select`, `divider`, `image`, `modal`, `tabs`, `spinbox`, `canvas`, `spinner`, `list`
- **Classes**: up to 16 classes (`--class-bits 16`, MCU default) or 32 classes (`--class-bits 32`, PC desktop)
- **Pseudo-classes**: `:pressed`, `:focused`, `:checked`, `:disabled`, `:hover`
- **Variables**: `:root { --name: value; }` with static nested `var(--name)` expansion (cycle-checked)
- **Properties**:
  - Colors (`#RGB`, `#RRGGBB` -> RGB565; plus `#RGBA`, `#RRGGBBAA`, `rgb(...)`, `rgba(...)`, `transparent` under `--color-format argb8888`): `background-color`, `color`, `border-color`
  - Dimensions (`px`, `%`, `auto`): `width`, `height`
  - Box spacing/borders (`0..255` `px`): `padding`, `margin`, `gap`, `border-radius`, `border-width`
  - Layout & scrolling: `flex-direction` (`row` | `column`), `justify-content` (`start` | `center` | `end` | `space-between`), `align-items` (`start` | `center` | `end` | `stretch`), `flex-grow` (`0..255`), `display` (`flex` | `none`), `position` (`static` | `absolute`), `left`, `top` (`px`), `overflow` (`visible` | `hidden` | `scroll` | `auto`)
  - Typography & UX: `text-align` (`auto` | `left` | `center` | `right`), `white-space` (`nowrap` | `normal`), `font-size` (`px`), `cursor` (`default` | `pointer` | `text`)

Multi-theme builds share identical class bit masks by seeding secondary stylesheets from the base theme:

```bash
python3 tools/css2c.py examples/pc_dark.css --classes-from examples/pc_light.css --no-class-macros --color-format argb8888 --class-bits 32 --prefix g_pc_dark > pc_style_dark.h
```

## Core API Overview

- **Lifecycle & tree**: `egui_init`, `egui_clear`, `egui_resize`, `egui_add_node`, `egui_remove_node` (reclaims subtrees into a static free-list), `egui_set_theme`, `egui_set_font`, `egui_set_font_backend`, `egui_set_user_data`
- **Node properties**: `egui_set_text`, `egui_set_on_click`, `egui_set_size`, `egui_set_visible`, `egui_is_visible`, `egui_add_class`, `egui_remove_class`, `egui_toggle_class`, `egui_set_state`, `egui_toggle_state`
- **Layout & rendering**: `egui_layout`, `egui_layout_subtree`, `egui_measure`, `egui_measure_text_wrapped`, `egui_paint_str_wrapped`, `egui_draw_image`, `egui_draw_rect`, `egui_draw_rrect`, `egui_draw_rrect_border`, `egui_draw_line`, `egui_draw_circle`, `egui_draw_arc`, `egui_invalidate`, `egui_invalidate_node`, `egui_request_relayout`, `egui_render_frame`, `egui_render_rect`
- **Input & desktop widgets**: `egui_input_touch`, `egui_input_pointer_move`, `egui_input_pointer_leave`, `egui_input_context_menu`, `egui_set_on_context_menu`, `egui_get_cursor`, `egui_input_focus_next`, `egui_input_focus_prev`, `egui_input_key`, `egui_hit_test`, `egui_input_wheel`, `egui_scrollbar_rects`, `egui_input_bind`, `egui_input_set_callbacks`, `egui_input_text`, `egui_input_set_composition`, `egui_input_get_selection`, `egui_input_get_ime_rect`
- **Controls & overlays**: `egui_set_range`, `egui_set_value`, `egui_get_value`, `egui_set_on_value_change`, `egui_select_set_options`, `egui_select_get_index`, `egui_select_set_index`, `egui_select_set_on_change`, `egui_has_open_popup`, `egui_image_set`, `egui_image_get`, `egui_tabs_set_items`, `egui_tabs_set_panels`, `egui_tabs_get_active`, `egui_tabs_set_active`, `egui_tabs_set_on_change`, `egui_canvas_set_draw`, `egui_list_configure`, `egui_list_set_columns`, `egui_list_set_row_count`, `egui_list_set_selected`, `egui_list_get_selected`, `egui_list_scroll_to_row`, `egui_list_set_scroll`, `egui_list_get_scroll`, `egui_list_set_callbacks`, `egui_modal_open`, `egui_modal_close`, `egui_modal_is_open`, `egui_menu_open`, `egui_menu_close`, `egui_menu_is_open`, `egui_menu_rect`, `egui_set_tooltip`, `egui_toast_show`, `egui_toast_hide`, `egui_tick`

## MCU Porting Notes

1. Implement `GuiHal` (`screen_w`, `screen_h`, `flush_cb`, and optional `fill_rect_cb`) following [port/port_stm32.c](port/port_stm32.c) or [port/port_esp32.c](port/port_esp32.c).
2. Allocate two static tile buffers `GuiColor tile_bufs[2][SCREEN_W * EGUI_TILE_H]` (overlap DMA flush of one tile with CPU rasterization of the next).
3. Feed touch/keypad events into `egui_input_touch` / `egui_input_key`, then call `egui_render_frame(&ctx, tile_bufs)` in your tick loop.
