/*
 * ffi_shim.c - ABI size/alignment and handshake helpers for Rust FFI.
 */
#include "egui/egui.h"
#include <stddef.h>

/** Return `sizeof(GuiCtx)` compiled into the C library for Rust stack allocation checks. */
size_t egui_ffi_ctx_size(void)
{
    return sizeof(GuiCtx);
}

/** Return `_Alignof(GuiCtx)` required by the compiled C library. */
size_t egui_ffi_ctx_align(void)
{
    return _Alignof(GuiCtx);
}

/** Return the C caller ABI fingerprint compiled into this FFI translation unit. */
uint32_t egui_ffi_caller_abi(void)
{
    return egui_caller_abi_fingerprint();
}

/** Return the compiled `EGUI_TILE_H` scanline count per render tile. */
uint16_t egui_ffi_tile_h(void)
{
    return (uint16_t)EGUI_TILE_H;
}

/** Return `sizeof(GuiRect)` for Rust ABI layout verification. */
size_t egui_ffi_rect_size(void)
{
    return sizeof(GuiRect);
}

/** Return `sizeof(GuiHal)` for Rust ABI layout verification. */
size_t egui_ffi_hal_size(void)
{
    return sizeof(GuiHal);
}

/** Return `sizeof(CssProp)` for Rust ABI layout verification. */
size_t egui_ffi_css_prop_size(void)
{
    return sizeof(CssProp);
}

/** Return `sizeof(CssRule)` for Rust ABI layout verification. */
size_t egui_ffi_css_rule_size(void)
{
    return sizeof(CssRule);
}

/** Return `sizeof(GuiStylesheet)` for Rust ABI layout verification. */
size_t egui_ffi_stylesheet_size(void)
{
    return sizeof(GuiStylesheet);
}

/** Initialize @p ctx with ABI fingerprint verification against the compiled C header. */
bool egui_ffi_init_checked(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet)
{
    return egui_init_checked(ctx, hal, sheet, egui_caller_abi_fingerprint());
}
