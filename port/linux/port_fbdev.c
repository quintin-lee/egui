/*
 * port_fbdev.c - Linux /dev/fb0 + /dev/input/event* backend for eGUI (zero SDL2).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fbdev_port.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

struct EguiFbdevPort {
    int fb_fd;
    int ev_fd;
    int kbd_fd;
    void *fb_map_base;
    uint8_t *fb_mem;
    size_t fb_map_size;
    uint32_t line_len;
    uint32_t bpp;
    int16_t width;
    int16_t height;
    bool owns_mmap;
    GuiColor *tiles[2];

    int32_t abs_min_x, abs_max_x;
    int32_t abs_min_y, abs_max_y;
    int16_t cur_x;
    int16_t cur_y;
    uint8_t mods;
    bool touch_down;
    bool prev_touch_down;
    bool touch_dirty;
    bool ptr_moved;
    int32_t cur_mt_slot;
    uint32_t r_off, r_len;
    uint32_t g_off, g_len;
    uint32_t b_off, b_len;
};

static EguiFbdevPort *g_active_fbdev = NULL;

/** Convert active GuiColor (RGB565 or ARGB8888) to opaque 32-bit XRGB8888. */
static uint32_t gui_color_to_xrgb8888(GuiColor c)
{
#if EGUI_COLOR_DEPTH == 32
    return (uint32_t)c | 0xFF000000u;
#else
    uint32_t r5 = (uint32_t)((c >> 11) & 0x1Fu);
    uint32_t g6 = (uint32_t)((c >> 5) & 0x3Fu);
    uint32_t b5 = (uint32_t)(c & 0x1Fu);
    uint32_t r = (r5 << 3) | (r5 >> 2);
    uint32_t g = (g6 << 2) | (g6 >> 4);
    uint32_t b = (b5 << 3) | (b5 >> 2);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
#endif
}

/** Convert active GuiColor to 16-bit RGB565 for 16-bpp framebuffers. */
static uint16_t gui_color_to_rgb565(GuiColor c)
{
#if EGUI_COLOR_DEPTH == 32
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
#else
    return (uint16_t)c;
#endif
}

/** Blit clipped @p area tile pixels into @p fb_mem using 16-bpp or 32-bpp format conversion. */
void egui_fbdev_blit_tile(uint8_t *fb_mem, uint32_t line_len, uint32_t bpp, int16_t fb_w,
                          int16_t fb_h, const GuiRect *area, const GuiColor *pixels)
{
    if (!fb_mem || !area || !pixels || fb_w <= 0 || fb_h <= 0) return;
    if (area->x2 < area->x1 || area->y2 < area->y1) return;
    if (bpp != 16u && bpp != 32u) return;

    int32_t span = (int32_t)(area->x2 - area->x1 + 1);
    uint32_t bytes_pp = bpp / 8u;
    for (int16_t y = area->y1; y <= area->y2 && y < fb_h; y++) {
        if (y >= 0 && area->x1 < fb_w) {
            int16_t x1 = area->x1 < 0 ? 0 : area->x1;
            int16_t x2 = area->x2 >= fb_w ? (int16_t)(fb_w - 1) : area->x2;
            uint8_t *dst = fb_mem + (size_t)y * line_len + (size_t)x1 * bytes_pp;
            const GuiColor *src = pixels + (x1 - area->x1);
            if (bpp == 16u) {
                for (int16_t x = x1; x <= x2; x++) {
                    uint16_t px16 = gui_color_to_rgb565(*src++);
                    memcpy(dst, &px16, sizeof(px16));
                    dst += 2;
                }
            } else {
                for (int16_t x = x1; x <= x2; x++) {
                    uint32_t px32 = gui_color_to_xrgb8888(*src++);
                    memcpy(dst, &px32, sizeof(px32));
                    dst += 4;
                }
            }
        }
        pixels += span;
    }
}

