/*
 * port_wasm.c - WebAssembly / Emscripten RGBA canvas bridge for eGUI.
 */
#include "wasm_port.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

struct WasmPort {
    int width;
    int height;
    uint32_t *rgba_fb;
    GuiColor *tiles[2];
    int tile_cap_w;
    bool ptr_down;
};

static WasmPort *g_active_wasm = NULL;

/** Pack GuiColor (ARGB8888 or RGB565) into HTML5 ImageData RGBA byte order. */
static uint32_t to_canvas_rgba_le(GuiColor c)
{
#if EGUI_COLOR_DEPTH == 32
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    uint32_t a = 0xFFu;
#else
    uint32_t r5 = (uint32_t)((c >> 11) & 0x1Fu);
    uint32_t g6 = (uint32_t)((c >> 5) & 0x3Fu);
    uint32_t b5 = (uint32_t)(c & 0x1Fu);
    uint32_t r = (r5 << 3) | (r5 >> 2);
    uint32_t g = (g6 << 2) | (g6 >> 4);
    uint32_t b = (b5 << 3) | (b5 >> 2);
    uint32_t a = 0xFFu;
#endif
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    return (r << 24) | (g << 16) | (b << 8) | a;
#else
    return (a << 24) | (b << 16) | (g << 8) | r;
#endif
}

/** Allocate or resize the RGBA framebuffer and tile scratch buffers with overflow checks. */
static int wasm_alloc_buffers(WasmPort *p, int w, int h)
{
    if (!p || w <= 0 || h <= 0 || w > INT16_MAX || h > INT16_MAX) return -1;
    if ((size_t)w > SIZE_MAX / (size_t)h / sizeof(uint32_t)) return -1;
    if ((size_t)w > SIZE_MAX / (size_t)EGUI_TILE_H / sizeof(GuiColor)) return -1;

    uint32_t *fb = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!fb) return -1;

    GuiColor *t0 = p->tiles[0];
    GuiColor *t1 = p->tiles[1];
    int cap_w = p->tile_cap_w;
    if (w > cap_w || !t0 || !t1) {
        size_t tbytes = (size_t)w * (size_t)EGUI_TILE_H * sizeof(GuiColor);
        GuiColor *nt0 = (GuiColor *)malloc(tbytes);
        GuiColor *nt1 = nt0 ? (GuiColor *)malloc(tbytes) : NULL;
        if (!nt0 || !nt1) {
            free(nt0);
            free(nt1);
            free(fb);
            return -1;
        }
        free(p->tiles[0]);
        free(p->tiles[1]);
        t0 = nt0;
        t1 = nt1;
        cap_w = w;
    }

    free(p->rgba_fb);
    p->rgba_fb = fb;
    p->tiles[0] = t0;
    p->tiles[1] = t1;
    p->tile_cap_w = cap_w;
    p->width = w;
    p->height = h;
    return 0;
}

/** GuiHal::flush_cb: copy a rasterized tile into the active WasmPort's RGBA canvas buffer. */
static void wasm_flush(const GuiRect *area, const GuiColor *pixels)
{
    WasmPort *p = g_active_wasm;
    if (!p || !p->rgba_fb || !area || !pixels) return;
    if (area->x2 < area->x1 || area->y2 < area->y1) return;

    int32_t span = (int32_t)(area->x2 - area->x1 + 1);
    for (int16_t y = area->y1; y <= area->y2 && y < p->height; y++) {
        if (y >= 0 && area->x1 < p->width) {
            int16_t x1 = area->x1 < 0 ? 0 : area->x1;
            int16_t x2 = area->x2 >= p->width ? (int16_t)(p->width - 1) : area->x2;
            uint32_t *dst = p->rgba_fb + (size_t)y * (size_t)p->width + (size_t)x1;
            const GuiColor *src = pixels + (x1 - area->x1);
            for (int16_t x = x1; x <= x2; x++) {
                *dst++ = to_canvas_rgba_le(*src++);
            }
        }
        pixels += span;
    }
}

/** Create a WasmPort with default 800x600 dimensions or cfg overrides. */
WasmPort *wasm_port_create(const WasmPortConfig *cfg)
{
    WasmPort *p = (WasmPort *)calloc(1u, sizeof(WasmPort));
    if (!p) return NULL;
    int w = (cfg && cfg->width > 0) ? cfg->width : 800;
    int h = (cfg && cfg->height > 0) ? cfg->height : 600;
    if (wasm_alloc_buffers(p, w, h) != 0) {
        free(p);
        return NULL;
    }
    g_active_wasm = p;
    return p;
}

