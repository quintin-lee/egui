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

/** Pointer event categories forwarded from DOM mouse/touch handlers to wasm_port_on_pointer(). */
typedef enum {
    EGUI_WASM_PTR_MOVE = 0,
    EGUI_WASM_PTR_DOWN = 1,
    EGUI_WASM_PTR_UP = 2,
    EGUI_WASM_PTR_LEAVE = 3
} EguiWasmPtrKind;

/** Initial canvas geometry for creating a WebAssembly port instance. */
typedef struct {
    int width;
    int height;
} WasmPortConfig;

/** Allocate a WasmPort with ARIA/RGBA canvas backing store and ping-pong tile buffers. */
EGUI_PORT_API WasmPort *wasm_port_create(const WasmPortConfig *cfg);
/** Free RGBA framebuffer, tile buffers, and WasmPort instance. */
EGUI_PORT_API void wasm_port_destroy(WasmPort *p);
/** Bind @p p as the active Wasm destination and return its GuiHal descriptor. */
EGUI_PORT_API GuiHal wasm_port_hal(WasmPort *p);
/** Return the double-buffered tile scratch buffers owned by @p p. */
EGUI_PORT_API GuiColor **wasm_port_tile_bufs(WasmPort *p);
/** Reallocate RGBA backing store and tile buffers to @p w x @p h and resize @p ctx. */
EGUI_PORT_API int wasm_port_resize(WasmPort *p, GuiCtx *ctx, int w, int h);
/** Rasterize dirty/relayout regions of @p ctx into @p p's RGBA canvas buffer. */
EGUI_PORT_API void wasm_port_render(WasmPort *p, GuiCtx *ctx);
/** Copy @p p's RGBA pixel buffer into the HTML5 2D canvas identified by @p canvas_id. */
EGUI_PORT_API void wasm_port_present(WasmPort *p, const char *canvas_id);
/** Return read-only pointer to packed little-endian RGBA canvas pixels (and dimensions). */
EGUI_PORT_API const uint32_t *wasm_port_rgba_pixels(const WasmPort *p, int *out_w, int *out_h);

/** Forward DOM pointer move/down/up/leave events (@p kind = EguiWasmPtrKind) to @p ctx. */
EGUI_PORT_API void wasm_port_on_pointer(WasmPort *p, GuiCtx *ctx, int16_t x, int16_t y,
                                        uint8_t kind);
/** Forward vertical mouse-wheel deltas from the browser canvas to @p ctx. */
EGUI_PORT_API void wasm_port_on_wheel(WasmPort *p, GuiCtx *ctx, int16_t x, int16_t y, int16_t dy);
/** Translate a DOM keyCode and EGUI_MOD_* bitmask into GuiKey and dispatch to @p ctx. */
EGUI_PORT_API void wasm_port_on_key(WasmPort *p, GuiCtx *ctx, uint32_t dom_key_code, uint8_t mods,
                                    bool pressed);
/** Forward committed UTF-8 text input from the DOM to @p ctx. */
EGUI_PORT_API void wasm_port_on_text(WasmPort *p, GuiCtx *ctx, const char *utf8);
/** Advance UI animations and timers by @p dt_ms milliseconds; returns true while active. */
EGUI_PORT_API bool wasm_port_tick(WasmPort *p, GuiCtx *ctx, uint32_t dt_ms);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_WASM_PORT_H */