static uint32_t pack_fb_pixel(const EguiFbdevPort *p, uint8_t r, uint8_t g, uint8_t b)
{
    if (!p || p->r_len == 0u || p->g_len == 0u || p->b_len == 0u) {
        if (p && p->bpp == 16u) {
            return (uint32_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
        }
        return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    }
    uint32_t rv = (uint32_t)r >> (p->r_len < 8u ? (8u - p->r_len) : 0u);
    uint32_t gv = (uint32_t)g >> (p->g_len < 8u ? (8u - p->g_len) : 0u);
    uint32_t bv = (uint32_t)b >> (p->b_len < 8u ? (8u - p->b_len) : 0u);
    uint32_t rm = (p->r_len >= 32u) ? 0xFFFFFFFFu : ((1u << p->r_len) - 1u) << p->r_off;
    uint32_t gm = (p->g_len >= 32u) ? 0xFFFFFFFFu : ((1u << p->g_len) - 1u) << p->g_off;
    uint32_t bm = (p->b_len >= 32u) ? 0xFFFFFFFFu : ((1u << p->b_len) - 1u) << p->b_off;
    uint32_t out = ((rv << p->r_off) & rm) | ((gv << p->g_off) & gm) | ((bv << p->b_off) & bm);
    if (p->bpp == 32u && ((rm | gm | bm) & 0xFF000000u) == 0u) out |= 0xFF000000u;
    return out;
}

/** GuiHal::flush_cb dispatching tile updates to the active EguiFbdevPort. */
static void fbdev_flush_cb(const GuiRect *area, const GuiColor *pixels)
{
    EguiFbdevPort *p = g_active_fbdev;
    if (!p || !p->fb_mem || !area || !pixels) return;
    bool std_fmt = (p->r_len == 0u) ||
                   (p->bpp == 32u && p->r_off == 16u && p->r_len == 8u && p->g_off == 8u &&
                    p->g_len == 8u && p->b_off == 0u && p->b_len == 8u) ||
                   (p->bpp == 16u && p->r_off == 11u && p->r_len == 5u && p->g_off == 5u &&
                    p->g_len == 6u && p->b_off == 0u && p->b_len == 5u);
    if (std_fmt) {
        egui_fbdev_blit_tile(p->fb_mem, p->line_len, p->bpp, p->width, p->height, area, pixels);
        return;
    }
    if (area->x2 < area->x1 || area->y2 < area->y1) return;
    if (p->bpp != 16u && p->bpp != 32u) return;
    int32_t span = (int32_t)(area->x2 - area->x1 + 1);
    uint32_t bytes_pp = p->bpp / 8u;
    for (int16_t y = area->y1; y <= area->y2 && y < p->height; y++) {
        if (y >= 0 && area->x1 < p->width) {
            int16_t x1 = area->x1 < 0 ? 0 : area->x1;
            int16_t x2 = area->x2 >= p->width ? (int16_t)(p->width - 1) : area->x2;
            uint8_t *dst = p->fb_mem + (size_t)y * p->line_len + (size_t)x1 * bytes_pp;
            const GuiColor *src = pixels + (x1 - area->x1);
            for (int16_t x = x1; x <= x2; x++) {
                uint32_t xrgb = gui_color_to_xrgb8888(*src++);
                uint32_t px =
                    pack_fb_pixel(p, (uint8_t)((xrgb >> 16) & 0xFFu),
                                  (uint8_t)((xrgb >> 8) & 0xFFu), (uint8_t)(xrgb & 0xFFu));
                if (p->bpp == 16u) {
                    uint16_t px16 = (uint16_t)px;
                    memcpy(dst, &px16, sizeof(px16));
                    dst += 2;
                } else {
                    memcpy(dst, &px, sizeof(px));
                    dst += 4;
                }
            }
        }
        pixels += span;
    }
}

/** Allocate double-buffered tile scratch rows sized for @p p->width. */
static int alloc_fbdev_tiles(EguiFbdevPort *p)
{
    if (!p || p->width <= 0) return -1;
    if ((size_t)p->width > SIZE_MAX / (size_t)EGUI_TILE_H / sizeof(GuiColor)) return -1;
    size_t tbytes = (size_t)p->width * (size_t)EGUI_TILE_H * sizeof(GuiColor);
    p->tiles[0] = (GuiColor *)malloc(tbytes);
    p->tiles[1] = p->tiles[0] ? (GuiColor *)malloc(tbytes) : NULL;
    if (!p->tiles[0] || !p->tiles[1]) {
        free(p->tiles[0]);
        free(p->tiles[1]);
        p->tiles[0] = NULL;
        p->tiles[1] = NULL;
        return -1;
    }
    return 0;
}

/** Query EVIOCGABS(ABS_X/ABS_Y) when calibration ranges were not manually overridden. */
static void probe_evdev_abs(EguiFbdevPort *p, int fd)
{
    if (!p || fd < 0) return;
    struct input_absinfo ax, ay;
    if (p->abs_max_x <= p->abs_min_x) {
        if (ioctl(fd, EVIOCGABS(ABS_X), &ax) == 0 && ax.maximum > ax.minimum) {
            p->abs_min_x = ax.minimum;
            p->abs_max_x = ax.maximum;
        } else if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ax.maximum > ax.minimum) {
            p->abs_min_x = ax.minimum;
            p->abs_max_x = ax.maximum;
        }
    }
    if (p->abs_max_y <= p->abs_min_y) {
        if (ioctl(fd, EVIOCGABS(ABS_Y), &ay) == 0 && ay.maximum > ay.minimum) {
            p->abs_min_y = ay.minimum;
            p->abs_max_y = ay.maximum;
        } else if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 && ay.maximum > ay.minimum) {
            p->abs_min_y = ay.minimum;
            p->abs_max_y = ay.maximum;
        }
    }
}

