/*
 * fbdev_port.h - Linux embedded framebuffer (/dev/fb0) + evdev input port for eGUI.
 */
#ifndef EGUI_FBDEV_PORT_H
#define EGUI_FBDEV_PORT_H

#include "egui/egui.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EguiFbdevPort EguiFbdevPort;

typedef struct {
    const char *fb_path;        /* NULL -> "/dev/fb0" */
    const char *evdev_path;     /* optional touch/mouse device path */
    const char *kbd_evdev_path; /* optional keyboard device path */
    int32_t abs_min_x;          /* 0/0 = auto probe EVIOCGABS or pass-through */
    int32_t abs_max_x;
    int32_t abs_min_y;
    int32_t abs_max_y;
} EguiFbdevConfig;

EGUI_PORT_API EguiFbdevPort *egui_fbdev_open(const EguiFbdevConfig *cfg);
EGUI_PORT_API EguiFbdevPort *egui_fbdev_create_memory_mock(int16_t w, int16_t h, uint32_t bpp,
                                                           uint8_t *backing, uint32_t line_len);
EGUI_PORT_API void egui_fbdev_close(EguiFbdevPort *port);

EGUI_PORT_API GuiHal egui_fbdev_hal(EguiFbdevPort *port);
EGUI_PORT_API GuiColor **egui_fbdev_tile_bufs(EguiFbdevPort *port);
EGUI_PORT_API int16_t egui_fbdev_width(const EguiFbdevPort *port);
EGUI_PORT_API int16_t egui_fbdev_height(const EguiFbdevPort *port);
EGUI_PORT_API void egui_fbdev_set_abs_range(EguiFbdevPort *port, int32_t min_x, int32_t max_x,
                                            int32_t min_y, int32_t max_y);

EGUI_PORT_API void egui_fbdev_render(EguiFbdevPort *port, GuiCtx *ctx);
EGUI_PORT_API int egui_fbdev_poll(EguiFbdevPort *port, GuiCtx *ctx, int *redraw);

/* Pure testable helpers shared with mock & hardware pipelines. */
EGUI_PORT_API void egui_fbdev_blit_tile(uint8_t *fb_mem, uint32_t line_len, uint32_t bpp,
                                        int16_t fb_w, int16_t fb_h,
                                        const GuiRect *area, const GuiColor *pixels);
EGUI_PORT_API GuiKey egui_evdev_keycode_to_egui(uint16_t linux_code, uint8_t mods, bool *out_valid);
EGUI_PORT_API void egui_evdev_feed_raw(EguiFbdevPort *port, GuiCtx *ctx,
                                       uint16_t type, uint16_t code, int32_t value, int *redraw);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_FBDEV_PORT_H */
