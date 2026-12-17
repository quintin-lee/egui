# eGUI — Porting Guide

eGUI is hardware-agnostic: the core (`src/`) never touches a display, a
touch controller, or the OS. A port supplies exactly one thing — a
**`GuiHal`** struct — plus the event intake and a render tick. This guide
covers the three shipped port families: STM32, ESP32, and the PC desktop /
simulator.

The HAL definition:

```c
typedef struct {
    int16_t screen_w, screen_h;
    /* Send one tile to the panel. May return before the DMA completes. */
    void (*flush_cb)(const GuiRect *area, const GuiColor *pixels);
    /* Optional HW 2D fill (DMA2D / PPA). NULL -> software fill. */
    void (*fill_rect_cb)(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c);
} GuiHal;
```

That is the entire contract. Everything below is the surrounding wiring.

---

## 1. The universal porting sequence

Regardless of platform, an eGUI port does the same five steps:

1. **Own the context.** Declare one `static GuiCtx ctx;` and two static tile
   buffers `GuiColor tile_bufs[2][SCREEN_W * EGUI_TILE_H];`.
2. **Build the HAL.** Fill in `screen_w`, `screen_h`, `flush_cb`, and (optionally)
   `fill_rect_cb`.
3. **Load assets.** Run the AOT toolchain and `#include` the generated tables:
   ```bash
   python3 tools/css2c.py assets/app.css --color-format rgb565 --class-bits 16 > app_style.h
   python3 tools/font2c.py --fallback-mono > app_font.h
   python3 tools/img2c.py --icon logo --color-format rgb565 > app_icons.h
   ```
4. **Initialize.** `egui_init(&ctx, hal, &stylesheet);` then add your widget
   tree with `egui_add_node` + the per-widget setters.
5. **Drive the loop.** Feed input events, advance timers, and render:
   ```c
   while (1) {
       drain_input(&ctx);                 /* your touch/key/event source */
       egui_tick(&ctx, now_ms);          /* animations, toasts, timers */
       egui_render_frame(&ctx, tile_bufs);
       HAL_Delay(16);                    /* ~60 Hz on MCU; the desktop port drives its own cadence */
   }
   ```

`GuiCtx` is **not thread-safe** — drive it from a single thread/task. If you
run a background worker (e.g. an LLM/agent thread), hand its output to the GUI
through the lock-free `GuiWorkerQueue` (`include/egui/async.h`), never by
calling `egui_*` from two threads.

---

## 2. Tile double-buffering

`egui_render_frame` / `egui_render_rect` walk the dirty region in
`EGUI_TILE_H`-row strips and **ping-pong** `tile_bufs[0..1]`
(`buf_idx ^= 1`). The intent is to overlap hardware upload with CPU work:
while tile `i` is in the middle of `flush_cb` (DMA to the panel), the CPU can
already rasterize tile `i+1` into the other buffer.

- **MCU (RGB565, `EGUI_TILE_H=24`):** each tile buffer is `SCREEN_W * 24`
  pixels = `SCREEN_W * 48` bytes. A 320×240 panel needs two 15 KB buffers.
- **Desktop (ARGB8888, `EGUI_TILE_H=64`):** `SCREEN_W * 64` bytes per tile.