/** Release RGBA framebuffer, tile buffers, and clear global active pointer if matching. */
void wasm_port_destroy(WasmPort *p)
{
    if (!p) return;
    if (g_active_wasm == p) g_active_wasm = NULL;
    free(p->rgba_fb);
    free(p->tiles[0]);
    free(p->tiles[1]);
    free(p);
}

/** Mark @p p active and return its GuiHal descriptor targeting wasm_flush. */
GuiHal wasm_port_hal(WasmPort *p)
{
    g_active_wasm = p;
    if (!p) return (GuiHal){0, 0, NULL, NULL};
    return (GuiHal){(int16_t)p->width, (int16_t)p->height, wasm_flush, NULL};
}

/** Return the double-buffered tile scratch buffers for @p p. */
GuiColor **wasm_port_tile_bufs(WasmPort *p)
{
    return p ? p->tiles : NULL;
}

/** Reallocate Wasm framebuffer and tiles to @p w x @p h and resize @p ctx if non-NULL. */
int wasm_port_resize(WasmPort *p, GuiCtx *ctx, int w, int h)
{
    if (!p || w < 1 || h < 1) return -1;
    if (wasm_alloc_buffers(p, w, h) != 0) return -1;
    if (ctx) egui_resize(ctx, (int16_t)w, (int16_t)h);
    return 0;
}

/** Render dirty/relayout regions of @p ctx into @p p's RGBA pixel buffer. */
void wasm_port_render(WasmPort *p, GuiCtx *ctx)
{
    if (!p || !ctx) return;
    g_active_wasm = p;
    if (ctx->has_dirty || ctx->relayout) {
        egui_render_frame(ctx, p->tiles);
    }
}

#ifdef __EMSCRIPTEN__
/** Emscripten JS bridge blitting heap RGBA bytes onto the target HTML5 2D canvas. */
EM_JS(void, egui_wasm_blit_canvas, (const char *canvas_id, const uint32_t *ptr, int w, int h), {
    var sel = canvas_id ? UTF8ToString(canvas_id) : "egui-canvas";
    var el = document.getElementById(sel) || document.querySelector("canvas");
    if (!el) return;
    if (el.width != = w) el.width = w;
    if (el.height != = h) el.height = h;
    var ctx = el.getContext("2d");
    if (!ctx) return;
    var p = ptr >>> 0;
    var len = w * h * 4;
    var view = new Uint8ClampedArray(HEAPU8.buffer, p, len);
    var img;
    if (typeof SharedArrayBuffer != = "undefined" && HEAPU8.buffer instanceof SharedArrayBuffer) {
        img = ctx.createImageData(w, h);
        img.data.set(view);
    } else {
        img = new ImageData(view, w, h);
    }
    ctx.putImageData(img, 0, 0);
});
#endif

/** Present @p p's RGBA buffer to @p canvas_id in Emscripten builds (no-op on native host). */
void wasm_port_present(WasmPort *p, const char *canvas_id)
{
    if (!p || !p->rgba_fb) return;
#ifdef __EMSCRIPTEN__
    egui_wasm_blit_canvas(canvas_id, p->rgba_fb, p->width, p->height);
#else
    (void)canvas_id;
#endif
}

/** Return read-only pointer to packed RGBA canvas pixels and optionally its width/height. */
const uint32_t *wasm_port_rgba_pixels(const WasmPort *p, int *out_w, int *out_h)
{
    if (!p) {
        if (out_w) *out_w = 0;
        if (out_h) *out_h = 0;
        return NULL;
    }
    if (out_w) *out_w = p->width;
    if (out_h) *out_h = p->height;
    return p->rgba_fb;
}

