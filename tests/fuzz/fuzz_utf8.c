#include "core/egui_internal.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#define EGUI_FUZZ_TRAP() __builtin_trap()
#else
#define EGUI_FUZZ_TRAP() abort()
#endif

#define UTF8_FUZZ_CAP 1024u

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!data) return 0;
    size_t n = size > (UTF8_FUZZ_CAP - 1u) ? (UTF8_FUZZ_CAP - 1u) : size;
    static char buf[UTF8_FUZZ_CAP];
    if (n > 0u) memcpy(buf, data, n);
    buf[n] = '\0';

    uint16_t len = (uint16_t)n;
    uint16_t pos = 0u;
    uint32_t steps = 0u;
    while (pos < len) {
        uint32_t cp = 0u;
        uint16_t step_len = egui__utf8_decode_cp(buf, len, pos, &cp);
        uint16_t nxt = egui__utf8_next(buf, len, pos);
        if (step_len == 0u || nxt <= pos || nxt > len) EGUI_FUZZ_TRAP();
        pos = nxt;
        if (++steps > (uint32_t)len + 1u) EGUI_FUZZ_TRAP();
    }

    pos = len;
    steps = 0u;
    while (pos > 0u) {
        uint16_t prev = egui__utf8_prev(buf, pos);
        if (prev >= pos) EGUI_FUZZ_TRAP();
        pos = prev;
        if (++steps > (uint32_t)len + 1u) EGUI_FUZZ_TRAP();
    }

    static GuiCtx ctx;
    static GuiHal hal = { 240, 160, NULL, NULL };
    egui_init(&ctx, hal, NULL);
    int16_t mw = 0, mh = 0;
    egui_measure_text_wrapped(&ctx, buf, 12u, 120, &mw, &mh);
    return 0;
}

#ifdef EGUI_FUZZ_SMOKE
#include <stdio.h>

int main(void)
{
    static const uint8_t c0[] = "";
    static const uint8_t c1[] = "Hello, world!";
    static const uint8_t c2[] = "\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x9A\x80";
    static const uint8_t c3[] = { 0x80u, 0xBFu, 0xC0u, 0xC1u, 0xF5u, 0xFFu, 0xE2u, 0x82u };
    static const uint8_t c4[] = { 0xF0u, 0x9Fu, 0x98u }; /* truncated 4-byte sequence */
    static const uint8_t c5[] = { 0xEFu, 0xBBu, 0xBFu, 'A', 0xEDu, 0xA0u, 0x80u };
    static const uint8_t c6[] = { 0xC0u, 0xAFu, 0xE0u, 0x80u, 0xAFu, 0xF0u, 0x80u, 0x80u, 0xAFu }; /* overlong */
    static const uint8_t c7[] = { 0xEDu, 0xBFu, 0xBFu, 0xF4u, 0x90u, 0x80u, 0x80u }; /* surrogate & >U+10FFFF */
    static const uint8_t c8[] = { 'a', 0x00u, 'b', 0xC2u, 0x80u, 0xE2u, 0x82u, 0xACu };

    const uint8_t *cases[] = { c0, c1, c2, c3, c4, c5, c6, c7, c8 };
    const size_t lens[] = { 0u, sizeof(c1) - 1u, sizeof(c2) - 1u,
                            sizeof(c3), sizeof(c4), sizeof(c5),
                            sizeof(c6), sizeof(c7), sizeof(c8) };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        (void)LLVMFuzzerTestOneInput(cases[i], lens[i]);
    }
    static uint8_t pattern[256];
    for (size_t i = 0u; i < 256u; i++) pattern[i] = (uint8_t)i;
    (void)LLVMFuzzerTestOneInput(pattern, sizeof(pattern));
    printf("fuzz_utf8 smoke passed (%zu cases)\n", sizeof(cases) / sizeof(cases[0]) + 1u);
    return 0;
}
#endif
