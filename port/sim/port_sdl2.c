/*
 * port_sdl2.c - PC simulator. Same core, one SDL surface of screen size.
 *
 * The simulator owns the flush_cb: it blits each finished tile straight into
 * the surface, so the whole-frame framebuffer lives on the host, not in the
 * egui core. `--frames N` renders N frames of headless traffic and exits, which
 * is what the UI regression check uses (deterministic, no window).
 */
#include "egui/egui.h"
#include "sim_port.h"

#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIM_W 320
#define SIM_H 240
#define TILE_W SIM_W

typedef struct {
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    SDL_Surface *screen;
    int headless;
    int down;
} Sim;

static Sim g_sim;
static SimThemeToggleFn g_sim_theme_cb = NULL;
static void *g_sim_theme_user = NULL;

/** Register the optional callback invoked when the simulator theme hotkey is pressed. */
void sim_set_theme_toggle_cb(SimThemeToggleFn cb, void *user)
{
    g_sim_theme_cb = cb;
    g_sim_theme_user = user;
}

#if EGUI_COLOR_DEPTH != 32
/** Expand a 16-bit RGB565 pixel to 8-bit R, G, B with bit replication. */
static void rgb565_to_rgb(uint16_t c, uint8_t *r, uint8_t *g, uint8_t *b)
{
    /* 5/6-bit channels replicate their top bits so 0x1F/0x3F map to 255 */
    uint8_t r5 = (uint8_t)(c >> 11), g6 = (uint8_t)((c >> 5) & 0x3F), b5 = (uint8_t)(c & 0x1F);
    *r = (uint8_t)((r5 << 3) | (r5 >> 2));
    *g = (uint8_t)((g6 << 2) | (g6 >> 4));
    *b = (uint8_t)((b5 << 3) | (b5 >> 2));
}
#endif

/** GuiHal::flush_cb: convert tile pixels into the SDL RGBX8888 surface. */
static void sim_flush(const GuiRect *area, const GuiColor *pixels)
{
    if (!area || !pixels || area->x2 < area->x1 || area->y2 < area->y1) return;
    if (!g_sim.screen) return;
    int w = g_sim.screen->w, h = g_sim.screen->h;
    if (g_sim.screen->format->BytesPerPixel != 4) return; /* RGBX8888 only */
    int32_t span = (int32_t)(area->x2 - area->x1 + 1);
    uint8_t *base = (uint8_t *)g_sim.screen->pixels;
    for (int16_t y = area->y1; y <= area->y2 && y < h; y++) {
        if (y >= 0 && area->x1 < w) {
            int16_t x1 = (area->x1 < 0) ? 0 : area->x1;
            int16_t x2 = (area->x2 >= w) ? (int16_t)(w - 1) : area->x2;
            if (x1 <= x2) {
                uint32_t *row = (uint32_t *)(base + (int32_t)y * g_sim.screen->pitch) + x1;
                const GuiColor *src = pixels + (x1 - area->x1);
                for (int16_t x = x1; x <= x2; x++) {
#if EGUI_COLOR_DEPTH == 32
                    uint32_t c = (uint32_t)(*src++);
                    *row++ = SDL_MapRGB(g_sim.screen->format, (uint8_t)((c >> 16) & 0xFFu),
                                        (uint8_t)((c >> 8) & 0xFFu), (uint8_t)(c & 0xFFu));
#else
                    EGUI_STATIC_ASSERT(sizeof(GuiColor) == 2, "sim_flush expects RGB565");
                    uint8_t r, g, b;
                    rgb565_to_rgb((uint16_t)(*src++), &r, &g, &b);
                    *row++ = SDL_MapRGB(g_sim.screen->format, r, g, b);
#endif
                }
            }
        }
        pixels += span;
    }
}

