/*
 * egui_ft.h - PC desktop FreeType2 + Fontconfig UTF-8 multi-size font backend.
 */
#ifndef EGUI_FT_H
#define EGUI_FT_H

#include "egui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EguiFtEngine EguiFtEngine;

/* Create a FreeType2 font engine. Pass NULL for primary_ttf or fallback_cjk_ttf
 * to auto-discover via Fontconfig and common system paths. */
EguiFtEngine *egui_ft_create(const char *primary_ttf, const char *fallback_cjk_ttf);
void egui_ft_destroy(EguiFtEngine *eng);
const GuiFontBackend *egui_ft_backend(EguiFtEngine *eng);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_FT_H */
