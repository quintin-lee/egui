#include "egui/egui.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_MAX_BLOCKS 64u
#define FUZZ_MAX_SRC 4096u

static void noop_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!data) return 0;
    size_t n = size > FUZZ_MAX_SRC ? FUZZ_MAX_SRC : size;
    /* Exact-sized heap buffer (no trailing NUL) so ASan catches any 1-byte slice over-read. */
    char *buf = (char *)malloc(n > 0u ? n : 1u);
    if (!buf) return 0;
    if (n > 0u)
        memcpy(buf, data, n);
    else
        buf[0] = '\0';

    static GuiDocBlock blocks[FUZZ_MAX_BLOCKS];
    uint32_t count = egui_md_parse_blocks(buf, (uint32_t)n, blocks, FUZZ_MAX_BLOCKS);

    /* Simulate incremental streaming on smaller inputs using a separate block array */
    if (n > 0u && n <= 256u) {
        static GuiDocBlock stream_blocks[FUZZ_MAX_BLOCKS];
        size_t step = n / 4u + 1u;
        for (size_t k = 1u; k <= n; k += step) {
            (void)egui_md_parse_blocks(buf, (uint32_t)k, stream_blocks, FUZZ_MAX_BLOCKS);
        }
    }

    /* Exercise docview layout & render pipeline over the parsed blocks */
    static GuiCtx ctx;
    static GuiColor tile0[320 * EGUI_TILE_H];
    static GuiColor tile1[320 * EGUI_TILE_H];
    GuiColor *ptrs[2] = {tile0, tile1};
    GuiHal hal = {320, 240, noop_flush, NULL};
    egui_init(&ctx, hal, NULL);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0u);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 300, 200);
    (void)egui_docview_set_blocks(&ctx, dv, blocks, count);
    egui_layout(&ctx);
    egui_render_frame(&ctx, ptrs);
    free(buf);
    return 0;
}

#ifdef EGUI_FUZZ_SMOKE
#include <stdio.h>

int main(void)
{
    static const char *const k_corpus[] = {
        "",
        "# Heading\n\nParagraph with **bold**, *italic*, `code`, and [link](https://example.com).",
        "```c\nint main(void) { return 0; }\n```\n",
        "```diff\n--- a/x.c\n+++ b/x.c\n@@ -1 +1 @@\n-old\n+new\n```",
        "| Col A | Col B |\n| :--- | ---: |\n| 1 | 2 |\n| x | y\n",
        "> Quoted text\n> > Nested quote\n\n- item 1\n  - nested\n1. ordered\n",
        "``````\nunterminated fence with `backticks` and **unclosed emphasis [link](incomplete",
        "\xFF\xFE\x80\xC0\xE0\xF0\xF4\x90\x00#### ### ## # \r\n\r\n---\n***\n___\n",
        "> > > > > Deeply nested quote\n- - - - nested list\n1. a\n2. b\n",
        "|||||||\n| :--- | :---: | ---: | :--- | :--- |\n| a | b |\n| c | d | e | f | g | h |\n",
        "\r\n\r\n\r\n```\n```\n~~~\n~~~\n",
        ("unbroken_word_"
         "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
         "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"),
        ("```diff\n--- a/very/long/path/name.c\n+++ b/very/long/path/name.c\n"
         "@@ -10,5 +10,5 @@\n-old line\n+new line\n context\n```"),
    };
    size_t n_cases = sizeof(k_corpus) / sizeof(k_corpus[0]);
    for (size_t i = 0u; i < n_cases; i++) {
        (void)LLVMFuzzerTestOneInput((const uint8_t *)k_corpus[i], strlen(k_corpus[i]));
    }
    static uint8_t binary_edge[64];
    for (size_t i = 0u; i < sizeof(binary_edge); i++) {
        binary_edge[i] = (uint8_t)((i * 37u + 0xA5u) & 0xFFu);
    }
    (void)LLVMFuzzerTestOneInput(binary_edge, sizeof(binary_edge));
    printf("fuzz_markdown smoke passed (%zu cases)\n", n_cases + 1u);
    return 0;
}
#endif
