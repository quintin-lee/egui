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

/** Device paths and optional touchscreen calibration bounds for Linux fbdev + evdev. */
typedef struct {
    const char *fb_path;        /* NULL -> "/dev/fb0" */
    const char *evdev_path;     /* optional touch/mouse device path */
    const char *kbd_evdev_path; /* optional keyboard device path */
    int32_t abs_min_x;          /* 0/0 = auto probe EVIOCGABS or pass-through */
    int32_t abs_max_x;
    int32_t abs_min_y;
    int32_t abs_max_y;
} EguiFbdevConfig;

/** Open and mmap `/dev/fb0` (plus optional pointer/keyboard evdev devices). */
EGUI_PORT_API EguiFbdevPort *egui_fbdev_open(const EguiFbdevConfig *cfg);
/** Wrap a caller-owned RAM buffer as a mock fbdev surface for unit/integration testing. */
EGUI_PORT_API EguiFbdevPort *egui_fbdev_create_memory_mock(int16_t w, int16_t h, uint32_t bpp,
                                                           uint8_t *backing, uint32_t line_len);
/** Unmap framebuffer memory, close file descriptors, and free tile buffers and port struct. */
EGUI_PORT_API void egui_fbdev_close(EguiFbdevPort *port);

/** Build a GuiHal pointing to @p port's resolution and fbdev_flush_cb. */
EGUI_PORT_API GuiHal egui_fbdev_hal(EguiFbdevPort *port);
/** Return the double-buffered tile scratch buffer pointers owned by @p port. */
EGUI_PORT_API GuiColor **egui_fbdev_tile_bufs(EguiFbdevPort *port);
/** Return framebuffer width in pixels, or 0 if @p port is NULL. */
EGUI_PORT_API int16_t egui_fbdev_width(const EguiFbdevPort *port);
/** Return framebuffer height in pixels, or 0 if @p port is NULL. */
EGUI_PORT_API int16_t egui_fbdev_height(const EguiFbdevPort *port);
/** Override raw evdev touchscreen calibration bounds [min_x..max_x] x [min_y..max_y]. */
EGUI_PORT_API void egui_fbdev_set_abs_range(EguiFbdevPort *port, int32_t min_x, int32_t max_x,
                                            int32_t min_y, int32_t max_y);

/** Render dirty/relayout regions of @p ctx directly into the mapped fbdev buffer. */
EGUI_PORT_API void egui_fbdev_render(EguiFbdevPort *port, GuiCtx *ctx);
/** Drain non-blocking pointer and keyboard evdev queues and forward events to @p ctx. */
EGUI_PORT_API int egui_fbdev_poll(EguiFbdevPort *port, GuiCtx *ctx, int *redraw);

/* Pure testable helpers shared with mock & hardware pipelines. */
/** Blit an eGUI tile rectangle into a 16-bpp RGB565 or 32-bpp XRGB8888 linear framebuffer. */
EGUI_PORT_API void egui_fbdev_blit_tile(uint8_t *fb_mem, uint32_t line_len, uint32_t bpp,
                                        int16_t fb_w, int16_t fb_h, const GuiRect *area,
                                        const GuiColor *pixels);
/** Map a Linux KEY_* code and active modifier mask to GuiKey; sets *out_valid. */
EGUI_PORT_API GuiKey egui_evdev_keycode_to_egui(uint16_t linux_code, uint8_t mods, bool *out_valid);
/** Feed a single raw input_event tuple (type, code, value) into @p port and @p ctx. */
EGUI_PORT_API void egui_evdev_feed_raw(EguiFbdevPort *port, GuiCtx *ctx, uint16_t type,
                                       uint16_t code, int32_t value, int *redraw);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_FBDEV_PORT_H */
