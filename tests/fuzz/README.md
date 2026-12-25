# Fuzzing Harnesses

Three libFuzzer harnesses test untrusted input handling across core UTF-8
decoding, streaming Markdown / DocView rendering, and RichText parsing:

- `fuzz_markdown.c`: exercises `egui_md_parse_blocks`, incremental prefix
  parsing, and `egui_docview` layout + rasterization.
- `fuzz_richtext.c`: exercises `egui_richtext` markup parsing, wrapping, and
  rendering on arbitrary input bytes.
- `fuzz_utf8.c`: exercises `egui__utf8_decode_cp`, `egui__utf8_next`,
  `egui__utf8_prev` (forward/backward bounds invariants), and wrapped text
  measurement on malformed byte streams.

## Building with libFuzzer (Clang)

Build `libegui_core.a` (or `libegui_desktop.a`) first, then link each harness:

```bash
CC=clang cmake -B build-fuzz -DEGUI_ENABLE_SANITIZERS=ON
cmake --build build-fuzz -j
clang -fsanitize=fuzzer,address,undefined -Iinclude -Isrc -DEGUI_DESKTOP=0 -DEGUI_COLOR_DEPTH=16 \
    tests/fuzz/fuzz_markdown.c build-fuzz/libegui_core.a -o fuzz_markdown
./fuzz_markdown -max_total_time=30
```

## Smoke Tests (CTest)

When configured with `-DEGUI_BUILD_TESTS=ON`, CMake builds standalone smoke
drivers (`egui_fuzz_markdown_smoke`, `egui_fuzz_richtext_smoke`, and
`egui_fuzz_utf8_smoke` with `-DEGUI_FUZZ_SMOKE`) and executes them via
`ctest`.
