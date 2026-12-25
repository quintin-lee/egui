/*
 * examples/wasm_demo/main.c - Minimal Emscripten Canvas 2D application.
 */
#include "wasm_port.h"
#include "wasm_style.h"
#include "font_ui.h"

#include <stddef.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define WASM_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define WASM_EXPORT
#endif

WASM_EXPORT int demo_init(int width, int height);
WASM_EXPORT void demo_frame(uint32_t dt_ms);
WASM_EXPORT void demo_pointer(int x, int y, int kind);
WASM_EXPORT void demo_wheel(int x, int y, int dy);
WASM_EXPORT void demo_key(uint32_t key_code, uint8_t mods, int pressed);
WASM_EXPORT void demo_text(const char *utf8);
WASM_EXPORT void demo_resize(int width, int height);

static WasmPort *g_port = NULL;
static GuiCtx g_ctx;
static int g_clicks = 0;
static char g_btn_label[32] = "Clicks: 0";

static void on_btn_click(GuiIdx node, void *user)
{
    (void)user;
    g_clicks++;
    int n = g_clicks;
    char tmp[16];
    int k = 0;
    do {
        tmp[k++] = (char)('0' + (n % 10));
        n /= 10;
    } while (n > 0 && k < 15);
    const char *pfx = "Clicks: ";
    int pos = 0;
    while (pfx[pos]) {
        g_btn_label[pos] = pfx[pos];
        pos++;
    }
    while (k > 0 && pos < 30) {
        g_btn_label[pos++] = tmp[--k];
    }
    g_btn_label[pos] = '\0';
    egui_set_text(&g_ctx, node, g_btn_label);
}

WASM_EXPORT
int demo_init(int width, int height)
{
    if (g_port) {
        wasm_port_destroy(g_port);
        g_port = NULL;
    }
    WasmPortConfig cfg = { width, height };
    g_port = wasm_port_create(&cfg);
    if (!g_port) return -1;

    egui_init(&g_ctx, wasm_port_hal(g_port), &g_ui_sheet);
    egui_set_font(&g_ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx btn = egui_add_node(&g_ctx, root, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, btn, g_btn_label);
    egui_set_on_click(&g_ctx, btn, on_btn_click);
    egui_layout(&g_ctx);
    return 0;
}

WASM_EXPORT
void demo_frame(uint32_t dt_ms)
{
    if (!g_port) return;
    (void)wasm_port_tick(g_port, &g_ctx, dt_ms);
    wasm_port_render(g_port, &g_ctx);
    wasm_port_present(g_port, "egui-canvas");
}

WASM_EXPORT
void demo_pointer(int x, int y, int kind)
{
    if (!g_port) return;
    wasm_port_on_pointer(g_port, &g_ctx, (int16_t)x, (int16_t)y, (uint8_t)kind);
}

WASM_EXPORT
void demo_wheel(int x, int y, int dy)
{
    if (!g_port) return;
    wasm_port_on_wheel(g_port, &g_ctx, (int16_t)x, (int16_t)y, (int16_t)dy);
}

WASM_EXPORT
void demo_key(uint32_t key_code, uint8_t mods, int pressed)
{
    if (!g_port) return;
    wasm_port_on_key(g_port, &g_ctx, key_code, mods, pressed != 0);
}

WASM_EXPORT
void demo_text(const char *utf8)
{
    if (!g_port) return;
    wasm_port_on_text(g_port, &g_ctx, utf8);
}

WASM_EXPORT
void demo_resize(int width, int height)
{
    if (!g_port) return;
    (void)wasm_port_resize(g_port, &g_ctx, width, height);
}

int main(void)
{
    if (demo_init(800, 600) == 0) {
        demo_frame(0u);
    }
    return 0;
}
