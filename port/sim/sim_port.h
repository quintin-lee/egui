/**
 * sim_port.h - Fixed 320x240 RGB565 PC simulator SDL2 port API.
 */
#ifndef EGUI_SIM_PORT_H
#define EGUI_SIM_PORT_H

#include "egui/egui.h"
#include <stdint.h>

/** Optional callback invoked when the simulator theme toggle shortcut (T) is pressed. */
typedef void (*SimThemeToggleFn)(void *user);

/** Initialize SDL simulator (or offscreen surface when @p headless is non-zero). */
EGUI_PORT_API int sim_init(int headless, int frames);
/** Upload the composited 320x240 RGBX8888 surface to SDL and present the frame. */
EGUI_PORT_API void sim_present(void);
/** Release SDL textures, surfaces, renderer, window, and quit SDL if windowed. */
EGUI_PORT_API void sim_shutdown(void);
/** Dump the simulator surface pixels to a binary P6 PPM file for headless regression tests. */
EGUI_PORT_API void sim_dump(const char *path);
/** Return the 320x240 GuiHal descriptor bound to the simulator tile flush callback. */
EGUI_PORT_API GuiHal sim_hal(void);
/** Poll SDL events non-blockingly and translate pointer/key events to @p ctx. */
EGUI_PORT_API int sim_poll(GuiCtx *ctx, int *redraw);
/** Delay the simulator loop by @p ms milliseconds via SDL_Delay. */
EGUI_PORT_API void sim_delay(uint32_t ms);

/** Register a user callback triggered by the theme toggle hotkey. */
EGUI_PORT_API void sim_set_theme_toggle_cb(SimThemeToggleFn cb, void *user);

#endif /* EGUI_SIM_PORT_H */
