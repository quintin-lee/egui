/*
 * bench_egui.c - Cross-platform eGUI micro-benchmark for MCU and Desktop profiles.
 * Measures CSS style resolution, flex layout, full frame render, partial dirty-rect
 * render, and CSS transition tick without touching heap allocators inside eGUI.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 199309L
#endif

#include "egui/egui.h"
#if EGUI_DESKTOP
#include "pc_style_light.h"
#else
#include "ui_style.h"
#endif

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

#if EGUI_DESKTOP
#define BENCH_W       960
#define BENCH_H       640
#define BENCH_PROFILE "desktop"
#define BENCH_SHEET   (&g_pc_light_sheet)
#else
#define BENCH_W       320
#define BENCH_H       240
#define BENCH_PROFILE "mcu"
#define BENCH_SHEET   (&g_ui_sheet)
#endif

static GuiColor g_tile0[BENCH_W * EGUI_TILE_H];
static GuiColor g_tile1[BENCH_W * EGUI_TILE_H];
static GuiColor *g_tile_ptrs[2] = { g_tile0, g_tile1 };
static volatile uint32_t g_bench_sink = 0u;

/** Summary timings recorded for a single micro-benchmark phase. */
typedef struct {
    const char *name;
    uint32_t iters;
    double total_us;
    double us_per_op;
    double ops_per_sec;
} BenchResult;

/** Null HAL tile flush callback so benchmarks measure rasterization without display I/O. */
static void noop_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}

/** Build the benchmark HAL targeting BENCH_W x BENCH_H with noop_flush. */
static GuiHal bench_hal(void)
{
    GuiHal h;
    memset(&h, 0, sizeof(h));
    h.screen_w = BENCH_W;
    h.screen_h = BENCH_H;
    h.flush_cb = noop_flush;
    return h;
}

/** Return a monotonic microsecond timestamp for benchmark phase timing. */
static uint64_t now_us(void)
{
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    uint64_t q = (uint64_t)cnt.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (f > 0u) ? (q / f) * 1000000ull + ((q % f) * 1000000ull) / f : 0u;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000L);
#endif
}

/** Node handles retained by the synthetic dashboard benchmark tree. */
typedef struct {
    GuiIdx nodes[64];
    uint16_t count;
    GuiIdx btns[10];
    uint16_t btn_count;
    GuiIdx dirty_btn;
} BenchTree;

/** Add a widget node with optional text and record its handle inside @p t. */
static GuiIdx push_node(BenchTree *t, GuiCtx *ctx, GuiIdx parent,
                        uint8_t tag, GuiClassMask cls, const char *txt)
{
    GuiIdx id = egui_add_node(ctx, parent, tag, cls);
    if (id != EGUI_NULL_IDX) {
        if (txt) egui_set_text(ctx, id, txt);
        if (t->count < 64u) t->nodes[t->count++] = id;
    }
    return id;
}

/** Populate a representative multi-card dashboard widget tree for benchmarking. */
static void build_dashboard(GuiCtx *ctx, BenchTree *t)
{
    memset(t, 0, sizeof(*t));
    t->dirty_btn = EGUI_NULL_IDX;

    GuiIdx root = push_node(t, ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN, NULL);
    GuiIdx toolbar = push_node(t, ctx, root, TAG_BOX, CLS_ROW, NULL);
    (void)push_node(t, ctx, toolbar, TAG_LABEL, 0u, "eGUI Bench");
    for (int i = 0; i < 4; i++) {
        GuiIdx b = push_node(t, ctx, toolbar, TAG_BTN, CLS_CHIP, "Tab");
        egui_set_size(ctx, b, 44, 24);
        if (t->btn_count < 10u) t->btns[t->btn_count++] = b;
    }

    GuiIdx cols = push_node(t, ctx, root, TAG_BOX, CLS_ROW, NULL);
    for (int c = 0; c < 3; c++) {
        GuiIdx col = push_node(t, ctx, cols, TAG_BOX, 0u, NULL);
        for (int k = 0; k < 2; k++) {
            GuiIdx card = push_node(t, ctx, col, TAG_BOX, CLS_CARD, NULL);
            (void)push_node(t, ctx, card, TAG_LABEL, 0u, "Metric");
            (void)push_node(t, ctx, card, TAG_LABEL, 0u, "42.0");
            GuiIdx act = push_node(t, ctx, card, TAG_BTN, CLS_PRIMARY, "Apply");
            egui_set_size(ctx, act, 40, 24);
            if (t->btn_count < 10u) t->btns[t->btn_count++] = act;
            if (t->dirty_btn == EGUI_NULL_IDX) t->dirty_btn = act;
            GuiIdx chk = push_node(t, ctx, card, TAG_CHECKBOX, 0u, "Auto");
            egui_set_state(ctx, chk, (uint8_t)ST_CHECKED, true);
            GuiIdx sl = push_node(t, ctx, card, TAG_SLIDER, 0u, NULL);
            (void)egui_set_range(ctx, sl, 0, 100, 50, 5);
        }
    }

    (void)push_node(t, ctx, root, TAG_LABEL, 0u, "Status: OK");
    (void)push_node(t, ctx, root, TAG_LABEL, 0u, "Zero-malloc");
}

