# eGUI v0.3.0 Public ABI Contract

This document defines the binary and source compatibility guarantees established in **eGUI 0.3.0**.

## 1. Semantic Versioning & CMake Targets

- `EGUI_VERSION_MAJOR` is `0` (`include/egui/egui_version.h`), with `EGUI_VERSION_STR` set to `"0.3.0"`.
- Shared libraries carry `VERSION 0.3.0` and `SOVERSION 0`.
- Existing `EGUI_API` C functions and struct layouts for the same compile profile remain ABI-compatible across patch updates; `EGUI_INIT_CHECKED()` enforces exact header/library compatibility.
- Canonical CMake targets:
  - `egui::core` (`EGUI_DESKTOP=0`, zero-malloc MCU core)
  - `egui::desktop` (`EGUI_DESKTOP=1`, rich PC desktop library)
  - `egui::port_desktop`, `egui::port_wasm`, `egui::port_fbdev`, `egui::port_sim`, `egui::css_dev`

## 2. Profile Separation & Caller Handshake

MCU (`EGUI_DESKTOP=0`) and Desktop (`EGUI_DESKTOP=1`) use distinct ABI footprints and must never mix headers and compiled binaries across profiles or differing `EGUI_USER_CONFIG` overrides.

Every caller can verify profile compatibility at initialization time:

```c
if (!EGUI_INIT_CHECKED(&ctx, hal, &sheet)) {
    /* Mismatch between compiled library and caller headers/defines */
}
```

`egui_caller_abi_fingerprint()` hashes `(EGUI_VERSION_HEX, EGUI_DESKTOP, EGUI_COLOR_DEPTH, EGUI_CLASS_BITS, TAG_COUNT, sizeof(GuiNode), sizeof(GuiCtx))` and compares it against `egui_abi_fingerprint()` compiled inside `libegui_core` / `libegui_desktop`.

## 3. MCU Structural Footprint Contract

Under the default MCU profile (`EGUI_DESKTOP=0`, 16-bit RGB565, 16 CSS classes):

| Struct / Resource | v0.3.0 Constraint |
| --- | --- |
| `CssProp` | Exact `4` bytes |
| `CssRule` | Exact `10` bytes |
| `CssComputed` | Exact `32` bytes |
| `GuiNode` | `<= 40` bytes |
| `GuiCtx` (full MCU) | `<= 16384` bytes (`16 KiB`) |
| `GuiCtx` (minimal MCU) | `<= 12288` bytes (`12 KiB`) |

And across all `src/` core files (`egui::core`):
- Zero dynamic heap allocation (`malloc`/`calloc`/`realloc`/`free`)
- Zero `<stdio.h>` dependency
- Zero floating-point arithmetic in layout/paint/animation

## 4. Symbol Visibility Rules

- Public symbols exported from `libegui_core` and `libegui_desktop` are annotated `EGUI_API` and strictly prefixed with `egui_`.
- Platform port symbols in `port/*` are annotated `EGUI_PORT_API` (`pc_*`, `egui_wasm_*`, `egui_fbdev_*`, `egui_css_hotreload_*`, `sim_*`).
- Internal cross-file helpers use the `egui__*` prefix and remain hidden (`C_VISIBILITY_PRESET hidden`) in shared builds.
- Automated enforcement runs via `python3 scripts/check_abi.py --check-headers --check-so <lib>`.
