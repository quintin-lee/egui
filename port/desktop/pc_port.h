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

/** Callback invoked when a file is dropped onto the SDL window. */
typedef void (*PcDropFileFn)(const char *path, void *user);
/** Callback invoked when the desktop theme toggle hotkey is triggered. */
typedef void (*PcThemeToggleFn)(void *user);

/** Configuration parameters for creating or initializing a desktop SDL2 port instance. */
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
/** Create a desktop port window (or headless framebuffer) from @p cfg. */
EGUI_PORT_API PcPort *pc_port_create(const PcPortConfig *cfg);
/** Destroy a port instance and release its SDL/OpenGL resources. */
EGUI_PORT_API void pc_port_destroy(PcPort *port);
/** Return a GuiHal descriptor bound to @p port's flush handler and dimensions. */
EGUI_PORT_API GuiHal pc_port_hal(PcPort *port);
/** Return the pair of double-buffered tile scratch buffers sized for @p port's width. */
EGUI_PORT_API GuiColor **pc_port_tile_bufs(PcPort *port);
/** Resize backing framebuffer, textures, and update @p ctx viewport to @p w x @p h. */
EGUI_PORT_API int pc_port_resize_surface(PcPort *port, GuiCtx *ctx, int w, int h);
/** Advance UI timers, wait up to @p wait_ms for SDL events, dispatch input, and sync IME/cursor. */
EGUI_PORT_API int pc_port_poll(PcPort *port, GuiCtx *ctx, int *redraw, int wait_ms);
/** Upload and present the software ARGB8888 surface to the SDL renderer (no-op in GPU mode). */
EGUI_PORT_API void pc_port_present(PcPort *port);
/** Write the current software surface framebuffer as a binary PPM image at @p path. */
EGUI_PORT_API void pc_port_dump_ppm(const PcPort *port, const char *path);
/** Coalesce and push a custom SDL user event to wake pc_port_poll from a worker thread. */
EGUI_PORT_API void pc_port_wake(PcPort *port);
/** Register a drag-and-drop file callback on @p port. */
EGUI_PORT_API void pc_port_set_drop_file_cb(PcPort *port, PcDropFileFn cb, void *user);
/** Register a theme-toggle hotkey callback on @p port. */
EGUI_PORT_API void pc_port_set_theme_toggle_cb(PcPort *port, PcThemeToggleFn cb, void *user);
/** Copy UTF-8 text into the system clipboard for non-headless ports. */
EGUI_PORT_API void pc_port_set_clipboard_text(const PcPort *port, const char *utf8);
/** Return the cached HiDPI scale factor in Q8.8 fixed point (minimum 256 = 1.0x). */
EGUI_PORT_API uint16_t pc_port_dpi_scale_q8(const PcPort *port);
/** Bind @p ctx/@p ft to @p port, install borderless hit-testing, and sync HiDPI + GPU backend. */
EGUI_PORT_API void pc_port_sync_dpi(PcPort *port, GuiCtx *ctx, EguiFtEngine *ft);
/** Show a native OS open-file dialog (zenity/kdialog/osascript/Win32) and write the chosen path. */
EGUI_PORT_API bool pc_port_open_file_dialog(const PcPort *port, const char *title, char *out_path,
                                            size_t cap);
/** Minimize the OS window for @p port. */
EGUI_PORT_API void pc_port_window_minimize(const PcPort *port);
/** Toggle maximized state of @p port's OS window. */
EGUI_PORT_API void pc_port_window_toggle_max(PcPort *port);
/** Mark @p port as the active target for legacy single-instance HAL flush callbacks. */
EGUI_PORT_API void pc_port_make_active(PcPort *port);
/** Render one frame of @p ctx using @p port's tile buffers or GPU backend and present it. */
EGUI_PORT_API void pc_port_render(PcPort *port, GuiCtx *ctx);
/** Return the SDL window ID for @p port, or 0 for headless/NULL ports. */
EGUI_PORT_API uint32_t pc_port_window_id(const PcPort *port);
/** Return true if @p port is NULL or its window has been closed. */
EGUI_PORT_API bool pc_port_is_closed(const PcPort *port);
/** Poll SDL events once and dispatch per window across an array of open ports/contexts. */
EGUI_PORT_API int pc_port_poll_multi(PcPort *const *ports, GuiCtx *const *ctxs, int *redraws,
                                     int count, int wait_ms);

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