/** Create the SDL surface (and window/renderer unless @p headless is non-zero). */
int sim_init(int headless, int frames)
{
    (void)frames; /* rendering is frame-driven by the caller */
    g_sim.headless = headless;
    g_sim.down = 0;
    if (headless) {
        /* no window, but keep a surface so tiles are still rasterised */
        g_sim.screen =
            SDL_CreateRGBSurfaceWithFormat(0, SIM_W, SIM_H, 32, SDL_PIXELFORMAT_RGBX8888);
        if (!g_sim.screen) {
            fprintf(stderr, "sdl2: %s\n", SDL_GetError());
            return -1;
        }
        return 0;
    }
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "sdl2: %s\n", SDL_GetError());
        return -1;
    }
    g_sim.win = SDL_CreateWindow("eGUI", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SIM_W * 2,
                                 SIM_H * 2, SDL_WINDOW_RESIZABLE);
    if (!g_sim.win) {
        fprintf(stderr, "sdl2: %s\n", SDL_GetError());
        sim_shutdown();
        return -1;
    }
    g_sim.ren =
        SDL_CreateRenderer(g_sim.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_sim.ren) {
        g_sim.ren = SDL_CreateRenderer(g_sim.win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!g_sim.ren) {
        fprintf(stderr, "sdl2: %s\n", SDL_GetError());
        sim_shutdown();
        return -1;
    }
    /* scale the 320x240 canvas to any window size; SDL then reports mouse
     * coordinates in canvas pixels, so hit testing survives a resize */
    SDL_RenderSetLogicalSize(g_sim.ren, SIM_W, SIM_H);
    g_sim.tex = SDL_CreateTexture(g_sim.ren, SDL_PIXELFORMAT_RGBX8888, SDL_TEXTUREACCESS_STREAMING,
                                  SIM_W, SIM_H);
    if (!g_sim.tex) {
        fprintf(stderr, "sdl2: %s\n", SDL_GetError());
        sim_shutdown();
        return -1;
    }
    g_sim.screen = SDL_CreateRGBSurfaceWithFormat(0, SIM_W, SIM_H, 32, SDL_PIXELFORMAT_RGBX8888);
    if (!g_sim.screen) {
        fprintf(stderr, "sdl2: %s\n", SDL_GetError());
        sim_shutdown();
        return -1;
    }
    SDL_SetTextureBlendMode(g_sim.tex, SDL_BLENDMODE_NONE);
    return 0;
}

/* headless proof: write the composited surface to a PPM so CI can assert on it */
void sim_dump(const char *path)
{
    if (!g_sim.screen) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", g_sim.screen->w, g_sim.screen->h);
    const uint8_t *base = (const uint8_t *)g_sim.screen->pixels;
    SDL_PixelFormat *fmt = g_sim.screen->format;
    for (int y = 0; y < g_sim.screen->h; y++) {
        const uint8_t *row = base + (uint32_t)y * (uint32_t)g_sim.screen->pitch;
        for (int x = 0; x < g_sim.screen->w; x++) {
            uint32_t px32 = 0u;
            memcpy(&px32, row + (size_t)x * fmt->BytesPerPixel, sizeof(px32));
            fputc((int)((px32 & fmt->Rmask) >> fmt->Rshift), f);
            fputc((int)((px32 & fmt->Gmask) >> fmt->Gshift), f);
            fputc((int)((px32 & fmt->Bmask) >> fmt->Bshift), f);
        }
    }
    fclose(f);
}

/** Update the SDL streaming texture from the backing surface and present it. */
void sim_present(void)
{
    if (g_sim.headless || !g_sim.screen || !g_sim.tex || !g_sim.ren) return;
    SDL_UpdateTexture(g_sim.tex, NULL, g_sim.screen->pixels, g_sim.screen->pitch);
    SDL_RenderClear(g_sim.ren);
    SDL_RenderCopy(g_sim.ren, g_sim.tex, NULL, NULL);
    SDL_RenderPresent(g_sim.ren);
}

/** Tear down SDL resources and clear global simulator state. */
void sim_shutdown(void)
{
    if (g_sim.screen) SDL_FreeSurface(g_sim.screen);
    if (g_sim.tex) SDL_DestroyTexture(g_sim.tex);
    if (g_sim.ren) SDL_DestroyRenderer(g_sim.ren);
    if (g_sim.win) SDL_DestroyWindow(g_sim.win);
    if (!g_sim.headless) SDL_Quit();
    memset(&g_sim, 0, sizeof(g_sim));
}

