/*
 * demo_common.h - Shared MCU-profile (320x240 RGB565) harness for standalone
 * per-widget demo executables in examples/widgets/.
 */
#ifndef EGUI_WIDGET_DEMO_COMMON_H
#define EGUI_WIDGET_DEMO_COMMON_H

#include "egui/egui.h"
#include "font_ui.h"
#include "sim_port.h"
#include "widgets_style.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEMO_W 320
#define DEMO_H 240

typedef struct {
    char buf[2][80];
    uint8_t cur;
} DemoText;

typedef void (*DemoBuildFn)(GuiIdx body);
typedef void (*DemoTickFn)(uint32_t dt_ms);

static GuiCtx g_ctx;
static GuiColor g_tiles[2][DEMO_W * EGUI_TILE_H];
static GuiColor *g_tile_bufs[2];
static GuiIdx g_demo_root = EGUI_NULL_IDX;
static GuiIdx g_demo_body = EGUI_NULL_IDX;
static GuiIdx g_demo_status = EGUI_NULL_IDX;
static DemoText g_demo_status_slot;
static bool g_demo_overflow = false;

static inline GuiIdx demo_node(GuiIdx parent, uint8_t tag, GuiClassMask cls)
{
    GuiIdx idx = egui_add_node(&g_ctx, parent, tag, cls);
    if (idx == EGUI_NULL_IDX && !g_demo_overflow) {
        g_demo_overflow = true;
        fprintf(stderr, "demo: node pool exhausted (EGUI_MAX_NODES=%d)\n", EGUI_MAX_NODES);
    }
    return idx;
}

static inline void demo_set_text(GuiIdx node, DemoText *slot, const char *text)
{
    if (node == EGUI_NULL_IDX || !slot || !text) return;
    if (strcmp(slot->buf[slot->cur], text) == 0) return;
    slot->cur ^= 1u;
    snprintf(slot->buf[slot->cur], sizeof(slot->buf[0]), "%s", text);
    egui_set_text(&g_ctx, node, slot->buf[slot->cur]);
}

static inline void demo_set_text_fmt(GuiIdx node, DemoText *slot, const char *fmt, ...)
{
    char tmp[80];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    demo_set_text(node, slot, tmp);
}

static inline GuiIdx demo_label(GuiIdx parent, GuiClassMask cls, const char *text)
{
    GuiIdx l = demo_node(parent, TAG_LABEL, cls);
    if (l != EGUI_NULL_IDX && text) egui_set_text(&g_ctx, l, text);
    return l;
}

static inline GuiIdx demo_btn(GuiIdx parent, GuiClassMask cls, const char *text,
                              void (*on_click)(GuiIdx, void *))
{
    GuiIdx b = demo_node(parent, TAG_BTN, cls);
    if (b != EGUI_NULL_IDX) {
        if (text) egui_set_text(&g_ctx, b, text);
        if (on_click) egui_set_on_click(&g_ctx, b, on_click);
    }
    return b;
}

static inline void demo_status(const char *fmt, ...)
{
    if (g_demo_status == EGUI_NULL_IDX) return;
    char tmp[80];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    demo_set_text(g_demo_status, &g_demo_status_slot, tmp);
}

static inline void demo_build_shell(const char *title)
{
    egui_init(&g_ctx, sim_hal(), &g_wstyle_sheet);
    egui_set_font(&g_ctx, &g_font_ui);

    g_demo_root = demo_node(EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx hdr = demo_node(g_demo_root, TAG_BOX, CLS_HDR);
    demo_label(hdr, CLS_HDRTXT, title ? title : "Demo");
    demo_label(hdr, CLS_HDRDIM, "MCU");

    g_demo_body = demo_node(g_demo_root, TAG_BOX, CLS_BODY);

    GuiIdx ftr = demo_node(g_demo_root, TAG_BOX, CLS_HDR);
    g_demo_status = demo_label(ftr, CLS_HDRDIM | CLS_GROW, "Ready");
}

static inline void demo_headless_swipe(int x1, int y1, int x2, int y2)
{
    egui_input_touch(&g_ctx, (int16_t)x1, (int16_t)y1, true);
    egui_render_frame(&g_ctx, g_tile_bufs);
    for (int s = 1; s <= 8; s++) {
        int x = x1 + ((x2 - x1) * s) / 8;
        int y = y1 + ((y2 - y1) * s) / 8;
        egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true);
        egui_render_frame(&g_ctx, g_tile_bufs);
    }
    egui_input_touch(&g_ctx, (int16_t)x2, (int16_t)y2, false);
}

