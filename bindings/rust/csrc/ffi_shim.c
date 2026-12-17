/*
 * ffi_shim.c - ABI size/alignment and handshake helpers for Rust FFI.
 */
#include "egui/egui.h"
#include <stddef.h>

size_t egui_ffi_ctx_size(void)
{
    return sizeof(GuiCtx);
}

size_t egui_ffi_ctx_align(void)
{
    return _Alignof(GuiCtx);
}

uint32_t egui_ffi_caller_abi(void)
{
    return egui_caller_abi_fingerprint();
}

uint16_t egui_ffi_tile_h(void)
{
    return (uint16_t)EGUI_TILE_H;
}

bool egui_ffi_init_checked(GuiCtx *ctx, GuiHal hal, const GuiStylesheet *sheet)
{
    return egui_init_checked(ctx, hal, sheet, egui_caller_abi_fingerprint());
}