/** Open framebuffer device, query geometry, mmap pixels, and open optional evdev fds. */
EguiFbdevPort *egui_fbdev_open(const EguiFbdevConfig *cfg)
{
    const char *fb_path = (cfg && cfg->fb_path) ? cfg->fb_path : "/dev/fb0";
    int fb_fd = open(fb_path, O_RDWR | O_CLOEXEC);
    if (fb_fd < 0) return NULL;

    struct fb_fix_screeninfo finfo;
    struct fb_var_screeninfo vinfo;
    memset(&finfo, 0, sizeof(finfo));
    memset(&vinfo, 0, sizeof(vinfo));
    if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) != 0 ||
        ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) != 0) {
        close(fb_fd);
        return NULL;
    }
    if (vinfo.xres == 0u || vinfo.yres == 0u || vinfo.xres > (uint32_t)INT16_MAX ||
        vinfo.yres > (uint32_t)INT16_MAX ||
        (vinfo.bits_per_pixel != 16u && vinfo.bits_per_pixel != 32u)) {
        close(fb_fd);
        return NULL;
    }
    uint32_t bytes_pp = vinfo.bits_per_pixel / 8u;
    if (vinfo.xoffset > UINT32_MAX - vinfo.xres || vinfo.yoffset > UINT32_MAX - vinfo.yres) {
        close(fb_fd);
        return NULL;
    }
    uint32_t req_x = vinfo.xoffset + vinfo.xres;
    uint32_t req_y = vinfo.yoffset + vinfo.yres;
    if (req_x > UINT32_MAX / bytes_pp || finfo.line_length < req_x * bytes_pp) {
        close(fb_fd);
        return NULL;
    }
    if (finfo.line_length == 0u || (size_t)req_y > SIZE_MAX / (size_t)finfo.line_length) {
        close(fb_fd);
        return NULL;
    }
    size_t map_sz = (size_t)finfo.line_length * (size_t)req_y;
    if (map_sz == 0u || (finfo.smem_len > 0u && map_sz > (size_t)finfo.smem_len)) {
        close(fb_fd);
        return NULL;
    }
    if ((vinfo.red.length > 0u && (vinfo.red.offset >= vinfo.bits_per_pixel ||
                                   vinfo.red.length > vinfo.bits_per_pixel - vinfo.red.offset)) ||
        (vinfo.green.length > 0u &&
         (vinfo.green.offset >= vinfo.bits_per_pixel ||
          vinfo.green.length > vinfo.bits_per_pixel - vinfo.green.offset)) ||
        (vinfo.blue.length > 0u &&
         (vinfo.blue.offset >= vinfo.bits_per_pixel ||
          vinfo.blue.length > vinfo.bits_per_pixel - vinfo.blue.offset))) {
        close(fb_fd);
        return NULL;
    }
    void *mem = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (mem == MAP_FAILED) {
        close(fb_fd);
        return NULL;
    }

    EguiFbdevPort *p = (EguiFbdevPort *)calloc(1u, sizeof(EguiFbdevPort));
    if (!p) {
        munmap(mem, map_sz);
        close(fb_fd);
        return NULL;
    }
    p->fb_fd = fb_fd;
    p->ev_fd = -1;
    p->kbd_fd = -1;
    p->fb_map_base = mem;
    p->fb_mem = (uint8_t *)mem + (size_t)vinfo.yoffset * (size_t)finfo.line_length +
                (size_t)vinfo.xoffset * (size_t)bytes_pp;
    p->fb_map_size = map_sz;
    p->line_len = finfo.line_length;
    p->bpp = vinfo.bits_per_pixel;
    p->width = (int16_t)vinfo.xres;
    p->height = (int16_t)vinfo.yres;
    p->owns_mmap = true;
    p->r_off = vinfo.red.offset;
    p->r_len = vinfo.red.length;
    p->g_off = vinfo.green.offset;
    p->g_len = vinfo.green.length;
    p->b_off = vinfo.blue.offset;
    p->b_len = vinfo.blue.length;

    if (alloc_fbdev_tiles(p) != 0) {
        egui_fbdev_close(p);
        return NULL;
    }

    if (cfg) {
        p->abs_min_x = cfg->abs_min_x;
        p->abs_max_x = cfg->abs_max_x;
        p->abs_min_y = cfg->abs_min_y;
        p->abs_max_y = cfg->abs_max_y;
        if (cfg->evdev_path) {
            p->ev_fd = open(cfg->evdev_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            probe_evdev_abs(p, p->ev_fd);
        }
        if (cfg->kbd_evdev_path) {
            p->kbd_fd = open(cfg->kbd_evdev_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        }
    }
    g_active_fbdev = p;
    return p;
}

/** Wrap caller-supplied backing RAM as a testable EguiFbdevPort without mmap/evdev. */
EguiFbdevPort *egui_fbdev_create_memory_mock(int16_t w, int16_t h, uint32_t bpp, uint8_t *backing,
                                             uint32_t line_len)
{
    if (!backing || w <= 0 || h <= 0 || (bpp != 16u && bpp != 32u)) return NULL;
    if (line_len < (uint32_t)w * (bpp / 8u)) return NULL;

    EguiFbdevPort *p = (EguiFbdevPort *)calloc(1u, sizeof(EguiFbdevPort));
    if (!p) return NULL;
    p->fb_fd = -1;
    p->ev_fd = -1;
    p->kbd_fd = -1;
    p->fb_mem = backing;
    p->line_len = line_len;
    p->bpp = bpp;
    p->width = w;
    p->height = h;
    p->owns_mmap = false;

    if (alloc_fbdev_tiles(p) != 0) {
        free(p);
        return NULL;
    }
    g_active_fbdev = p;
    return p;
}

/** Release evdev fds, unmap mmap'd framebuffer (if owned), free tiles, and free @p port. */
void egui_fbdev_close(EguiFbdevPort *port)
{
    if (!port) return;
    if (g_active_fbdev == port) g_active_fbdev = NULL;
    if (port->ev_fd >= 0) close(port->ev_fd);
    if (port->kbd_fd >= 0) close(port->kbd_fd);
    if (port->owns_mmap && port->fb_map_base && port->fb_map_size > 0u) {
        munmap(port->fb_map_base, port->fb_map_size);
    }
    if (port->fb_fd >= 0) close(port->fb_fd);
    free(port->tiles[0]);
    free(port->tiles[1]);
    free(port);
}

/** Bind @p port as active fbdev target and return its GuiHal descriptor. */
GuiHal egui_fbdev_hal(EguiFbdevPort *port)
{
    g_active_fbdev = port;
    if (!port) return (GuiHal){0, 0, NULL, NULL};
    return (GuiHal){port->width, port->height, fbdev_flush_cb, NULL};
}

/** Return the pair of tile scratch buffers allocated for @p port. */
GuiColor **egui_fbdev_tile_bufs(EguiFbdevPort *port)
{
    return port ? port->tiles : NULL;
}

/** Return framebuffer width in pixels (0 if NULL). */
int16_t egui_fbdev_width(const EguiFbdevPort *port)
{
    return port ? port->width : 0;
}

/** Return framebuffer height in pixels (0 if NULL). */
int16_t egui_fbdev_height(const EguiFbdevPort *port)
{
    return port ? port->height : 0;
}

/** Set manual EV_ABS calibration bounds used by calibrate_abs(). */
void egui_fbdev_set_abs_range(EguiFbdevPort *port, int32_t min_x, int32_t max_x, int32_t min_y,
                              int32_t max_y)
{
    if (!port) return;
    port->abs_min_x = min_x;
    port->abs_max_x = max_x;
    port->abs_min_y = min_y;
    port->abs_max_y = max_y;
}

/** Render pending dirty/relayout frames of @p ctx into @p port's framebuffer. */
void egui_fbdev_render(EguiFbdevPort *port, GuiCtx *ctx)
{
    if (!port || !ctx) return;
    g_active_fbdev = port;
    if (ctx->has_dirty || ctx->relayout) {
        egui_render_frame(ctx, port->tiles);
    }
}

/** Translate a Linux evdev KEY_* code and active modifier mask into GuiKey. */
GuiKey egui_evdev_keycode_to_egui(uint16_t linux_code, uint8_t mods, bool *out_valid)
{
    bool valid = true;
    GuiKey res = EGUI_KEY_ENTER;
    bool ctrl = (mods & (EGUI_MOD_CTRL | EGUI_MOD_META)) != 0u;
    if (ctrl) {
        if (linux_code == KEY_A)
            res = EGUI_KEY_SELECT_ALL;
        else if (linux_code == KEY_Y)
            res = EGUI_KEY_REDO;
        else if (linux_code == KEY_Z)
            res = (mods & EGUI_MOD_SHIFT) ? EGUI_KEY_REDO : EGUI_KEY_UNDO;
        else if (linux_code == KEY_K)
            res = EGUI_KEY_CMD_PALETTE;
        else
            valid = false;
        if (valid) {
            if (out_valid) *out_valid = true;
            return res;
        }
        valid = true;
    }

    switch (linux_code) {
    case KEY_TAB:
        res = (mods & EGUI_MOD_SHIFT) ? EGUI_KEY_SHIFT_TAB : EGUI_KEY_TAB;
        break;
    case KEY_ENTER:
    case KEY_KPENTER:
        res = EGUI_KEY_ENTER;
        break;
    case KEY_SPACE:
        res = EGUI_KEY_SPACE;
        break;
    case KEY_BACKSPACE:
        res = EGUI_KEY_BACKSPACE;
        break;
    case KEY_DELETE:
        res = EGUI_KEY_DELETE;
        break;
    case KEY_LEFT:
        res = EGUI_KEY_LEFT;
        break;
    case KEY_RIGHT:
        res = EGUI_KEY_RIGHT;
        break;
    case KEY_HOME:
        res = EGUI_KEY_HOME;
        break;
    case KEY_END:
        res = EGUI_KEY_END;
        break;
    case KEY_PAGEUP:
        res = EGUI_KEY_PAGE_UP;
        break;
    case KEY_PAGEDOWN:
        res = EGUI_KEY_PAGE_DOWN;
        break;
    case KEY_UP:
        res = EGUI_KEY_UP;
        break;
    case KEY_DOWN:
        res = EGUI_KEY_DOWN;
        break;
    case KEY_ESC:
        res = EGUI_KEY_ESCAPE;
        break;
    default:
        valid = false;
        break;
    }
    if (out_valid) *out_valid = valid;
    return res;
}

/** Scale raw EV_ABS coordinate [@p lo, @p hi] into [0, @p max_dim - 1] (clamped pass-through if lo
 * >= hi). */
static int16_t calibrate_abs(int32_t val, int32_t lo, int32_t hi, int16_t max_dim)
{
    if (max_dim <= 1) return 0;
    if (hi > lo) {
        if (val < lo) val = lo;
        if (val > hi) val = hi;
        int64_t scaled = ((int64_t)(val - lo) * (int64_t)(max_dim - 1)) / (int64_t)(hi - lo);
        return (int16_t)scaled;
    }
    if (val < 0) val = 0;
    if (val >= max_dim) val = (int32_t)(max_dim - 1);
    return (int16_t)val;
}

/** Update @p port->mods when Shift/Ctrl/Alt/Meta evdev keys are pressed or released. */
static void update_mod_bit(EguiFbdevPort *port, uint16_t code, int32_t value)
{
    uint8_t bit = 0u;
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT)
        bit = EGUI_MOD_SHIFT;
    else if (code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL)
        bit = EGUI_MOD_CTRL;
    else if (code == KEY_LEFTALT || code == KEY_RIGHTALT)
        bit = EGUI_MOD_ALT;
    else if (code == KEY_LEFTMETA || code == KEY_RIGHTMETA)
        bit = EGUI_MOD_META;
    if (!bit) return;
    if (value != 0)
        port->mods |= bit;
    else
        port->mods &= (uint8_t)~bit;
}