`flush_cb` receives an `area` (`GuiRect`, the tile's screen bounds) and `pixels`
(the start of that tile's rows, stride = `SCREEN_W`). A correct `flush_cb`
must:

- Set the panel's GRAM window to `area` before the transfer (the SPI/RGB
  address-latch sequence).
- Transfer `(x2-x1+1) * (y2-y1+1)` pixels in `GuiColor`-sized chunks.
- **May return before the DMA finishes** — the core does not block on the
  panel, so a busy `flush_cb` is fine as long as it respects
  `tile_bufs` ping-ponging.

`fill_rect_cb` (optional) offloads solid fills to 2D hardware (STM32 `DMA2D`,
ESP32 `PPA`/`esp_lcd` fill, RISC-V `dma2d`). Leaving it `NULL` falls back to a
software fill, which is correct but ~20× slower on large fills.

---

## 3. STM32 (Cortex-M4/M7) — [`port/mcu/port_stm32.c`](../port/mcu/port_stm32.c)

The STM32 template is **stub-checkable**: build it with
`-DEGUI_PORT_STM32_STUB` for a `gcc -fsyntax-only` typecheck, or with the vendor
HAL for a real build.

Wiring summary (kept explicit, no BSP layered on top):

- `flush_cb` = `spi_flush_tile`: blocks only if a previous DMA transfer is
  still in flight (`while (s_spi_dma_busy) { __WFI(); }`), sets the LCD GRAM
  window + CS, then kicks off `HAL_SPI_Transmit_DMA`. `HAL_SPI_TxCpltCallback`
  chains any remaining `0xFFFF` chunks and clears `s_spi_dma_busy` + CS on
  completion so CPU overlaps the alternate `egui_port_tile_bufs()` buffer.
- `fill_rect_cb` = `dma2d_fill`: `DMA2D` register→memory fill
  (`DMA2D_OUTPUT_RGB565`, `OutputOffset = stride - w`).
- Touch (e.g. XPT2046 / FT6236) is IRQ-to-queue in your BSP; feed the result
  into `egui_input_touch(&ctx, x, y, pressed)`.

Build options: `-DEGUI_DESKTOP=0` (default), and let the top-level CMake check
your port with `-DEGUI_CHECK_MCU_PORTS=ON` (syntax/warning check, no link).

---

## 4. ESP32 / ESP32-S3 — [`port/mcu/port_esp32.c`](../port/mcu/port_esp32.c)

Same shape as STM32, using `esp_lcd` instead of vendor HAL SPI:

- `egui_port_init()` allocates two internal DMA-capable ping-pong tile buffers
  (`MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`, exposed via `egui_port_tile_bufs()`)
  and creates a binary semaphore (`s_flush_done`) released by
  `egui_port_on_color_trans_done` (`IRAM_ATTR` ISR callback).
- `flush_cb` waits on `s_flush_done` only for the previous transfer, then calls
  `esp_lcd_panel_draw_bitmap` and returns immediately so DMA overlaps CPU work.
- `fill_rect_cb` uses `esp_lcd` fill / PPA if available, else `NULL`.
- `screen_w`/`screen_h` come from your `esp_lcd` panel config.
- Touch: `touch_element`/`touch_sensor` results → `egui_input_touch`.

ESP32-S3's PPA hardware fills are a good fit for `fill_rect_cb`.

---

## 5. PC desktop & simulator — [`port/desktop/`](../port/desktop/)

The desktop family uses SDL2 and runs the **32-bit** profile
(`EGUI_DESKTOP=1`, `EGUI_COLOR_DEPTH=32`):

| Port | Purpose |
| :--- | :--- |
| [`sim/sim_port.h`](../port/sim/sim_port.h) + [`sim/port_sdl2.c`](../port/sim/port_sdl2.c) | 320×240 MCU simulator; deterministic headless PPM output |
| [`desktop/pc_port.h`](../port/desktop/pc_port.h) + [`desktop/port_pc_sdl2.c`](../port/desktop/port_pc_sdl2.c) | Resizable native desktop port (HiDPI, wheel, OS cursors, clipboard/IME, `SDL_DROPFILE`) |

Differences from the MCU ports:

- **Resize & Handles:** the desktop port supports both multi-instance `PcPort *`
  handles (`pc_port_create` .. `pc_port_destroy`) and legacy global `pc_*`
  wrappers, handles `egui_resize`, and re-doubles tile buffers when enlarged;
  `F12` toggles the runtime Debug Inspector HUD (`EGUI_DEBUG_*`).
- **`flush_cb`** blits the tile into the SDL surface (or texture) and calls
  `SDL_UpdateWindowSurface`-style upload.
- **Event intake:** `SDL_PollEvent` → `egui_input_pointer_*`, `egui_input_key`,
  `egui_input_wheel`, and `egui_input_set_composition` (IME) — the simulator
  uses a minimal keyboard instead.
- **FreeType backend:** optional. Call `egui_ft_create_ex(&backend, "Noto Sans",
  14, "Noto Sans Mono", 14)` and `egui_set_font_backend(&ctx, &backend)` to
  enable UTF-8 / CJK / monospace glyph rendering (see
  [CSS.md](CSS.md) § Fonts and `include/egui/ft.h`).

The **AI worker** bridge is exercised in
[`examples/pc_workbench/pc_worker.c`](../examples/pc_workbench/pc_worker.c):
a background SDL2 thread streams tool-call + Markdown events into the GUI via
`GuiWorkerQueue` and wakes the render loop with `pc_wake()` (breaks
`SDL_WaitEventTimeout`).

---

## 6. RISC-V

There is no shipped RISC-V port, but the MCU profile compiles to any RISC-V
target with a C11 toolchain. The only platform-specific work is `flush_cb` /
`fill_rect_cb` for your display controller. If your chip has a 2D DMA
(`dma2d`, `PMA`, or a vendor PPA), wire it to `fill_rect_cb`; otherwise leave
it `NULL`. Verify the port with the same
`-DEGUI_CHECK_MCU_PORTS=ON`-style syntax check used for the ARM templates.

---

## 7. Porting checklist

- [ ] One `static GuiCtx` + two tile buffers, sized for your panel.
- [ ] `flush_cb` sets the GRAM window and streams exactly the tile pixels.
- [ ] `fill_rect_cb` wired to HW 2D (or `NULL`).
- [ ] Touch/key events routed to the matching `egui_input_*` calls.
- [ ] `egui_tick` advanced every frame for animations/toasts.
- [ ] Assets baked with the AOT tools (`css2c` / `font2c` / `img2c`) for the
      right `--color-format` (RGB565 on MCU, ARGB8888 on desktop).
- [ ] Background work (if any) crosses the thread boundary only via
      `GuiWorkerQueue`.
- [ ] `cmake -DEGUI_CHECK_MCU_PORTS=ON` (or your equivalent syntax check)
      passes with no warnings.

---

## 8. Centralized configuration & ABI self-check

To customize pool limits (`EGUI_MAX_NODES`, `EGUI_TILE_H`) or disable unused widgets (`EGUI_USE_*`) without passing dozens of `-D` flags, copy [`include/egui/egui_user_config.h.template`](../include/egui/egui_user_config.h.template) into your project as `egui_user_config.h` and compile both eGUI and your application with:

```text
-DEGUI_USER_CONFIG="egui_user_config.h"
```

When linking against a prebuilt `libegui_core` / `libegui_desktop` library, use `EGUI_INIT_CHECKED(&ctx, hal, &sheet)` instead of `egui_init()` to verify at startup that the caller's header profile, `EGUI_USE_*` layout, and `EGUI_VERSION` match the compiled library ABI.
