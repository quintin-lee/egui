#ifndef EGUI_SIM_PORT_H
#define EGUI_SIM_PORT_H

#include "egui/egui.h"
#include <stdint.h>

typedef void (*SimThemeToggleFn)(void *user);

EGUI_PORT_API int sim_init(int headless, int frames);
EGUI_PORT_API void sim_present(void);
EGUI_PORT_API void sim_shutdown(void);
EGUI_PORT_API void sim_dump(const char *path);
EGUI_PORT_API GuiHal sim_hal(void);
EGUI_PORT_API int sim_poll(GuiCtx *ctx, int *redraw);
EGUI_PORT_API void sim_delay(uint32_t ms);

EGUI_PORT_API void sim_set_theme_toggle_cb(SimThemeToggleFn cb, void *user);

#endif /* EGUI_SIM_PORT_H */