/** State-machine decoder processing EV_ABS/EV_REL/EV_KEY/EV_SYN input events for @p ctx. */
void egui_evdev_feed_raw(EguiFbdevPort *port, GuiCtx *ctx, uint16_t type, uint16_t code,
                         int32_t value, int *redraw)
{
    if (!port || !ctx) return;

    if (type == EV_ABS) {
        if (code == ABS_MT_SLOT) {
            port->cur_mt_slot = value;
        } else if (code == ABS_X || (code == ABS_MT_POSITION_X && port->cur_mt_slot == 0)) {
            port->cur_x = calibrate_abs(value, port->abs_min_x, port->abs_max_x, port->width);
            port->ptr_moved = true;
        } else if (code == ABS_Y || (code == ABS_MT_POSITION_Y && port->cur_mt_slot == 0)) {
            port->cur_y = calibrate_abs(value, port->abs_min_y, port->abs_max_y, port->height);
            port->ptr_moved = true;
        } else if (code == ABS_MT_TRACKING_ID && port->cur_mt_slot == 0) {
            port->touch_down = (value >= 0);
            port->touch_dirty = true;
        }
    } else if (type == EV_REL) {
        if (code == REL_X) {
            int32_t nx = (int32_t)port->cur_x + value;
            if (nx < 0) nx = 0;
            if (nx >= port->width) nx = (int32_t)(port->width - 1);
            port->cur_x = (int16_t)nx;
            port->ptr_moved = true;
        } else if (code == REL_Y) {
            int32_t ny = (int32_t)port->cur_y + value;
            if (ny < 0) ny = 0;
            if (ny >= port->height) ny = (int32_t)(port->height - 1);
            port->cur_y = (int16_t)ny;
            port->ptr_moved = true;
        } else if (code == REL_WHEEL) {
#if EGUI_DESKTOP
            egui_input_wheel(ctx, port->cur_x, port->cur_y, 0, (int16_t)(-value * 24));
            if (redraw) *redraw = 1;
#else
            (void)value;
#endif
        }
    } else if (type == EV_KEY) {
        update_mod_bit(port, code, value);
        if (code == BTN_TOUCH || code == BTN_LEFT) {
            port->touch_down = (value != 0);
            port->touch_dirty = true;
        } else {
            bool valid = false;
            GuiKey gk = egui_evdev_keycode_to_egui(code, port->mods, &valid);
            if (valid) {
                egui_input_key_mod(ctx, gk, port->mods, value != 0);
                if (redraw) *redraw = 1;
            }
        }
    } else if (type == EV_SYN && code == SYN_REPORT) {
        if (port->ptr_moved) {
            egui_input_pointer_move(ctx, port->cur_x, port->cur_y);
            port->ptr_moved = false;
            if (redraw) *redraw = 1;
        }
        if (port->touch_dirty || port->touch_down != port->prev_touch_down || port->touch_down) {
            if (port->touch_down || port->prev_touch_down) {
                egui_input_touch(ctx, port->cur_x, port->cur_y, port->touch_down);
                port->prev_touch_down = port->touch_down;
                if (redraw) *redraw = 1;
            }
            port->touch_dirty = false;
        }
    }
}

