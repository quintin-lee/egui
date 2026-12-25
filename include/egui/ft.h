/*
 * egui_ft.h - PC desktop FreeType2 + Fontconfig UTF-8 multi-size font backend.
 *
 * This is an optional desktop-only companion to egui.h. It provides a
 * dynamic font engine that renders arbitrary codepoints at arbitrary
 * sizes (no pre-built atlas required), using FreeType2 for shaping and
 * Fontconfig for CJK fallback discovery.
 *
 * Include this header when EGUI_DESKTOP=1 and a static font atlas is
 * insufficient (e.g. when displaying user-entered CJK text or variable
 * font sizes at runtime).
 *
 * Usage:
 *   1. EguiFtEngine *eng = egui_ft_create(NULL, NULL);
 *   2. egui_set_font_backend(ctx, egui_ft_backend(eng));
 *   3. ... run your GUI ...
 *   4. egui_ft_destroy(eng);
 */
#ifndef EGUI_FT_H
#define EGUI_FT_H

#include "egui/egui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handle to a FreeType2 font engine.
 *
 * Internally owns one FT_Library, one primary face (Latin/sans) and
 * one fallback face (CJK). Glyphs are rendered on demand and cached
 * in a small LRU; the returned GuiFontBackend's rasterize callback
 * renders straight into the caller's tile buffer, so no intermediate
 * atlas page is ever allocated on the heap.
 *
 * Threading & DPI contract: an EguiFtEngine is single-UI-thread only
 * (its glyph cache and FreeType faces are unsynchronized) and tracks a
 * single active DPI scale. Use one EguiFtEngine per thread and per
 * monitor DPI in multi-threaded or mixed-DPI multi-window setups. */
typedef struct EguiFtEngine EguiFtEngine;

/* Create a FreeType2 font engine.
 *
 * `primary_ttf` and `fallback_cjk_ttf` are file paths to TTF/OTF files.
 * Pass NULL for either to auto-discover a suitable font via Fontconfig
 * and common system directories (e.g. /usr/share/fonts). Both may be
 * NULL for a fully auto-configured engine.
 *
 * Returns NULL on failure (out of memory or no usable font found). */
EGUI_API EguiFtEngine *egui_ft_create(const char *primary_ttf, const char *fallback_cjk_ttf);

/* Create a FreeType2 font engine with an explicit optional monospace font path.
 *
 * Pass NULL for any parameter to auto-discover a suitable face via Fontconfig
 * and common system directories. `mono_ttf` backs spans and widgets rendered
 * with EGUI_FONT_MONO. */
EGUI_API EguiFtEngine *egui_ft_create_ex(const char *primary_ttf, const char *fallback_cjk_ttf,
                                         const char *mono_ttf);

/* Return true when a dedicated monospace face is loaded in the engine. */
EGUI_API bool egui_ft_has_mono(const EguiFtEngine *eng);

/* Return true when a dedicated bold face is loaded in the engine. */
EGUI_API bool egui_ft_has_bold(const EguiFtEngine *eng);

/* Destroy the engine and free all associated FreeType resources.
 * Safe to call on NULL. The engine must not be in use by any running
 * GuiCtx when this is called. */
EGUI_API void egui_ft_destroy(EguiFtEngine *eng);

/* Return the GuiFontBackend vtable for this engine.
 *
 * The returned pointer is owned by the engine; it remains valid for
 * the engine's entire lifetime. Pass it to egui_set_font_backend(). */
EGUI_API const GuiFontBackend *egui_ft_backend(EguiFtEngine *eng);

/* Set HiDPI scale factor in Q8 fixed-point (256 = 1.0x, 512 = 2.0x). */
EGUI_API void egui_ft_set_dpi_scale(EguiFtEngine *eng, uint16_t scale_q8);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_FT_H */
