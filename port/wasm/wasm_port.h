/*
 * wasm_port.h - WebAssembly / Emscripten RGBA canvas port interface for eGUI.
 *
 * Also compiles cleanly on native desktop hosts for headless unit testing of
 * ARGB->RGBA framebuffer blitting, resizing, and DOM event routing.
 */
#ifndef EGUI_WASM_PORT_H
#define EGUI_WASM_PORT_H

#include "egui/egui.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WasmPort WasmPort;

typedef enum {
    EGUI_WASM_PTR_MOVE = 0,
    EGUI_WASM_PTR_DOWN = 1,
    EGUI_WASM_PTR_UP = 2,
    EGUI_WASM_PTR_LEAVE = 3
} EguiWasmPtrKind;

typedef struct {
    int width;
    int height;
} WasmPortConfig;

EGUI_PORT_API WasmPort *wasm_port_create(const WasmPortConfig *cfg);
EGUI_PORT_API void wasm_port_destroy(WasmPort *p);
EGUI_PORT_API GuiHal wasm_port_hal(WasmPort *p);
EGUI_PORT_API GuiColor **wasm_port_tile_bufs(WasmPort *p);
EGUI_PORT_API int wasm_port_resize(WasmPort *p, GuiCtx *ctx, int w, int h);
EGUI_PORT_API void wasm_port_render(WasmPort *p, GuiCtx *ctx);
EGUI_PORT_API void wasm_port_present(WasmPort *p, const char *canvas_id);
EGUI_PORT_API const uint32_t *wasm_port_rgba_pixels(const WasmPort *p, int *out_w, int *out_h);

EGUI_PORT_API void wasm_port_on_pointer(WasmPort *p, GuiCtx *ctx, int16_t x, int16_t y, uint8_t kind);
EGUI_PORT_API void wasm_port_on_wheel(WasmPort *p, GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
EGUI_PORT_API void wasm_port_on_key(WasmPort *p, GuiCtx *ctx, uint32_t dom_key_code,
                                    uint8_t mods, bool pressed);
EGUI_PORT_API void wasm_port_on_text(WasmPort *p, GuiCtx *ctx, const char *utf8);
EGUI_PORT_API bool wasm_port_tick(WasmPort *p, GuiCtx *ctx, uint32_t dt_ms);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_WASM_PORT_H */
