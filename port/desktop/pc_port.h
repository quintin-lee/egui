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

typedef struct PcPort PcPort;

typedef void (*PcDropFileFn)(const char *path, void *user);
typedef void (*PcThemeToggleFn)(void *user);

typedef struct {
    const char *title;
    int width;
    int height;
    int min_width;
    int min_height;
    int headless;
    int borderless;
    int use_gpu;
    PcThemeToggleFn on_toggle_theme;
    void *theme_toggle_user;
} PcPortConfig;

/* Multi-instance / handle-based API. */
EGUI_PORT_API PcPort *pc_port_create(const PcPortConfig *cfg);
EGUI_PORT_API void pc_port_destroy(PcPort *port);
EGUI_PORT_API GuiHal pc_port_hal(PcPort *port);
EGUI_PORT_API GuiColor **pc_port_tile_bufs(PcPort *port);
EGUI_PORT_API int pc_port_resize_surface(PcPort *port, GuiCtx *ctx, int w, int h);
EGUI_PORT_API int pc_port_poll(PcPort *port, GuiCtx *ctx, int *redraw, int wait_ms);
EGUI_PORT_API void pc_port_present(PcPort *port);
EGUI_PORT_API void pc_port_dump_ppm(const PcPort *port, const char *path);
EGUI_PORT_API void pc_port_wake(PcPort *port);
EGUI_PORT_API void pc_port_set_drop_file_cb(PcPort *port, PcDropFileFn cb, void *user);
EGUI_PORT_API void pc_port_set_theme_toggle_cb(PcPort *port, PcThemeToggleFn cb, void *user);
EGUI_PORT_API void pc_port_set_clipboard_text(const PcPort *port, const char *utf8);
EGUI_PORT_API uint16_t pc_port_dpi_scale_q8(const PcPort *port);
EGUI_PORT_API void pc_port_sync_dpi(PcPort *port, GuiCtx *ctx, EguiFtEngine *ft);
EGUI_PORT_API bool pc_port_open_file_dialog(const PcPort *port, const char *title, char *out_path, size_t cap);
EGUI_PORT_API void pc_port_window_minimize(const PcPort *port);
EGUI_PORT_API void pc_port_window_toggle_max(PcPort *port);
EGUI_PORT_API void pc_port_make_active(PcPort *port);
EGUI_PORT_API void pc_port_render(PcPort *port, GuiCtx *ctx);
EGUI_PORT_API uint32_t pc_port_window_id(const PcPort *port);
EGUI_PORT_API bool pc_port_is_closed(const PcPort *port);
EGUI_PORT_API int pc_port_poll_multi(PcPort * const *ports, GuiCtx * const *ctxs,
                                     int *redraws, int count, int wait_ms);

/* Legacy single-instance wrappers operating on the default port. */
EGUI_PORT_API int pc_init(const PcPortConfig *cfg);
EGUI_PORT_API GuiHal pc_hal(void);
EGUI_PORT_API GuiColor **pc_tile_bufs(void);
EGUI_PORT_API int pc_resize_surface(GuiCtx *ctx, int w, int h);
EGUI_PORT_API int pc_poll(GuiCtx *ctx, int *redraw, int wait_ms);
EGUI_PORT_API void pc_present(void);
EGUI_PORT_API void pc_dump_ppm(const char *path);
EGUI_PORT_API void pc_shutdown(void);

EGUI_PORT_API void pc_wake(void);
EGUI_PORT_API void pc_set_drop_file_cb(PcDropFileFn cb, void *user);
EGUI_PORT_API void pc_set_theme_toggle_cb(PcThemeToggleFn cb, void *user);
EGUI_PORT_API void pc_set_clipboard_text(const char *utf8);
EGUI_PORT_API uint16_t pc_dpi_scale_q8(void);
EGUI_PORT_API void pc_sync_dpi(GuiCtx *ctx, EguiFtEngine *ft);
EGUI_PORT_API bool pc_open_file_dialog(const char *title, char *out_path, size_t cap);
EGUI_PORT_API void pc_window_minimize(void);
EGUI_PORT_API void pc_window_toggle_max(void);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_PC_PORT_H */