/** Compute throughput metrics from an iteration count and elapsed microseconds. */
static BenchResult make_result(const char *name, uint32_t iters, uint64_t elapsed_us)
{
    BenchResult r;
    r.name = name;
    r.iters = iters;
    r.total_us = (double)(elapsed_us > 0ull ? elapsed_us : 1ull);
    r.us_per_op = r.total_us / (double)iters;
    r.ops_per_sec = ((double)iters * 1000000.0) / r.total_us;
    return r;
}

/** Benchmark entrypoint supporting `--json`, `--smoke`, and `--iters N` CLI flags. */
int main(int argc, char **argv)
{
    uint32_t iters = 300u;
    bool json_mode = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        } else if (strcmp(argv[i], "--smoke") == 0) {
            iters = 20u;
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            long v = strtol(argv[++i], NULL, 10);
            if (v > 0 && v <= 1000000) iters = (uint32_t)v;
        }
    }

    GuiCtx ctx;
    if (!EGUI_INIT_CHECKED(&ctx, bench_hal(), BENCH_SHEET)) {
        fprintf(stderr, "bench_egui: ABI fingerprint check failed\n");
        return 1;
    }

    BenchTree tree;
    build_dashboard(&ctx, &tree);
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    BenchResult results[5];

    /* 1. Style resolution across all nodes */
    uint64_t t0 = now_us();
    uint32_t acc = 0u;
    for (uint32_t it = 0u; it < iters; it++) {
        for (uint16_t ni = 0u; ni < tree.count; ni++) {
            CssComputed st;
            egui_resolve_style(&ctx, &ctx.nodes[tree.nodes[ni]], &st);
            acc ^= (uint32_t)st.bg_color ^ (uint32_t)(uint16_t)st.w;
        }
    }
    g_bench_sink = acc;
    results[0] = make_result("style_resolve", iters, now_us() - t0);

    /* 2. Flex layout pass */
    t0 = now_us();
    for (uint32_t it = 0u; it < iters; it++) {
        egui_request_relayout(&ctx);
        egui_layout(&ctx);
    }
    results[1] = make_result("flex_layout", iters, now_us() - t0);

    /* 3. Full-screen tile rasterization */
    t0 = now_us();
    GuiRect full_r = { 0, 0, (int16_t)(BENCH_W - 1), (int16_t)(BENCH_H - 1) };
    for (uint32_t it = 0u; it < iters; it++) {
        egui_invalidate(&ctx, full_r);
        egui_render_frame(&ctx, g_tile_ptrs);
    }
    results[2] = make_result("render_full", iters, now_us() - t0);

    /* 4. Single-button partial dirty-rect render */
    t0 = now_us();
    for (uint32_t it = 0u; it < iters; it++) {
        egui_invalidate_node(&ctx, tree.dirty_btn);
        egui_render_frame(&ctx, g_tile_ptrs);
    }
    results[3] = make_result("render_dirty_partial", iters, now_us() - t0);

    /* 5. Hover transition / animation tick */
    t0 = now_us();
    for (uint32_t it = 0u; it < iters; it++) {
        bool hov = (it & 1u) != 0u;
        for (uint16_t bi = 0u; bi < tree.btn_count; bi++) {
            egui_set_state(&ctx, tree.btns[bi], (uint8_t)ST_HOVERED, hov);
        }
        (void)egui_tick(&ctx, 16u);
    }
    results[4] = make_result("transition_tick", iters, now_us() - t0);

    if (json_mode) {
        printf("{\n");
        printf("  \"profile\": \"%s\",\n", BENCH_PROFILE);
        printf("  \"screen_w\": %d,\n", BENCH_W);
        printf("  \"screen_h\": %d,\n", BENCH_H);
        printf("  \"node_count\": %u,\n", (unsigned)tree.count);
        printf("  \"sizeof_gui_ctx\": %zu,\n", sizeof(GuiCtx));
        printf("  \"sizeof_gui_node\": %zu,\n", sizeof(GuiNode));
        printf("  \"sizeof_css_computed\": %zu,\n", sizeof(CssComputed));
        printf("  \"benchmarks\": [\n");
        for (size_t i = 0u; i < 5u; i++) {
            printf("    {\"name\": \"%s\", \"iters\": %" PRIu32 ", \"total_us\": %.2f, "
                   "\"us_per_op\": %.3f, \"ops_per_sec\": %.1f}%s\n",
                   results[i].name, results[i].iters, results[i].total_us,
                   results[i].us_per_op, results[i].ops_per_sec,
                   (i + 1u < 5u) ? "," : "");
        }
        printf("  ]\n");
        printf("}\n");
    } else {
        printf("eGUI bench (%s %dx%d, nodes=%u, GuiCtx=%zuB, GuiNode=%zuB, CssComputed=%zuB):\n",
               BENCH_PROFILE, BENCH_W, BENCH_H, (unsigned)tree.count,
               sizeof(GuiCtx), sizeof(GuiNode), sizeof(CssComputed));
        for (size_t i = 0u; i < 5u; i++) {
            printf("  %-22s %10.2f us/op  (%10.1f ops/s, %" PRIu32 " iters)\n",
                   results[i].name, results[i].us_per_op,
                   results[i].ops_per_sec, results[i].iters);
        }
    }

    egui_clear(&ctx);
    return 0;
}
