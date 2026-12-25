/*
 * test_multi_window.c - Headless multi-window lifecycle, rendering isolation,
 * and event-loop smoke tests for egui_port_desktop.
 */
#include "pc_port.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static int g_checks = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static bool read_ppm_pixel(const char *path, int want_w, int want_h, int px_x, int px_y,
                           uint8_t out_rgb[3])
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char hdr[64];
    size_t n = fread(hdr, 1u, sizeof(hdr) - 1u, f);
    hdr[n] = '\0';
    int w = 0, h = 0, maxv = 0;
    if (sscanf(hdr, "P6 %d %d %d", &w, &h, &maxv) != 3 || w != want_w || h != want_h ||
        maxv != 255) {
        fclose(f);
        return false;
    }
    char *nl1 = strchr(hdr, '\n');
    char *nl2 = nl1 ? strchr(nl1 + 1, '\n') : NULL;
    char *nl3 = nl2 ? strchr(nl2 + 1, '\n') : NULL;
    if (!nl3) {
        fclose(f);
        return false;
    }
    long data_off = (long)((nl3 - hdr) + 1);
    long px_off = data_off + ((long)px_y * (long)w + (long)px_x) * 3L;
    if (fseek(f, px_off, SEEK_SET) != 0 || fread(out_rgb, 1u, 3u, f) != 3u) {
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

int main(void)
{
    static const CssProp props_a[] = {
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},
        {PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFF1020F0u}},
    };
    static const CssRule rules_a[] = {
        {0x0000u, TAG_BOX, 0u, 0u, 0u, 3u},
    };
    static const GuiStylesheet sheet_a = {rules_a, 1u, props_a};

    static const CssProp props_b[] = {
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},
        {PROP_BG_COLOR, UNIT_RAW, {.u32 = 0xFFE04020u}},
    };
    static const CssRule rules_b[] = {
        {0x0000u, TAG_BOX, 0u, 0u, 0u, 3u},
    };
    static const GuiStylesheet sheet_b = {rules_b, 1u, props_b};

    PcPortConfig ca = {
        .title = "Win A",
        .width = 320,
        .height = 200,
        .headless = 1,
    };
    PcPortConfig cb = {
        .title = "Win B",
        .width = 480,
        .height = 260,
        .headless = 1,
    };

    PcPort *pa = pc_port_create(&ca);
    PcPort *pb = pc_port_create(&cb);
    CHECK(pa != NULL && pb != NULL && pa != pb);
    CHECK(!pc_port_is_closed(pa) && !pc_port_is_closed(pb));
    CHECK(pc_port_window_id(pa) == 0u); /* headless */

    GuiCtx ctx_a, ctx_b;
    pc_port_make_active(pa);
    egui_init(&ctx_a, pc_port_hal(pa), &sheet_a);
    (void)egui_add_node(&ctx_a, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_layout(&ctx_a);

    pc_port_make_active(pb);
    egui_init(&ctx_b, pc_port_hal(pb), &sheet_b);
    (void)egui_add_node(&ctx_b, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_layout(&ctx_b);

    /* Render B first, then A; confirm independent dimensions & colors. */
    pc_port_render(pb, &ctx_b);
    pc_port_render(pa, &ctx_a);

    const char *ppm_a = "/tmp/egui_mw_test_a.ppm";
    const char *ppm_b = "/tmp/egui_mw_test_b.ppm";
    pc_port_dump_ppm(pa, ppm_a);
    pc_port_dump_ppm(pb, ppm_b);

    uint8_t rgb_a[3] = {0}, rgb_b[3] = {0};
    CHECK(read_ppm_pixel(ppm_a, 320, 200, 50, 50, rgb_a));
    CHECK(rgb_a[0] == 0x10u && rgb_a[1] == 0x20u && rgb_a[2] == 0xF0u);
    CHECK(read_ppm_pixel(ppm_b, 480, 260, 400, 220, rgb_b));
    CHECK(rgb_b[0] == 0xE0u && rgb_b[1] == 0x40u && rgb_b[2] == 0x20u);

    remove(ppm_a);
    remove(ppm_b);

    /* Poll both ports cleanly, wake only B, destroy A while B keeps working. */
    PcPort *ports[2] = {pa, pb};
    GuiCtx *ctxs[2] = {&ctx_a, &ctx_b};
    int redraws[2] = {0, 0};
    pc_port_wake(pb);
    int open_cnt = pc_port_poll_multi(ports, ctxs, redraws, 2, 0);
    CHECK(open_cnt == 2);
    CHECK(redraws[0] == 0 && redraws[1] == 1);

    pc_port_destroy(pa);
    egui_invalidate(&ctx_b, (GuiRect){0, 0, 479, 259});
    pc_port_render(pb, &ctx_b);
    pc_port_destroy(pb);

    if (g_fail) {
        printf("test_multi_window: FAILED %d/%d checks\n", g_fail, g_checks);
        return 1;
    }
    printf("test_multi_window: ALL %d CHECKS PASSED\n", g_checks);
    return 0;
}