static inline int demo_run(int argc, char **argv, const char *title, DemoBuildFn build_fn,
                           DemoTickFn tick_fn)
{
    int headless = 0, frames = 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless"))
            headless = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = argv[++i];
    }
    if (headless && !dump) dump = "demo_frame.ppm";
    if (sim_init(headless, frames) != 0) return 1;

    demo_build_shell(title);
    if (build_fn) build_fn(g_demo_body);

    g_tile_bufs[0] = g_tiles[0];
    g_tile_bufs[1] = g_tiles[1];
    egui_layout(&g_ctx);
    egui_invalidate(&g_ctx, (GuiRect){0, 0, DEMO_W - 1, DEMO_H - 1});

    if (headless) {
        egui_render_frame(&g_ctx, g_tile_bufs);
        for (int i = 0; i < frames; i++) {
            int redraw = 0;
            if (!sim_poll(&g_ctx, &redraw)) break;
            egui_tick(&g_ctx, 16u);
            if (tick_fn) tick_fn(16u);
            if (redraw || g_ctx.has_dirty) egui_render_frame(&g_ctx, g_tile_bufs);
        }
        for (int i = 1; i < argc; i++) {
            int x, y, x2, y2, ms;
            if (!strcmp(argv[i], "--click") && i + 1 < argc &&
                sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
                egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true);
                egui_render_frame(&g_ctx, g_tile_bufs);
                egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, false);
            } else if (!strcmp(argv[i], "--move") && i + 1 < argc &&
                       sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
                egui_input_pointer_move(&g_ctx, (int16_t)x, (int16_t)y);
            } else if (!strcmp(argv[i], "--swipe") && i + 1 < argc &&
                       sscanf(argv[++i], "%d,%d,%d,%d", &x, &y, &x2, &y2) == 4) {
                demo_headless_swipe(x, y, x2, y2);
            } else if (!strcmp(argv[i], "--tick") && i + 1 < argc) {
                ms = atoi(argv[++i]);
                while (ms > 0) {
                    uint32_t step = (ms > 16) ? 16u : (uint32_t)ms;
                    egui_tick(&g_ctx, step);
                    if (tick_fn) tick_fn(step);
                    if (g_ctx.has_dirty) egui_render_frame(&g_ctx, g_tile_bufs);
                    ms -= (int)step;
                }
            } else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
                const char *k = argv[++i];
                if (!strcmp(k, "tab"))
                    egui_input_focus_next(&g_ctx);
                else if (!strcmp(k, "enter")) {
                    egui_input_key(&g_ctx, EGUI_KEY_ENTER, true);
                    egui_render_frame(&g_ctx, g_tile_bufs);
                    egui_input_key(&g_ctx, EGUI_KEY_ENTER, false);
                } else if (!strcmp(k, "space")) {
                    egui_input_key(&g_ctx, EGUI_KEY_SPACE, true);
                    egui_render_frame(&g_ctx, g_tile_bufs);
                    egui_input_key(&g_ctx, EGUI_KEY_SPACE, false);
                } else if (!strcmp(k, "escape"))
                    egui_input_key(&g_ctx, EGUI_KEY_ESCAPE, true);
                else if (!strcmp(k, "left"))
                    egui_input_key(&g_ctx, EGUI_KEY_LEFT, true);
                else if (!strcmp(k, "right"))
                    egui_input_key(&g_ctx, EGUI_KEY_RIGHT, true);
                else if (!strcmp(k, "up"))
                    egui_input_key(&g_ctx, EGUI_KEY_UP, true);
                else if (!strcmp(k, "down"))
                    egui_input_key(&g_ctx, EGUI_KEY_DOWN, true);
            }
            egui_render_frame(&g_ctx, g_tile_bufs);
        }
        sim_dump(dump);
        sim_shutdown();
        return g_demo_overflow ? 1 : 0;
    }

    int redraw = 1;
    while (sim_poll(&g_ctx, &redraw)) {
        egui_tick(&g_ctx, 16u);
        if (tick_fn) tick_fn(16u);
        if (redraw || g_ctx.has_dirty) {
            egui_render_frame(&g_ctx, g_tile_bufs);
            sim_present();
        }
        redraw = 0;
        sim_delay(16);
    }
    sim_shutdown();
    return 0;
}

#endif /* EGUI_WIDGET_DEMO_COMMON_H */