/** Dispatch pointer move/down/up/leave events (EguiWasmPtrKind) into @p ctx. */
void wasm_port_on_pointer(WasmPort *p, GuiCtx *ctx, int16_t x, int16_t y, uint8_t kind)
{
    if (!ctx) return;
    if (kind == (uint8_t)EGUI_WASM_PTR_LEAVE) {
        if (p && p->ptr_down) {
            p->ptr_down = false;
            egui_input_touch(ctx, -1, -1, false);
        }
        egui_input_pointer_leave(ctx);
    } else if (kind == (uint8_t)EGUI_WASM_PTR_MOVE) {
        egui_input_pointer_move(ctx, x, y);
        if (p && p->ptr_down) {
            egui_input_touch(ctx, x, y, true);
        }
    } else if (kind == (uint8_t)EGUI_WASM_PTR_DOWN) {
        if (p) p->ptr_down = true;
        egui_input_touch(ctx, x, y, true);
    } else if (kind == (uint8_t)EGUI_WASM_PTR_UP) {
        if (p) p->ptr_down = false;
        egui_input_touch(ctx, x, y, false);
    }
}

/** Dispatch vertical browser wheel delta @p dy at (@p x, @p y) into @p ctx. */
void wasm_port_on_wheel(WasmPort *p, GuiCtx *ctx, int16_t x, int16_t y, int16_t dy)
{
    (void)p;
    if (!ctx) return;
    egui_input_wheel(ctx, x, y, 0, dy);
}

/** Map browser KeyboardEvent keyCode values and modifiers to eGUI GuiKey constants. */
static bool dom_key_to_egui(uint32_t dom_code, uint8_t mods, GuiKey *out_key)
{
    bool ctrl = (mods & (EGUI_MOD_CTRL | EGUI_MOD_META)) != 0u;
    if (ctrl) {
        if (dom_code == 65u) {
            *out_key = EGUI_KEY_SELECT_ALL;
            return true;
        }
        if (dom_code == 89u) {
            *out_key = EGUI_KEY_REDO;
            return true;
        }
        if (dom_code == 90u) {
            *out_key = (mods & EGUI_MOD_SHIFT) ? EGUI_KEY_REDO : EGUI_KEY_UNDO;
            return true;
        }
        if (dom_code == 75u) {
            *out_key = EGUI_KEY_CMD_PALETTE;
            return true;
        }
    }
    switch (dom_code) {
    case 8u:
        *out_key = EGUI_KEY_BACKSPACE;
        return true;
    case 9u:
        *out_key = (mods & EGUI_MOD_SHIFT) ? EGUI_KEY_SHIFT_TAB : EGUI_KEY_TAB;
        return true;
    case 13u:
        *out_key = EGUI_KEY_ENTER;
        return true;
    case 27u:
        *out_key = EGUI_KEY_ESCAPE;
        return true;
    case 32u:
        *out_key = EGUI_KEY_SPACE;
        return true;
    case 33u:
        *out_key = EGUI_KEY_PAGE_UP;
        return true;
    case 34u:
        *out_key = EGUI_KEY_PAGE_DOWN;
        return true;
    case 35u:
        *out_key = EGUI_KEY_END;
        return true;
    case 36u:
        *out_key = EGUI_KEY_HOME;
        return true;
    case 37u:
        *out_key = EGUI_KEY_LEFT;
        return true;
    case 38u:
        *out_key = EGUI_KEY_UP;
        return true;
    case 39u:
        *out_key = EGUI_KEY_RIGHT;
        return true;
    case 40u:
        *out_key = EGUI_KEY_DOWN;
        return true;
    case 46u:
        *out_key = EGUI_KEY_DELETE;
        return true;
    default:
        return false;
    }
}

/** Translate a DOM key event into GuiKey and deliver it to @p ctx. */
void wasm_port_on_key(WasmPort *p, GuiCtx *ctx, uint32_t dom_key_code, uint8_t mods, bool pressed)
{
    (void)p;
    if (!ctx) return;
    GuiKey gk = EGUI_KEY_ENTER;
    if (dom_key_to_egui(dom_key_code, mods, &gk)) {
        egui_input_key_mod(ctx, gk, mods, pressed);
    }
}

/** Forward non-empty UTF-8 text input from DOM input events into @p ctx. */
void wasm_port_on_text(WasmPort *p, GuiCtx *ctx, const char *utf8)
{
    (void)p;
    if (!ctx || !utf8 || !utf8[0]) return;
    egui_input_text(ctx, utf8);
}

/** Advance @p ctx timers and transitions by @p dt_ms milliseconds. */
bool wasm_port_tick(WasmPort *p, GuiCtx *ctx, uint32_t dt_ms)
{
    (void)p;
    if (!ctx) return false;
    return egui_tick(ctx, dt_ms);
}