/** Read all queued input_event structs from a non-blocking evdev fd until EAGAIN. */
static void drain_evdev_fd(EguiFbdevPort *port, GuiCtx *ctx, int *fd_ptr, int *redraw)
{
    if (!fd_ptr || *fd_ptr < 0) return;
    int fd = *fd_ptr;
    struct input_event ev;
    for (;;) {
        ssize_t n = read(fd, &ev, sizeof(ev));
        if (n < (ssize_t)sizeof(ev)) {
            if (n < 0 && errno == EINTR) continue;
            if (n == 0 || (n < 0 && errno == ENODEV)) {
                close(fd);
                *fd_ptr = -1;
            }
            break;
        }
        egui_evdev_feed_raw(port, ctx, ev.type, ev.code, ev.value, redraw);
    }
}

/** Poll pointer and keyboard evdev fds and set @p *redraw if events or dirty nodes remain. */
int egui_fbdev_poll(EguiFbdevPort *port, GuiCtx *ctx, int *redraw)
{
    if (!port || !ctx) return -1;
    drain_evdev_fd(port, ctx, &port->ev_fd, redraw);
    drain_evdev_fd(port, ctx, &port->kbd_fd, redraw);
    if (ctx->has_dirty && redraw) *redraw = 1;
    return 0;
}
