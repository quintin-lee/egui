#include "egui/egui.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RT_FUZZ_MAX_SPANS 16u
#define RT_FUZZ_MAX_SRC   2048u

static void noop_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!data) return 0;
    size_t n = size > RT_FUZZ_MAX_SRC ? RT_FUZZ_MAX_SRC : size;
    /* Partition input into multiple rich spans using exact-sized heap allocations for ASan. */
    static GuiRichSpan spans[RT_FUZZ_MAX_SPANS];
    char *span_strs[RT_FUZZ_MAX_SPANS];
    memset(span_strs, 0, sizeof(span_strs));
    uint16_t scount = 0u;
    size_t pos = 0u;
    while (pos < n && scount < RT_FUZZ_MAX_SPANS) {
        uint8_t tag = (uint8_t)data[pos];
        size_t chunk = 1u + (size_t)(tag & 0x7Fu);
        if (pos + chunk > n) chunk = n - pos;
        if (chunk > 255u) chunk = 255u;
        span_strs[scount] = (char *)malloc(chunk + 1u);
        if (!span_strs[scount]) break;
        memcpy(span_strs[scount], data + pos, chunk);
        span_strs[scount][chunk] = '\0';
        spans[scount].text = span_strs[scount];
        spans[scount].color = (GuiColor)(0x1234u + (uint32_t)scount * 0x1111u);
        spans[scount].flags = (uint8_t)(tag & (EGUI_RICH_BOLD | EGUI_RICH_UNDERLINE |
                                               EGUI_RICH_LINK | EGUI_RICH_HAS_COLOR |
                                               EGUI_RICH_NEWLINE | EGUI_RICH_CODE |
                                               EGUI_RICH_STRIKE));
        spans[scount].link_id = (spans[scount].flags & EGUI_RICH_LINK)
                                    ? (uint16_t)(scount + 1u) : 0u;
        scount++;
        pos += chunk;
    }

    static GuiCtx ctx;
    static GuiColor tile0[320 * EGUI_TILE_H];
    static GuiColor tile1[320 * EGUI_TILE_H];
    GuiColor *ptrs[2] = { tile0, tile1 };
    GuiHal hal = { 320, 240, noop_flush, NULL };
    egui_init(&ctx, hal, NULL);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, 0u);
    egui_set_size(&ctx, rt, 220, 120);
    (void)egui_richtext_set_spans(&ctx, rt, spans, scount);
    egui_layout(&ctx);
    egui_render_frame(&ctx, ptrs);
    if (n > 2u) {
        (void)egui_richtext_hit_link(&ctx, rt, (int16_t)(data[0] % 220u), (int16_t)(data[1] % 120u));
    }
    for (uint16_t i = 0u; i < scount; i++) free(span_strs[i]);
    return 0;
}

#ifdef EGUI_FUZZ_SMOKE
#include <stdio.h>

int main(void)
{
    static const char *const k_corpus[] = {
        "",
        "Plain text with \xE4\xB8\xAD\xE6\x96\x87 UTF-8 and\nnewlines.",
        "Supercalifragilisticexpialidocious_unbroken_token_without_spaces_1234567890",
        "\x01\x04\x40\x80\xFF\xFE\xC0\xAF\xED\xA0\x80",
        "\x10\x11\x12\x13\x14\x15\x16\x17\x18\x19",
    };
    size_t n_cases = sizeof(k_corpus) / sizeof(k_corpus[0]);
    for (size_t i = 0u; i < n_cases; i++) {
        (void)LLVMFuzzerTestOneInput((const uint8_t *)k_corpus[i], strlen(k_corpus[i]));
    }
    static uint8_t binary_edge[300];
    for (size_t i = 0u; i < sizeof(binary_edge); i++) {
        binary_edge[i] = (uint8_t)((i * 73u + 0x19u) & 0xFFu);
    }
    (void)LLVMFuzzerTestOneInput(binary_edge, sizeof(binary_edge));
    printf("fuzz_richtext smoke passed (%zu cases)\n", n_cases + 1u);
    return 0;
}
#endif
