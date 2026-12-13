#ifndef EGUI_SIM_PORT_H
#define EGUI_SIM_PORT_H

#include "egui/egui.h"
#include <stdint.h>

int sim_init(int headless, int frames);
void sim_present(void);
void sim_shutdown(void);
void sim_dump(const char *path);
GuiHal sim_hal(void);
int sim_poll(GuiCtx *ctx, int *redraw);
void sim_delay(uint32_t ms);

void egui_demo_toggle_theme(void);

#endif /* EGUI_SIM_PORT_H */