/** Return a 320x240 GuiHal targeting the software rasterizer and sim_flush. */
GuiHal sim_hal(void)
{
    GuiHal hal;
    hal.screen_w = SIM_W;
    hal.screen_h = SIM_H;
    hal.flush_cb = sim_flush;
    hal.fill_rect_cb = NULL; /* exercise the software rasterizer on the PC */
    return hal;
}

/** Sleep for @p ms milliseconds between simulator frames. */
void sim_delay(uint32_t ms)
{
    SDL_Delay(ms);
}

/* non-blocking event pump; returns 0 to keep running */
int sim_poll(GuiCtx *ctx, int *redraw)
{
    if (!ctx || !redraw) return 0;
    SDL_Event e;
    if (ctx->has_dirty) *redraw = 1;
    int mx = 0, my = 0;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT:
            return 0;
        case SDL_WINDOWEVENT:
            /* re-present the last frame after expose / resize */
            if (e.window.event == SDL_WINDOWEVENT_EXPOSED ||
                e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                *redraw = 1;
            } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                       e.window.event == SDL_WINDOWEVENT_LEAVE) {
                if (g_sim.down) {
                    g_sim.down = 0;
                    egui_input_touch(ctx, -1, -1, false);
                    *redraw = 1;
                }
                if (e.window.event == SDL_WINDOWEVENT_LEAVE) {
                    egui_input_pointer_leave(ctx);
                    *redraw = 1;
                }
            }
            break;
        case SDL_MOUSEMOTION:
            mx = e.motion.x;
            my = e.motion.y;
            egui_input_pointer_move(ctx, (int16_t)mx, (int16_t)my);
            if (g_sim.down) {
                egui_input_touch(ctx, (int16_t)mx, (int16_t)my, true);
                *redraw = 1;
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (e.button.button == SDL_BUTTON_LEFT) {
                g_sim.down = 1;
                egui_input_touch(ctx, (int16_t)e.button.x, (int16_t)e.button.y, true);
                *redraw = 1;
            }
            break;
        case SDL_MOUSEBUTTONUP:
            if (e.button.button == SDL_BUTTON_LEFT) {
                g_sim.down = 0;
                egui_input_touch(ctx, (int16_t)e.button.x, (int16_t)e.button.y, false);
                *redraw = 1;
            }
            break;
        case SDL_KEYDOWN:
            if (e.key.keysym.sym == SDLK_TAB) {
                if (e.key.keysym.mod & KMOD_SHIFT)
                    egui_input_focus_prev(ctx);
                else
                    egui_input_focus_next(ctx);
                *redraw = 1;
            } else if ((e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) &&
                       !e.key.repeat) {
                egui_input_key(ctx, EGUI_KEY_ENTER, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_SPACE && !e.key.repeat) {
                egui_input_key(ctx, EGUI_KEY_SPACE, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_BACKSPACE) {
                egui_input_key(ctx, EGUI_KEY_BACKSPACE, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_LEFT) {
                egui_input_key(ctx, EGUI_KEY_LEFT, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_RIGHT) {
                egui_input_key(ctx, EGUI_KEY_RIGHT, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_UP) {
                egui_input_key(ctx, EGUI_KEY_UP, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_DOWN) {
                egui_input_key(ctx, EGUI_KEY_DOWN, true);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_d && !e.key.repeat) {
                if (g_sim_theme_cb) g_sim_theme_cb(g_sim_theme_user);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_ESCAPE) {
                if (egui_msgbox_is_open(ctx) || egui_menu_is_open(ctx) ||
                    egui_has_open_popup(ctx) || egui_popover_is_open(ctx) ||
                    egui_modal_is_open(ctx) || egui_drawer_is_open(ctx)) {
                    egui_input_key(ctx, EGUI_KEY_ESCAPE, true);
                    *redraw = 1;
                } else {
                    return 0;
                }
            }
            break;
        case SDL_KEYUP:
            if (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) {
                egui_input_key(ctx, EGUI_KEY_ENTER, false);
                *redraw = 1;
            } else if (e.key.keysym.sym == SDLK_SPACE) {
                egui_input_key(ctx, EGUI_KEY_SPACE, false);
                *redraw = 1;
            }
            break;
        default:
            break;
        }
    }
    if (ctx->has_dirty) *redraw = 1;
    return 1;
}