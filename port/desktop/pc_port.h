/*
 * pc_port.h - native PC desktop SDL2 port interface (variable resolution, HiDPI,
 *             system cursors, mouse wheel, clipboard, and UTF-8 IME input).
 */
#ifndef EGUI_PC_PORT_H
#define EGUI_PC_PORT_H

#include "egui/egui.h"
#include "egui/ft.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *title;
    int width;
    int height;
    int min_width;
    int min_height;
    int headless;
    int borderless;
    int use_gpu;
} PcPortConfig;

int pc_init(const PcPortConfig *cfg);
GuiHal pc_hal(void);
GuiColor **pc_tile_bufs(void);
int pc_resize_surface(GuiCtx *ctx, int w, int h);
int pc_poll(GuiCtx *ctx, int *redraw, int wait_ms);
void pc_present(void);
void pc_dump_ppm(const char *path);
void pc_shutdown(void);

typedef void (*PcDropFileFn)(const char *path, void *user);
void pc_wake(void);
void pc_set_drop_file_cb(PcDropFileFn cb, void *user);
void pc_set_clipboard_text(const char *utf8);
uint16_t pc_dpi_scale_q8(void);
void pc_sync_dpi(GuiCtx *ctx, EguiFtEngine *ft);
bool pc_open_file_dialog(const char *title, char *out_path, size_t cap);
void pc_window_minimize(void);
void pc_window_toggle_max(void);

/* application hook toggled on F2 / Ctrl+D */
void egui_pc_toggle_theme(void);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_PC_PORT_H */
