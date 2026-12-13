# eGUI

Embedded, CSS-styled GUI core in C11 for Cortex-M4/M7, ESP32(-S3), and RISC-V MCUs.

- **Zero `malloc`**, **zero floating-point** in runtime C code (`float` / `double` are never used).
- **AOT CSS compiler** (`tools/css2c.py`): expands `:root` variables, resolves RGB565 colors, sorts rules by `(specificity, source_order)`, and emits flash-resident `const` C tables.
- **1bpp bitmap font baker** (`tools/font2c.py`): bakes TTF fonts via Pillow or falls back to a built-in pure-stdlib 5x7 ASCII font (`--fallback-mono`).
- **Tile-based double-buffer rendering**: renders only invalidated dirty rectangles in `EGUI_TILE_H`-pixel horizontal strips through `hal.flush_cb` (with optional `hal.fill_rect_cb` hardware acceleration).
- **Strict footprint budgets** (enforced by tests): `sizeof(GuiNode) <= 40`, `sizeof(CssComputed) <= 32`, `sizeof(CssRule) == 10`, `sizeof(CssProp) == 4`.

## Directory Layout

```text
include/egui.h        Public C11 API, types, and pool/tile configuration
src/
  egui_core.c         Static node pool (free-list reuse), dirty rects, touch/key input
  egui_style.c        Stack-only CSS rule cascade with specificity early-exit
  egui_layout.c       Single-axis integer flexbox + position: absolute overlays
  egui_draw.c         Tile rasterizer, rounded-rect/ring borders, z-order passes
  egui_font.c         1bpp bitmap text rendering and text-align support
port/
  sim_port.h          Simulator HAL interface shared by examples/main.c & port_sdl2.c
  port_sdl2.c         SDL2 PC simulator (interactive window + headless PPM dump)
  port_stm32.c        STM32 SPI DMA + DMA2D HAL integration template (stub-checkable)
  port_esp32.c        ESP32 / ESP32-S3 esp_lcd integration template (stub-checkable)
tools/
  css2c.py            AOT .css -> .h stylesheet compiler
  font2c.py           TTF / stdlib 5x7 -> .h 1bpp font compiler
examples/
  main.c              Demo UI (toolbar, slider, status LED, toggle chip, modal, themes)
  ui.css, ui_dark.css Light and dark theme stylesheets
  shots/*.png         Headless simulator screenshots (light, dark, pressed, focus, dialog)
tests/
  test_egui.c         C correctness and pixel-level rendering test suite
  test_tools.py       Python unit tests for css2c.py and font2c.py
```

## Build & Run

### Configure, Build, and Test

```bash
cmake -B build-sim
cmake --build build-sim
ctest --test-dir build-sim --output-on-failure
```

Build options:

| Option | Default | Description |
| :--- | :--- | :--- |
| `EGUI_BUILD_TESTS` | `ON` | Build `egui_tests` and register C/Python/headless-sim `ctest` targets |
| `EGUI_BUILD_SIM` | `ON` | Build the SDL2 simulator (`egui_sim`) |
| `EGUI_ENABLE_SANITIZERS` | `OFF` | Compile & link with `-fsanitize=address,undefined` (GCC/Clang) |
| `EGUI_CHECK_MCU_PORTS` | `ON` | Syntax/warning check `port_stm32.c` and `port_esp32.c` stub builds |

Run with AddressSanitizer + UndefinedBehaviorSanitizer:

```bash
cmake -B build-san -DCMAKE_BUILD_TYPE=Debug -DEGUI_ENABLE_SANITIZERS=ON
cmake --build build-san
ctest --test-dir build-san --output-on-failure
```

### Run the PC Simulator

Interactive mode (`Tab` / `Shift+Tab` focus, `Enter` / `Space` click, `D` toggle dark/light theme, `Esc` quit):

```bash
./build-sim/egui_sim
```

Headless scripted mode (renders deterministic PPM frames without opening a window):

```bash
./build-sim/egui_sim --headless --key tab --key enter --key d --dump out.ppm
```

Supported scripted flags: `--headless`, `--frames N`, `--click X,Y`, `--press X,Y`, `--key tab|shift-tab|enter|space|d`, `--dump PATH`.

## Supported CSS Subset (`tools/css2c.py`)

- **Tags**: `*`, `box`, `btn`, `label`
- **Classes**: up to 16 distinct classes (`.name`, encoded as `CLS_*` bitmasks in a `uint16_t`)
- **Pseudo-classes**: `:pressed`, `:focused`, `:checked`, `:disabled`
- **Variables**: `:root { --name: value; }` with static nested `var(--name)` expansion (cycle-checked)
- **Properties**:
  - Colors (`#RGB`, `#RRGGBB` -> RGB565): `background-color`, `color`, `border-color`
  - Dimensions (`px`, `%`, `auto`): `width`, `height`
  - Box spacing/borders (`0..255` `px`): `padding`, `margin`, `gap`, `border-radius`, `border-width`
  - Layout: `flex-direction` (`row` | `column`), `justify-content` (`start` | `center` | `end` | `space-between`), `align-items` (`start` | `center` | `end` | `stretch`), `flex-grow` (`0..255`), `display` (`flex` | `none`), `position` (`static` | `absolute`), `left`, `top` (`px`)
  - Typography: `text-align` (`auto` | `left` | `center` | `right`)

Multi-theme builds share identical class bit masks by seeding secondary stylesheets from the base theme:

```bash
python3 tools/css2c.py examples/ui_dark.css --classes-from examples/ui.css --no-class-macros --prefix g_dark > ui_style_dark.h
```

## Core API Overview

- **Lifecycle & tree**: `egui_init`, `egui_clear`, `egui_add_node`, `egui_remove_node` (reclaims subtrees into a static free-list), `egui_set_theme`, `egui_set_font`, `egui_set_user_data`
- **Node properties**: `egui_set_text`, `egui_set_on_click`, `egui_set_size`, `egui_add_class`, `egui_remove_class`, `egui_toggle_class`, `egui_set_state`, `egui_toggle_state`
- **Layout & rendering**: `egui_layout`, `egui_layout_subtree`, `egui_measure`, `egui_invalidate`, `egui_invalidate_node`, `egui_request_relayout`, `egui_render_frame`, `egui_render_rect`
- **Input**: `egui_input_touch`, `egui_input_focus_next`, `egui_input_focus_prev`, `egui_input_key`, `egui_hit_test`

## MCU Porting Notes

1. Implement `GuiHal` (`screen_w`, `screen_h`, `flush_cb`, and optional `fill_rect_cb`) following [port/port_stm32.c](port/port_stm32.c) or [port/port_esp32.c](port/port_esp32.c).
2. Allocate two static tile buffers `GuiColor tile_bufs[2][SCREEN_W * EGUI_TILE_H]` (overlap DMA flush of one tile with CPU rasterization of the next).
3. Feed touch/keypad events into `egui_input_touch` / `egui_input_key`, then call `egui_render_frame(&ctx, tile_bufs)` in your tick loop.
