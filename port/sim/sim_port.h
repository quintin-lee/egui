#ifndef EGUI_SIM_PORT_H
#define EGUI_SIM_PORT_H

#include "egui/egui.h"
#include <stdint.h>

typedef void (*SimThemeToggleFn)(void *user);

int sim_init(int headless, int frames);
void sim_present(void);
void sim_shutdown(void);
void sim_dump(const char *path);
GuiHal sim_hal(void);
int sim_poll(GuiCtx *ctx, int *redraw);
void sim_delay(uint32_t ms);

void sim_set_theme_toggle_cb(SimThemeToggleFn cb, void *user);

#endif /* EGUI_SIM_PORT_H */
