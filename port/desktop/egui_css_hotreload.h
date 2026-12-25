/*
 * egui_css_hotreload.h - Desktop development-only runtime CSS parser and
 *                        file-mtime hot-reload helper (no MCU dependency).
 */
#ifndef EGUI_CSS_HOTRELOAD_H
#define EGUI_CSS_HOTRELOAD_H

#include "egui/egui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EguiCssHotReload EguiCssHotReload;

/* Create a hot-reload state watching `css_path`. `seed_classes` pre-assigns
 * class bit indices 0..seed_class_count-1 to match AOT CLS_* definitions.
 * NOTE: Hot-reload calls (poll/reload/load_string/destroy) MUST run on the
 * same UI thread that renders `GuiCtx`. */
EGUI_PORT_API EguiCssHotReload *egui_css_hotreload_create(const char *css_path,
                                                           const char *const *seed_classes,
                                                           uint32_t seed_class_count);

EGUI_PORT_API void egui_css_hotreload_destroy(EguiCssHotReload *hr);

/* Parse CSS from `css_text`. On failure preserves the last valid stylesheet
 * (atomic rollback), writes a diagnostic into `err_buf` (if non-NULL), and
 * returns false. */
EGUI_PORT_API bool egui_css_hotreload_load_string(EguiCssHotReload *hr,
                                                   const char *css_text,
                                                   char *err_buf,
                                                   size_t err_cap);

/* Read `css_path` immediately, parse it, and apply via `egui_set_theme` if valid. */
EGUI_PORT_API bool egui_css_hotreload_reload(EguiCssHotReload *hr, GuiCtx *ctx);

/* Stat `css_path`; reloads and calls `egui_set_theme(ctx, ...)` only when file
 * mtime or size changed (or on first successful load). Returns true if applied. */
EGUI_PORT_API bool egui_css_hotreload_poll(EguiCssHotReload *hr, GuiCtx *ctx);

/** Return the currently active stylesheet pointer, or NULL before the first valid load. */
EGUI_PORT_API const GuiStylesheet *egui_css_hotreload_sheet(const EguiCssHotReload *hr);
/** Return the diagnostic string from the most recent failed parse/stat operation. */
EGUI_PORT_API const char *egui_css_hotreload_last_error(const EguiCssHotReload *hr);
/** Look up the active bitmask for class @p class_name, or 0 if not interned. */
EGUI_PORT_API uint32_t egui_css_hotreload_class_mask(const EguiCssHotReload *hr,
                                                     const char *class_name);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_CSS_HOTRELOAD_H */
