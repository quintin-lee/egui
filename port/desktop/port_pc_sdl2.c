/*
 * port_pc_sdl2.c - native PC desktop SDL2 backend for eGUI (EGUI_DESKTOP=1).
 */
#include "egui/egui.h"
#include "pc_port.h"
#include "port_pc_gpu.h"

#include <SDL.h>

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__) || defined(__APPLE__)
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#include <commdlg.h>
#endif

struct PcPort {
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    SDL_Surface *screen;
    GuiColor *tiles[2];
    int tile_cap_w;
    SDL_Cursor *cur_default;
    SDL_Cursor *cur_pointer;
    SDL_Cursor *cur_text;
    SDL_Cursor *cur_resize_h;
    SDL_Cursor *cur_resize_v;
    SDL_Cursor *cur_grab;
    SDL_Cursor *cur_not_allowed;
    GuiCursor active_cursor;
    bool text_input_active;
    bool has_ime_rect;
    SDL_Rect last_ime_rect;
    bool mouse_down;
    int width;
    int height;
    int win_w;
    int win_h;
    uint16_t dpi_scale_q8;
    EguiFtEngine *ft_eng;
    GuiCtx *hit_ctx;
    int headless;
    int borderless;
    int maximized;
    int sdl_inited;
    PcGpuCtx *gpu;
    int use_gpu;
    uint32_t last_tick_ms;
    Uint32 wake_event;
    Uint32 win_id;
    bool closed;
    SDL_atomic_t wake_pending;
    PcDropFileFn on_drop_file;
    void *drop_file_user;
    PcThemeToggleFn on_toggle_theme;
    void *theme_toggle_user;
};

static PcPort g_default_port;
static PcPort *g_active_port = NULL;
static int g_sdl_video_refs = 0;
static SDL_Cursor *g_global_cursor = NULL;
static bool g_global_text_input = false;
static PcPort *g_global_text_owner = NULL;

/** Free all cursors, GPU backend, SDL surfaces/window, tile buffers, and refcounted SDL init. */
static void port_cleanup_in_place(PcPort *p)
{
    if (!p) return;
    if (g_global_cursor &&
        (g_global_cursor == p->cur_default || g_global_cursor == p->cur_pointer ||
         g_global_cursor == p->cur_text || g_global_cursor == p->cur_resize_h ||
         g_global_cursor == p->cur_resize_v || g_global_cursor == p->cur_grab ||
         g_global_cursor == p->cur_not_allowed)) {
        g_global_cursor = NULL;
    }
    if (p->cur_default) SDL_FreeCursor(p->cur_default);
    if (p->cur_pointer) SDL_FreeCursor(p->cur_pointer);
    if (p->cur_text) SDL_FreeCursor(p->cur_text);
    if (p->cur_resize_h) SDL_FreeCursor(p->cur_resize_h);
    if (p->cur_resize_v) SDL_FreeCursor(p->cur_resize_v);
    if (p->cur_grab) SDL_FreeCursor(p->cur_grab);
    if (p->cur_not_allowed) SDL_FreeCursor(p->cur_not_allowed);
    if (g_global_text_owner == p) {
        if (g_global_text_input && g_sdl_video_refs > 0) SDL_StopTextInput();
        g_global_text_input = false;
        g_global_text_owner = NULL;
    }
    if (p->gpu) pc_gpu_destroy(p->gpu);
    if (p->screen) SDL_FreeSurface(p->screen);
    if (p->tex) SDL_DestroyTexture(p->tex);
    if (p->ren) SDL_DestroyRenderer(p->ren);
    if (p->win) SDL_DestroyWindow(p->win);
    free(p->tiles[0]);
    free(p->tiles[1]);
    if (p->sdl_inited) {
        if (g_sdl_video_refs > 0) g_sdl_video_refs--;
        if (g_sdl_video_refs == 0) {
            SDL_Quit();
            g_global_cursor = NULL;
            g_global_text_input = false;
            g_global_text_owner = NULL;
        }
    }
    if (g_active_port == p) g_active_port = NULL;
    memset(p, 0, sizeof(*p));
}

/** Ensure the dual tile-row buffers fit width @p w without integer overflow. */
static int alloc_tiles(PcPort *p, int w)
{
    if (w <= 0) return -1;
    if (w <= p->tile_cap_w && p->tiles[0] && p->tiles[1]) return 0;
    size_t max_w = SIZE_MAX / ((size_t)EGUI_TILE_H * sizeof(GuiColor));
    if ((size_t)w > max_w) return -1;
    size_t bytes = (size_t)w * EGUI_TILE_H * sizeof(GuiColor);
    GuiColor *t0 = (GuiColor *)malloc(bytes);
    if (!t0) return -1;
    GuiColor *t1 = (GuiColor *)malloc(bytes);
    if (!t1) {
        free(t0);
        return -1;
    }
    free(p->tiles[0]);
    free(p->tiles[1]);
    p->tiles[0] = t0;
    p->tiles[1] = t1;
    p->tile_cap_w = w;
    return 0;
}

/** Round a logical pixel dimension to physical pixels using Q8.8 DPI scale. */
static int dpi_phys_dim(int logical, uint16_t scale_q8)
{
    if (logical < 1) return 1;
    if (scale_q8 <= 256u) return logical;
    int64_t phys = ((int64_t)logical * (int64_t)scale_q8 + 128) >> 8;
    if (phys < 1) phys = 1;
    if (phys > INT_MAX) phys = INT_MAX;
    return (int)phys;
}

/** Create or recreate the software ARGB8888 surface and streaming SDL texture at @p w x @p h. */
static int create_backing(PcPort *p, int w, int h)
{
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int phys_w = dpi_phys_dim(p->win_w > 0 ? p->win_w : w, p->dpi_scale_q8);
    int tile_w = (phys_w > w) ? phys_w : w;
    if (alloc_tiles(p, tile_w) != 0) return -1;

    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) {
        fprintf(stderr, "pc_sdl2: surface error: %s\n", SDL_GetError());
        return -1;
    }

    SDL_Texture *tex = NULL;
    if (!p->headless && p->ren) {
        tex = SDL_CreateTexture(p->ren, SDL_PIXELFORMAT_ARGB8888,
                                SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!tex) {
            fprintf(stderr, "pc_sdl2: texture error: %s\n", SDL_GetError());
            SDL_FreeSurface(surf);
            return -1;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
    }

    if (p->screen) SDL_FreeSurface(p->screen);
    p->screen = surf;
    if (tex) {
        if (p->tex) SDL_DestroyTexture(p->tex);
        p->tex = tex;
    }
    p->width = w;
    p->height = h;
    return 0;
}

/** GuiHal::flush_cb: blit a rendered tile rect into the active port's ARGB8888 surface. */
static void pc_flush(const GuiRect *area, const GuiColor *pixels)
{
    PcPort *p = g_active_port ? g_active_port : &g_default_port;
    if (!p->screen || !area || !pixels || area->x2 < area->x1 || area->y2 < area->y1) return;
    int w = p->screen->w, h = p->screen->h;
    int32_t span = (int32_t)(area->x2 - area->x1 + 1);
    uint8_t *base = (uint8_t *)p->screen->pixels;
    for (int16_t y = area->y1; y <= area->y2 && y < h; y++) {
        if (y >= 0 && area->x1 < w) {
            int16_t x1 = area->x1 < 0 ? 0 : area->x1;
            int16_t x2 = area->x2 >= w ? (int16_t)(w - 1) : area->x2;
            if (x1 <= x2) {
                uint8_t *dst = base + (int32_t)y * p->screen->pitch + (size_t)x1 * sizeof(GuiColor);
                memcpy(dst, pixels + (x1 - area->x1), (size_t)(x2 - x1 + 1) * sizeof(GuiColor));
            }
        }
        pixels += span;
    }
}

/** Compute Q8.8 DPI scale factor from logical window width vs physical drawable width. */
static uint16_t compute_scale_q8(int win_w, int out_w)
{
    if (win_w <= 0 || out_w <= win_w) return 256u;
    uint32_t sq = ((uint32_t)out_w * 256u + (uint32_t)(win_w / 2)) / (uint32_t)win_w;
    if (sq < 256u) sq = 256u;
    if (sq > 768u) sq = 768u;
    return (uint16_t)sq;
}

/** Initialize @p p, optionally creating the SDL window, renderer, GL backend, and cursors. */
static int port_init_in_place(PcPort *p, const PcPortConfig *cfg)
{
    memset(p, 0, sizeof(*p));
    SDL_AtomicSet(&p->wake_pending, 0);
    int w = (cfg && cfg->width > 0) ? cfg->width : 960;
    int h = (cfg && cfg->height > 0) ? cfg->height : 640;
    int mw = (cfg && cfg->min_width > 0) ? cfg->min_width : 480;
    int mh = (cfg && cfg->min_height > 0) ? cfg->min_height : 320;
    const char *title = (cfg && cfg->title) ? cfg->title : "eGUI Desktop";
    p->headless = (cfg && cfg->headless) ? 1 : 0;
    p->borderless = (cfg && cfg->borderless) ? 1 : 0;
    p->use_gpu = (cfg && cfg->use_gpu && !p->headless) ? 1 : 0;
    p->win_w = w;
    p->win_h = h;
    p->dpi_scale_q8 = 256u;
    p->on_toggle_theme = cfg ? cfg->on_toggle_theme : NULL;
    p->theme_toggle_user = cfg ? cfg->theme_toggle_user : NULL;
    g_active_port = p;

    if (p->headless) {
        const char *env_scale = getenv("EGUI_DPI_SCALE");
        if (env_scale && env_scale[0]) {
            double sc = atof(env_scale);
            if (sc >= 1.0 && sc <= 3.0) {
                p->dpi_scale_q8 = (uint16_t)(sc * 256.0 + 0.5);
            }
        }
        int bw = (int)(((int32_t)w * (int32_t)p->dpi_scale_q8 + 128) >> 8);
        int bh = (int)(((int32_t)h * (int32_t)p->dpi_scale_q8 + 128) >> 8);
        return create_backing(p, bw, bh);
    }

    if (g_sdl_video_refs == 0) {
        (void)setlocale(LC_CTYPE, "");
        const char *wd = getenv("WAYLAND_DISPLAY");
        if (wd && wd[0] != '\0' && !getenv("SDL_VIDEODRIVER") && !getenv("SDL_VIDEO_DRIVER")) {
            SDL_SetHint("SDL_VIDEO_DRIVER", "wayland,x11");
#ifdef SDL_HINT_VIDEODRIVER
            SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland,x11");
#endif
        }
#ifdef SDL_HINT_IME_SHOW_UI
        SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
#endif
#ifdef SDL_HINT_IME_SUPPORT_EXTENDED_TEXT
        SDL_SetHint(SDL_HINT_IME_SUPPORT_EXTENDED_TEXT, "1");
#endif
        if (!getenv("SDL_IME_IMPLEMENTED_UI")) {
            SDL_SetHint("SDL_IME_IMPLEMENTED_UI", "composition");
        }
        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            fprintf(stderr, "pc_sdl2: %s\n", SDL_GetError());
            return -1;
        }
    }
    p->sdl_inited = 1;
    g_sdl_video_refs++;

    p->wake_event = SDL_RegisterEvents(1);
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);

    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (p->borderless) flags |= SDL_WINDOW_BORDERLESS;
    if (p->use_gpu) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        flags |= SDL_WINDOW_OPENGL;
    }
    p->win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              w, h, flags);
    if (!p->win) {
        fprintf(stderr, "pc_sdl2: %s\n", SDL_GetError());
        return -1;
    }
    SDL_SetWindowMinimumSize(p->win, mw, mh);

    if (p->use_gpu) {
        p->gpu = pc_gpu_create(p->win);
        if (p->gpu) {
            int real_w = w, real_h = h, out_w = w, out_h = h;
            SDL_GetWindowSize(p->win, &real_w, &real_h);
            SDL_GL_GetDrawableSize(p->win, &out_w, &out_h);
            p->win_w = real_w;
            p->win_h = real_h;
            p->width = out_w > 0 ? out_w : real_w;
            p->height = out_h > 0 ? out_h : real_h;
            p->dpi_scale_q8 = compute_scale_q8(real_w, p->width);
            pc_gpu_resize(p->gpu, p->width, p->height);
            goto init_cursors;
        }
        p->use_gpu = 0;
        SDL_DestroyWindow(p->win);
        flags &= ~(Uint32)SDL_WINDOW_OPENGL;
        p->win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  w, h, flags);
        if (!p->win) return -1;
        SDL_SetWindowMinimumSize(p->win, mw, mh);
    }

    p->ren = SDL_CreateRenderer(p->win, -1,
                                SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!p->ren) {
        p->ren = SDL_CreateRenderer(p->win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!p->ren) {
        fprintf(stderr, "pc_sdl2: %s\n", SDL_GetError());
        return -1;
    }

    int real_w = w, real_h = h;
    SDL_GetWindowSize(p->win, &real_w, &real_h);
    int out_w = real_w, out_h = real_h;
    SDL_GetRendererOutputSize(p->ren, &out_w, &out_h);
    if (out_w < 1) out_w = real_w;
    if (out_h < 1) out_h = real_h;
    p->win_w = real_w;
    p->win_h = real_h;
    p->dpi_scale_q8 = compute_scale_q8(real_w, out_w);
    if (create_backing(p, out_w, out_h) != 0) return -1;

init_cursors:
    p->win_id = p->win ? SDL_GetWindowID(p->win) : 0u;
    p->closed = false;
    p->cur_default = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
    p->cur_pointer = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND);
    p->cur_text = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_IBEAM);
    p->cur_resize_h = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEWE);
    p->cur_resize_v = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENS);
    p->cur_grab = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
    p->cur_not_allowed = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NO);
    p->active_cursor = EGUI_CURSOR_DEFAULT;
    return 0;
}

/** Allocate and initialize a new multi-instance PcPort window from @p cfg. */
PcPort *pc_port_create(const PcPortConfig *cfg)
{
    PcPort *p = (PcPort *)calloc(1u, sizeof(PcPort));
    if (!p) return NULL;
    if (port_init_in_place(p, cfg) != 0) {
        port_cleanup_in_place(p);
        free(p);
        return NULL;
    }
    return p;
}

/** Clean up and free a dynamically created PcPort instance. */
void pc_port_destroy(PcPort *port)
{
    if (!port) return;
    port_cleanup_in_place(port);
    free(port);
}

/** Legacy wrapper initializing the global default PC port instance. */
int pc_init(const PcPortConfig *cfg)
{
    int rc = port_init_in_place(&g_default_port, cfg);
    if (rc != 0) port_cleanup_in_place(&g_default_port);
    return rc;
}

/** Build a GuiHal pointing to @p p's logical dimensions and software flush callback. */
GuiHal pc_port_hal(PcPort *p)
{
    GuiHal hal;
    if (!p) {
        memset(&hal, 0, sizeof(hal));
        return hal;
    }
    g_active_port = p;
    hal.screen_w = (int16_t)(p->win_w > 0 ? p->win_w : p->width);
    hal.screen_h = (int16_t)(p->win_h > 0 ? p->win_h : p->height);
    hal.flush_cb = pc_flush;
    hal.fill_rect_cb = NULL;
    return hal;
}

/** Legacy wrapper returning the default port's GuiHal descriptor. */
GuiHal pc_hal(void)
{
    return pc_port_hal(&g_default_port);
}

/** Return the Q8.8 DPI scale factor clamped to at least 256 (1.0x). */
uint16_t pc_port_dpi_scale_q8(const PcPort *p)
{
    if (!p) return 256u;
    return (p->dpi_scale_q8 > 256u) ? p->dpi_scale_q8 : 256u;
}

/** Legacy wrapper returning the default port's Q8.8 DPI scale factor. */
uint16_t pc_dpi_scale_q8(void)
{
    return pc_port_dpi_scale_q8(&g_default_port);
}

/** SDL hit-test callback enabling edge resizing and titlebar dragging on borderless windows. */
static SDL_HitTestResult SDLCALL pc_hit_test(SDL_Window *win, const SDL_Point *pt, void *data)
{
    (void)win;
    const PcPort *p = (const PcPort *)data;
    if (!p || !p->borderless || !p->hit_ctx) return SDL_HITTEST_NORMAL;
    int ww = p->win_w, wh = p->win_h;
    const int edge = 6;
    bool l = pt->x < edge, r = pt->x >= ww - edge;
    bool t = pt->y < edge, b = pt->y >= wh - edge;
    if (t && l) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (t && r) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (b && l) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    if (b && r) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (l) return SDL_HITTEST_RESIZE_LEFT;
    if (r) return SDL_HITTEST_RESIZE_RIGHT;
    if (t) return SDL_HITTEST_RESIZE_TOP;
    if (b) return SDL_HITTEST_RESIZE_BOTTOM;
    if (pt->y < 46) {
        GuiIdx hit = egui_hit_test(p->hit_ctx, (int16_t)pt->x, (int16_t)pt->y);
        if (hit == EGUI_NULL_IDX ||
            p->hit_ctx->nodes[hit].tag == TAG_BOX ||
            p->hit_ctx->nodes[hit].tag == TAG_LABEL) {
            return SDL_HITTEST_DRAGGABLE;
        }
    }
    return SDL_HITTEST_NORMAL;
}

/** Bind context/font engine, install borderless hit-testing, and push DPI + GPU backend. */
void pc_port_sync_dpi(PcPort *p, GuiCtx *ctx, EguiFtEngine *ft)
{
    if (!p) return;
    p->ft_eng = ft;
    p->hit_ctx = ctx;
    if (p->win && p->borderless) {
        SDL_SetWindowHitTest(p->win, pc_hit_test, p);
    }
    uint16_t s = pc_port_dpi_scale_q8(p);
    if (ft) egui_ft_set_dpi_scale(ft, s);
    if (ctx) {
        egui_set_dpi_scale(ctx, s);
        if (p->gpu) egui_set_render_backend(ctx, pc_gpu_backend(p->gpu));
    }
}

/** Legacy wrapper syncing DPI and backend state for the default port. */
void pc_sync_dpi(GuiCtx *ctx, EguiFtEngine *ft)
{
    pc_port_sync_dpi(&g_default_port, ctx, ft);
}

/** Minimize the window associated with @p p. */
void pc_port_window_minimize(const PcPort *p)
{
    if (p && !p->headless && p->win) SDL_MinimizeWindow(p->win);
}

/** Legacy wrapper minimizing the default port window. */
void pc_window_minimize(void)
{
    pc_port_window_minimize(&g_default_port);
}

/** Toggle between restored and maximized window state for @p p. */
void pc_port_window_toggle_max(PcPort *p)
{
    if (!p || p->headless || !p->win) return;
    if ((SDL_GetWindowFlags(p->win) & SDL_WINDOW_MAXIMIZED) != 0u) {
        SDL_RestoreWindow(p->win);
        p->maximized = 0;
    } else {
        SDL_MaximizeWindow(p->win);
        p->maximized = 1;
    }
}

/** Legacy wrapper toggling maximized state on the default port window. */
void pc_window_toggle_max(void)
{
    pc_port_window_toggle_max(&g_default_port);
}

#if defined(__linux__) || defined(__APPLE__)
/** Fork/exec a desktop helper (e.g. zenity/kdialog/osascript) and capture its trimmed stdout. */
static int run_dialog_exec(char *const argv[], char *out_path, size_t cap)
{
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pfd[0]);
        if (dup2(pfd[1], STDOUT_FILENO) < 0) _exit(127);
        if (pfd[1] != STDOUT_FILENO) close(pfd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull != STDERR_FILENO) close(devnull);
        } else {
            close(STDERR_FILENO);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t total = 0u;
    while (total + 1u < cap) {
        ssize_t n = read(pfd[0], out_path + total, cap - 1u - total);
        if (n > 0) {
            total += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    out_path[total] = '\0';
    while (total > 0u && (out_path[total - 1u] == '\n' || out_path[total - 1u] == '\r')) {
        out_path[--total] = '\0';
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
#endif

/** Open a platform-native file picker dialog and store the selected path in @p out_path. */
bool pc_port_open_file_dialog(const PcPort *p, const char *title, char *out_path, size_t cap)
{
    if (!p || !out_path || cap == 0u || p->headless) return false;
    out_path[0] = '\0';
    const char *t = (title && title[0]) ? title : "Select File";
#if defined(__linux__)
    char title_buf[160];
    snprintf(title_buf, sizeof(title_buf), "%s", t);
    char *zen_argv[] = {
        (char *)"zenity", (char *)"--file-selection",
        (char *)"--title", title_buf, NULL
    };
    int rc = run_dialog_exec(zen_argv, out_path, cap);
    if (rc == 0 && out_path[0] != '\0') return true;
    if (rc == 127) {
        char *kdg_argv[] = {
            (char *)"kdialog", (char *)"--getopenfilename", (char *)".",
            (char *)"--title", title_buf, NULL
        };
        rc = run_dialog_exec(kdg_argv, out_path, cap);
        if (rc == 0 && out_path[0] != '\0') return true;
    }
    out_path[0] = '\0';
    return false;
#elif defined(__APPLE__)
    char title_buf[160];
    snprintf(title_buf, sizeof(title_buf), "%s", t);
    char *osa_argv[] = {
        (char *)"osascript",
        (char *)"-e",
        (char *)"on run argv\nreturn POSIX path of (choose file with prompt (item 1 of argv))\nend run",
        title_buf,
        NULL
    };
    int rc = run_dialog_exec(osa_argv, out_path, cap);
    if (rc == 0 && out_path[0] != '\0') return true;
    out_path[0] = '\0';
    return false;
#elif defined(_WIN32)
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = (DWORD)sizeof(ofn);
    ofn.lpstrFile = out_path;
    ofn.nMaxFile = (DWORD)cap;
    ofn.lpstrTitle = t;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) return out_path[0] != '\0';
    out_path[0] = '\0';
    return false;
#else
    (void)t;
    return false;
#endif
}

/** Legacy wrapper opening a native file dialog for the default port. */
bool pc_open_file_dialog(const char *title, char *out_path, size_t cap)
{
    return pc_port_open_file_dialog(&g_default_port, title, out_path, cap);
}

/** Return the double-buffered tile scratch buffer pointers owned by @p p. */
GuiColor **pc_port_tile_bufs(PcPort *p)
{
    return p ? p->tiles : NULL;
}

/** Legacy wrapper returning the default port's tile buffers. */
GuiColor **pc_tile_bufs(void)
{
    return pc_port_tile_bufs(&g_default_port);
}

/** Resize software surfaces or GPU drawable extents and update @p ctx's screen dimensions. */
int pc_port_resize_surface(PcPort *p, GuiCtx *ctx, int w, int h)
{
    if (!p) return -1;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    p->win_w = w;
    p->win_h = h;
    g_active_port = p;
    int out_w = w, out_h = h;
    if (p->gpu) {
        SDL_GL_GetDrawableSize(p->win, &out_w, &out_h);
        if (out_w < 1) out_w = w;
        if (out_h < 1) out_h = h;
        p->width = out_w;
        p->height = out_h;
        p->dpi_scale_q8 = compute_scale_q8(w, out_w);
        pc_gpu_resize(p->gpu, out_w, out_h);
    } else if (!p->headless && p->ren) {
        SDL_GetRendererOutputSize(p->ren, &out_w, &out_h);
        if (out_w < 1) out_w = w;
        if (out_h < 1) out_h = h;
        p->dpi_scale_q8 = compute_scale_q8(w, out_w);
        if (out_w != p->width || out_h != p->height) {
            if (create_backing(p, out_w, out_h) != 0) return -1;
        } else {
            int phys_w = dpi_phys_dim(w, p->dpi_scale_q8);
            if (phys_w > p->tile_cap_w && alloc_tiles(p, phys_w) != 0) return -1;
        }
    } else {
        out_w = (int)(((int32_t)w * (int32_t)pc_port_dpi_scale_q8(p) + 128) >> 8);
        out_h = (int)(((int32_t)h * (int32_t)pc_port_dpi_scale_q8(p) + 128) >> 8);
        if (out_w != p->width || out_h != p->height) {
            if (create_backing(p, out_w, out_h) != 0) return -1;
        } else {
            int phys_w = dpi_phys_dim(w, p->dpi_scale_q8);
            if (phys_w > p->tile_cap_w && alloc_tiles(p, phys_w) != 0) return -1;
        }
    }
    if (p->ft_eng) egui_ft_set_dpi_scale(p->ft_eng, pc_port_dpi_scale_q8(p));
    if (ctx) {
        egui_set_dpi_scale(ctx, pc_port_dpi_scale_q8(p));
        egui_resize(ctx, (int16_t)w, (int16_t)h);
    }
    return 0;
}

/** Legacy wrapper resizing the default port's surface and viewport. */
int pc_resize_surface(GuiCtx *ctx, int w, int h)
{
    return pc_port_resize_surface(&g_default_port, ctx, w, h);
}

/** Update the OS mouse cursor to match egui_get_cursor(@p ctx) when changed. */
static void sync_cursor(PcPort *p, const GuiCtx *ctx)
{
    if (!p || p->headless || !ctx) return;
    if (p->win && !(SDL_GetWindowFlags(p->win) & SDL_WINDOW_MOUSE_FOCUS)) return;
    GuiCursor c = egui_get_cursor(ctx);
    p->active_cursor = c;
    SDL_Cursor *sc = p->cur_default;
    switch (c) {
    case EGUI_CURSOR_POINTER:     if (p->cur_pointer) sc = p->cur_pointer; break;
    case EGUI_CURSOR_TEXT:        if (p->cur_text) sc = p->cur_text; break;
    case EGUI_CURSOR_RESIZE_H:    if (p->cur_resize_h) sc = p->cur_resize_h; break;
    case EGUI_CURSOR_RESIZE_V:    if (p->cur_resize_v) sc = p->cur_resize_v; break;
    case EGUI_CURSOR_GRAB:        if (p->cur_grab) sc = p->cur_grab; break;
    case EGUI_CURSOR_NOT_ALLOWED: if (p->cur_not_allowed) sc = p->cur_not_allowed; break;
    default: break;
    }
    if (sc && sc != g_global_cursor) {
        SDL_SetCursor(sc);
        g_global_cursor = sc;
    }
}

/** Return true if the focused node in @p ctx is an input, textarea, or combobox. */
static bool focused_is_text_entry(const GuiCtx *ctx)
{
    if (!ctx || ctx->focused_node == EGUI_NULL_IDX ||
        ctx->focused_node >= ctx->node_count ||
        (ctx->nodes[ctx->focused_node].reserved & EGUI_NODE_FREE)) {
        return false;
    }
    uint8_t tag = ctx->nodes[ctx->focused_node].tag;
    return tag == TAG_INPUT || tag == TAG_TEXTAREA || tag == TAG_COMBOBOX;
}

/** Enable/disable SDL text input and update the candidate IME rectangle for @p ctx. */
static void sync_ime(PcPort *p, const GuiCtx *ctx)
{
    if (p->headless) return;
    bool want_input = focused_is_text_entry(ctx) || egui_cmdpalette_is_open(ctx);
    if (want_input) {
        if (!p->text_input_active || g_global_text_owner != p || !SDL_IsTextInputActive()) {
            SDL_StartTextInput();
            p->text_input_active = true;
            g_global_text_input = true;
            g_global_text_owner = p;
            p->has_ime_rect = false;
        }
        GuiRect r;
        if (egui_input_get_ime_rect(ctx, &r)) {
            SDL_Rect sr = { r.x1, r.y1, r.x2 - r.x1 + 1, r.y2 - r.y1 + 1 };
            if (!p->has_ime_rect || sr.x != p->last_ime_rect.x || sr.y != p->last_ime_rect.y ||
                sr.w != p->last_ime_rect.w || sr.h != p->last_ime_rect.h) {
                SDL_SetTextInputRect(&sr);
                p->last_ime_rect = sr;
                p->has_ime_rect = true;
            }
        }
    } else if (p->text_input_active || g_global_text_owner == p) {
        SDL_StopTextInput();
        p->text_input_active = false;
        g_global_text_input = false;
        if (g_global_text_owner == p) g_global_text_owner = NULL;
        p->has_ime_rect = false;
    }
}

/** Copy active selection to clipboard; returns true if cut-eligible (INPUT/TEXTAREA). */
static bool copy_input_selection(const GuiCtx *ctx)
{
    if (!ctx || ctx->focused_node == EGUI_NULL_IDX ||
        ctx->focused_node >= ctx->node_count ||
        (ctx->nodes[ctx->focused_node].reserved & EGUI_NODE_FREE)) {
        return false;
    }
    uint8_t tag = ctx->nodes[ctx->focused_node].tag;
    uint16_t a = 0, b = 0;
    const char *src = NULL;
    if (tag == TAG_INPUT) {
        if (!egui_input_get_selection(ctx, ctx->focused_node, &a, &b) || a >= b) return false;
        GuiIdx slot_idx = ctx->nodes[ctx->focused_node].input_slot;
        if (slot_idx >= EGUI_MAX_INPUTS || !ctx->inputs[slot_idx].buf) return false;
        src = ctx->inputs[slot_idx].buf;
    } else if (tag == TAG_TEXTAREA) {
        if (!egui_textarea_get_selection(ctx, ctx->focused_node, &a, &b) || a >= b) return false;
        src = egui_textarea_get_text(ctx, ctx->focused_node);
        if (!src) return false;
    } else if (tag == TAG_RICHTEXT) {
        uint32_t ra = 0u, rb = 0u;
        if (!egui_richtext_get_selection(ctx, ctx->focused_node, &ra, &rb) || ra >= rb) return false;
        uint32_t span_len = rb - ra;
        uint16_t cap = (span_len >= 65534u) ? 65535u : (uint16_t)(span_len + 1u);
        char *rt_tmp = (char *)malloc((size_t)cap);
        if (!rt_tmp) return false;
        if (egui_richtext_copy_selection(ctx, ctx->focused_node, rt_tmp, cap) > 0u) {
            SDL_SetClipboardText(rt_tmp);
        }
        free(rt_tmp);
        return false;
    } else if (tag == TAG_DOCVIEW) {
        uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
        if (!egui_docview_get_selection(ctx, ctx->focused_node, &sb, &so, &eb, &eo)) return false;
        uint32_t cap = 65536u;
        char *dv_tmp = (char *)malloc((size_t)cap);
        if (!dv_tmp) return false;
        if (egui_docview_copy_selection(ctx, ctx->focused_node, dv_tmp, cap) > 0u) {
            SDL_SetClipboardText(dv_tmp);
        }
        free(dv_tmp);
        return false;
    } else {
        return false;
    }
    size_t len = (size_t)(b - a);
    char *tmp = (char *)malloc(len + 1);
    if (!tmp) return false;
    memcpy(tmp, src + a, len);
    tmp[len] = '\0';
    SDL_SetClipboardText(tmp);
    free(tmp);
    return true;
}

/** Translate an SDL modifier bitmask to eGUI's EGUI_MOD_* flags. */
static uint8_t sdl_to_egui_mods(Uint16 mod)
{
    uint8_t m = EGUI_MOD_NONE;
    if (mod & KMOD_SHIFT) m = (uint8_t)(m | EGUI_MOD_SHIFT);
    if (mod & KMOD_CTRL)  m = (uint8_t)(m | EGUI_MOD_CTRL);
    if (mod & KMOD_ALT)   m = (uint8_t)(m | EGUI_MOD_ALT);
    if (mod & KMOD_GUI)   m = (uint8_t)(m | EGUI_MOD_META);
    return m;
}

/** Wake a sleeping event loop by pushing at most one pending wake SDL user event. */
void pc_port_wake(PcPort *p)
{
    if (!p) return;
    if (!SDL_AtomicCAS(&p->wake_pending, 0, 1)) return;
    if (!p->headless && p->wake_event != 0u && p->wake_event != (Uint32)-1) {
        SDL_Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = p->wake_event;
        (void)SDL_PushEvent(&ev);
    }
}

/** Legacy wrapper waking the default port event loop. */
void pc_wake(void)
{
    pc_port_wake(&g_default_port);
}

/** Set the drag-and-drop file callback on @p p. */
void pc_port_set_drop_file_cb(PcPort *p, PcDropFileFn cb, void *user)
{
    if (!p) return;
    p->on_drop_file = cb;
    p->drop_file_user = user;
}

/** Legacy wrapper setting the drag-and-drop file callback on the default port. */
void pc_set_drop_file_cb(PcDropFileFn cb, void *user)
{
    pc_port_set_drop_file_cb(&g_default_port, cb, user);
}

/** Set the theme-toggle callback on @p p. */
void pc_port_set_theme_toggle_cb(PcPort *p, PcThemeToggleFn cb, void *user)
{
    if (!p) return;
    p->on_toggle_theme = cb;
    p->theme_toggle_user = user;
}

/** Legacy wrapper setting the theme-toggle callback on the default port. */
void pc_set_theme_toggle_cb(PcThemeToggleFn cb, void *user)
{
    pc_port_set_theme_toggle_cb(&g_default_port, cb, user);
}

/** Write UTF-8 text to the SDL clipboard on non-headless ports. */
void pc_port_set_clipboard_text(const PcPort *p, const char *utf8)
{
    if (p && !p->headless && utf8) SDL_SetClipboardText(utf8);
}

/** Legacy wrapper writing UTF-8 text to the SDL clipboard via the default port. */
void pc_set_clipboard_text(const char *utf8)
{
    pc_port_set_clipboard_text(&g_default_port, utf8);
}

/** Return true for navigation/editing keys suppressed while SDL IME composition is active. */
static bool sdl_key_owned_by_ime(SDL_Keycode sym)
{
    switch (sym) {
    case SDLK_ESCAPE:
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_BACKSPACE:
    case SDLK_DELETE:
    case SDLK_TAB:
    case SDLK_SPACE:
    case SDLK_LEFT:
    case SDLK_RIGHT:
    case SDLK_UP:
    case SDLK_DOWN:
    case SDLK_HOME:
    case SDLK_END:
    case SDLK_PAGEUP:
    case SDLK_PAGEDOWN:
        return true;
    default:
        return false;
    }
}

/** Translate and dispatch one SDL_Event to @p ctx, updating @p *redraw and close state. */
static int handle_event(PcPort *p, GuiCtx *ctx, const SDL_Event *e, int *redraw)
{
    if (p->wake_event != 0u && p->wake_event != (Uint32)-1 &&
        e->type == p->wake_event) {
        *redraw = 1;
        return 1;
    }
    switch (e->type) {
    case SDL_QUIT:
        return 0;
    case SDL_DROPFILE:
        if (p->on_drop_file && e->drop.file) {
            p->on_drop_file(e->drop.file, p->drop_file_user);
        }
        SDL_free(e->drop.file);
        *redraw = 1;
        break;
    case SDL_WINDOWEVENT:
        if (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            pc_port_resize_surface(p, ctx, e->window.data1, e->window.data2);
            *redraw = 1;
        } else if (e->window.event == SDL_WINDOWEVENT_EXPOSED) {
            *redraw = 1;
        } else if (e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
            p->text_input_active = false;
            p->has_ime_rect = false;
            *redraw = 1;
        } else if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            p->has_ime_rect = false;
            if (p->mouse_down) {
                p->mouse_down = false;
                egui_input_touch(ctx, -1, -1, false);
                *redraw = 1;
            }
            if (ctx->ime_comp[0] != '\0') {
                egui_input_set_composition(ctx, NULL);
                *redraw = 1;
            }
        } else if (e->window.event == SDL_WINDOWEVENT_LEAVE) {
            if (p->mouse_down) {
                p->mouse_down = false;
                egui_input_touch(ctx, -1, -1, false);
            }
            egui_input_pointer_leave(ctx);
            *redraw = 1;
        } else if (e->window.event == SDL_WINDOWEVENT_CLOSE) {
            p->closed = true;
            return 0;
        }
        break;
    case SDL_MOUSEMOTION:
        egui_input_pointer_move(ctx, (int16_t)e->motion.x, (int16_t)e->motion.y);
        if (p->mouse_down) {
            egui_input_touch(ctx, (int16_t)e->motion.x, (int16_t)e->motion.y, true);
        }
        *redraw = 1;
        break;
    case SDL_MOUSEBUTTONDOWN:
        if (e->button.button == SDL_BUTTON_LEFT) {
            p->mouse_down = true;
            egui_input_pointer_move(ctx, (int16_t)e->button.x, (int16_t)e->button.y);
            egui_input_touch(ctx, (int16_t)e->button.x, (int16_t)e->button.y, true);
            *redraw = 1;
        } else if (e->button.button == SDL_BUTTON_RIGHT) {
            egui_input_pointer_move(ctx, (int16_t)e->button.x, (int16_t)e->button.y);
            egui_input_context_menu(ctx, (int16_t)e->button.x, (int16_t)e->button.y);
            *redraw = 1;
        }
        break;
    case SDL_MOUSEBUTTONUP:
        if (e->button.button == SDL_BUTTON_LEFT) {
            p->mouse_down = false;
            egui_input_touch(ctx, (int16_t)e->button.x, (int16_t)e->button.y, false);
            egui_input_pointer_move(ctx, (int16_t)e->button.x, (int16_t)e->button.y);
            *redraw = 1;
        }
        break;
    case SDL_MOUSEWHEEL: {
        int mx = 0, my = 0;
        SDL_GetMouseState(&mx, &my);
        int dir = (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -1 : 1;
        int16_t dx = (int16_t)(e->wheel.x * dir * 36);
        int16_t dy = (int16_t)(-e->wheel.y * dir * 36);
        egui_input_wheel(ctx, (int16_t)mx, (int16_t)my, dx, dy);
        *redraw = 1;
        break;
    }
    case SDL_TEXTINPUT:
        egui_input_text(ctx, e->text.text);
        *redraw = 1;
        break;
    case SDL_TEXTEDITING:
        egui_input_set_composition_ex(ctx, e->edit.text, e->edit.start, e->edit.length);
        *redraw = 1;
        break;
#if SDL_VERSION_ATLEAST(2, 0, 22)
    case SDL_TEXTEDITING_EXT:
        egui_input_set_composition_ex(ctx, e->editExt.text, e->editExt.start, e->editExt.length);
        SDL_free(e->editExt.text);
        *redraw = 1;
        break;
#endif
    case SDL_KEYDOWN: {
        SDL_Keycode sym = e->key.keysym.sym;
        Uint16 mod = e->key.keysym.mod;
        uint8_t emods = sdl_to_egui_mods(mod);
        bool ctrl = (emods & EGUI_MOD_CTRL) != 0u;
        if (ctx->ime_comp[0] != '\0' && !ctrl && sdl_key_owned_by_ime(sym)) {
            break;
        }
        if (sym == SDLK_ESCAPE) {
            if (egui_msgbox_is_open(ctx) || egui_cmdpalette_is_open(ctx) ||
                egui_autocomplete_is_open(ctx) || egui_menu_is_open(ctx) ||
                egui_has_open_popup(ctx) || egui_popover_is_open(ctx) ||
                egui_modal_is_open(ctx) || egui_drawer_is_open(ctx)) {
                egui_input_key_mod(ctx, EGUI_KEY_ESCAPE, emods, true);
                *redraw = 1;
                break;
            }
            return 0;
        }
        if (ctrl && sym == SDLK_k) {
            if (!e->key.repeat) {
                egui_input_key_mod(ctx, EGUI_KEY_CMD_PALETTE, emods, true);
                *redraw = 1;
            }
            break;
        }
        if (ctrl && (sym == SDLK_b || sym == SDLK_n || sym == SDLK_f ||
                     sym == SDLK_i || sym == SDLK_SLASH)) {
            if (!e->key.repeat) {
                GuiKey gk = (sym == SDLK_b) ? (GuiKey)'b'
                            : (sym == SDLK_n) ? (GuiKey)'n'
                            : (sym == SDLK_f) ? (GuiKey)'f'
                            : (sym == SDLK_i) ? (GuiKey)'i'
                                              : (GuiKey)'/';
                egui_input_key_mod(ctx, gk, emods, true);
                *redraw = 1;
            }
            break;
        }
        if (sym == SDLK_F2 || (ctrl && sym == SDLK_d)) {
            if (p->on_toggle_theme) p->on_toggle_theme(p->theme_toggle_user);
            *redraw = 1;
            break;
        }
        if (sym == SDLK_F12 && !e->key.repeat) {
            uint8_t cur = egui_get_debug_flags(ctx);
            egui_set_debug_flags(
                ctx, cur ? EGUI_DEBUG_NONE
                         : (uint8_t)(EGUI_DEBUG_BOUNDS | EGUI_DEBUG_DIRTY | EGUI_DEBUG_HUD));
            *redraw = 1;
            break;
        }
        if (ctrl && sym == SDLK_a) {
            egui_input_key_mod(ctx, EGUI_KEY_SELECT_ALL, emods, true);
            *redraw = 1;
            break;
        }
        if (ctrl && sym == SDLK_z) {
            egui_input_key_mod(ctx, (emods & EGUI_MOD_SHIFT) ? EGUI_KEY_REDO : EGUI_KEY_UNDO,
                               emods, true);
            *redraw = 1;
            break;
        }
        if (ctrl && sym == SDLK_y) {
            egui_input_key_mod(ctx, EGUI_KEY_REDO, emods, true);
            *redraw = 1;
            break;
        }
        if (ctrl && sym == SDLK_c) {
            copy_input_selection(ctx);
            break;
        }
        if (ctrl && sym == SDLK_x) {
            if (copy_input_selection(ctx)) {
                egui_input_key_mod(ctx, EGUI_KEY_BACKSPACE, EGUI_MOD_NONE, true);
                *redraw = 1;
            }
            break;
        }
        if (ctrl && sym == SDLK_v) {
            if (focused_is_text_entry(ctx)) {
                char *clip = SDL_GetClipboardText();
                if (clip) {
                    egui_input_text(ctx, clip);
                    SDL_free(clip);
                    *redraw = 1;
                }
            }
            break;
        }
        if (sym == SDLK_TAB) {
            egui_input_key_mod(ctx, (mod & KMOD_SHIFT) ? EGUI_KEY_SHIFT_TAB : EGUI_KEY_TAB,
                               emods, true);
            *redraw = 1;
        } else if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
            if (!e->key.repeat) {
                egui_input_key_mod(ctx, EGUI_KEY_ENTER, emods, true);
                *redraw = 1;
            }
        } else if (sym == SDLK_SPACE && !focused_is_text_entry(ctx) &&
                   !egui_cmdpalette_is_open(ctx)) {
            if (!e->key.repeat) {
                egui_input_key_mod(ctx, EGUI_KEY_SPACE, emods, true);
                *redraw = 1;
            }
        } else if (sym == SDLK_BACKSPACE) {
            egui_input_key_mod(ctx, EGUI_KEY_BACKSPACE, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_DELETE) {
            egui_input_key_mod(ctx, EGUI_KEY_DELETE, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_LEFT) {
            egui_input_key_mod(ctx, EGUI_KEY_LEFT, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_RIGHT) {
            egui_input_key_mod(ctx, EGUI_KEY_RIGHT, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_UP) {
            egui_input_key_mod(ctx, EGUI_KEY_UP, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_DOWN) {
            egui_input_key_mod(ctx, EGUI_KEY_DOWN, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_HOME) {
            egui_input_key_mod(ctx, EGUI_KEY_HOME, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_END) {
            egui_input_key_mod(ctx, EGUI_KEY_END, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_PAGEUP) {
            egui_input_key_mod(ctx, EGUI_KEY_PAGE_UP, emods, true);
            *redraw = 1;
        } else if (sym == SDLK_PAGEDOWN) {
            egui_input_key_mod(ctx, EGUI_KEY_PAGE_DOWN, emods, true);
            *redraw = 1;
        }
        break;
    }
    case SDL_KEYUP: {
        SDL_Keycode sym = e->key.keysym.sym;
        uint8_t emods = sdl_to_egui_mods(e->key.keysym.mod);
        if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
            egui_input_key_mod(ctx, EGUI_KEY_ENTER, emods, false);
            *redraw = 1;
        } else if (sym == SDLK_SPACE && !focused_is_text_entry(ctx) &&
                   !egui_cmdpalette_is_open(ctx)) {
            egui_input_key_mod(ctx, EGUI_KEY_SPACE, emods, false);
            *redraw = 1;
        }
        break;
    }
    default:
        break;
    }
    return 1;
}

/** Extract the target SDL window ID from window-scoped SDL events (0 if global). */
static Uint32 event_window_id(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_WINDOWEVENT:
        return e->window.windowID;
    case SDL_MOUSEMOTION:
        return e->motion.windowID;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        return e->button.windowID;
    case SDL_MOUSEWHEEL:
        return e->wheel.windowID;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        return e->key.windowID;
    case SDL_TEXTINPUT:
        return e->text.windowID;
    case SDL_TEXTEDITING:
        return e->edit.windowID;
#if SDL_VERSION_ATLEAST(2, 0, 22)
    case SDL_TEXTEDITING_EXT:
        return e->editExt.windowID;
#endif
    case SDL_DROPFILE:
        return e->drop.windowID;
    default:
        return 0u;
    }
}

/** Tick UI animations/timers and tighten @p *wait_ms while active timers or drags run. */
static void port_poll_prepare(PcPort *p, GuiCtx *ctx, int *redraw,
                              uint32_t now, int *wait_ms)
{
    if (p->last_tick_ms == 0u) p->last_tick_ms = now;
    uint32_t dt = now - p->last_tick_ms;
    p->last_tick_ms = now;
    bool timer_active = ctx ? egui_tick(ctx, dt) : false;
    if ((timer_active || (ctx && ctx->sb_active_node != EGUI_NULL_IDX)) &&
        (*wait_ms <= 0 || *wait_ms > 30)) {
        *wait_ms = 30;
    }
    if (SDL_AtomicSet(&p->wake_pending, 0) != 0) *redraw = 1;
    if (ctx && ctx->has_dirty) *redraw = 1;
}

/** Make @p p the active destination for legacy global HAL flush calls. */
void pc_port_make_active(PcPort *p)
{
    g_active_port = p;
}

/** Render @p ctx into @p p (software tiles or GPU backend) and present the frame. */
void pc_port_render(PcPort *p, GuiCtx *ctx)
{
    if (!p || !ctx || p->closed) return;
    g_active_port = p;
    if (p->gpu) egui_set_render_backend(ctx, pc_gpu_backend(p->gpu));
    egui_render_frame(ctx, p->tiles);
    pc_port_present(p);
}

/** Return the OS window ID associated with @p p, or 0 if headless. */
uint32_t pc_port_window_id(const PcPort *p)
{
    return p ? p->win_id : 0u;
}

/** Return true if @p p is NULL or its window has received a close request. */
bool pc_port_is_closed(const PcPort *p)
{
    return !p || p->closed;
}

/** Advance UI state, drain SDL events for @p p, and synchronize cursor and IME state. */
int pc_port_poll(PcPort *p, GuiCtx *ctx, int *redraw, int wait_ms)
{
    if (!p || p->closed) return 0;
    g_active_port = p;
    uint32_t now = SDL_GetTicks();
    port_poll_prepare(p, ctx, redraw, now, &wait_ms);
    if (p->headless) return 1;

    SDL_Event e;
    int have = (*redraw || wait_ms <= 0) ? SDL_PollEvent(&e)
                                         : SDL_WaitEventTimeout(&e, wait_ms);
    while (have) {
        if (!handle_event(p, ctx, &e, redraw)) return 0;
        have = SDL_PollEvent(&e);
    }
    if (SDL_AtomicSet(&p->wake_pending, 0) != 0) *redraw = 1;
    if (ctx && ctx->has_dirty) *redraw = 1;
    sync_cursor(p, ctx);
    sync_ime(p, ctx);
    return 1;
}

/** Poll and route SDL events across @p count independent port/context pairs. */
int pc_port_poll_multi(PcPort * const *ports, GuiCtx * const *ctxs,
                       int *redraws, int count, int wait_ms)
{
    if (!ports || !ctxs || !redraws || count <= 0) return 0;

    uint32_t now = SDL_GetTicks();
    int eff_wait = wait_ms;
    int open_cnt = 0;
    int any_redraw = 0;
    bool all_headless = true;

    for (int i = 0; i < count; i++) {
        PcPort *p = ports[i];
        if (!p || p->closed) continue;
        open_cnt++;
        port_poll_prepare(p, ctxs[i], &redraws[i], now, &eff_wait);
        if (redraws[i]) any_redraw = 1;
        if (!p->headless) all_headless = false;
    }
    if (open_cnt == 0) return 0;
    if (all_headless) return open_cnt;

    SDL_Event e;
    int have = (any_redraw || eff_wait <= 0) ? SDL_PollEvent(&e)
                                             : SDL_WaitEventTimeout(&e, eff_wait);
    while (have) {
        if (e.type == SDL_QUIT) {
            for (int i = 0; i < count; i++) {
                if (ports[i]) ports[i]->closed = true;
            }
            return 0;
        }
        Uint32 wid = event_window_id(&e);
        bool dispatched = false;
        if (wid != 0u) {
            for (int i = 0; i < count; i++) {
                PcPort *p = ports[i];
                if (p && !p->closed && p->win_id == wid) {
                    g_active_port = p;
                    if (!handle_event(p, ctxs[i], &e, &redraws[i])) {
                        p->closed = true;
                    }
                    dispatched = true;
                    break;
                }
            }
        } else {
            for (int i = 0; i < count; i++) {
                PcPort *p = ports[i];
                if (!p || p->closed) continue;
                if (p->wake_event != 0u && p->wake_event != (Uint32)-1 &&
                    e.type == p->wake_event) {
                    redraws[i] = 1;
                }
            }
        }
        if (!dispatched) {
            if (e.type == SDL_DROPFILE && e.drop.file) {
                SDL_free(e.drop.file);
            }
#if SDL_VERSION_ATLEAST(2, 0, 22)
            else if (e.type == SDL_TEXTEDITING_EXT && e.editExt.text) {
                SDL_free(e.editExt.text);
            }
#endif
        }
        have = SDL_PollEvent(&e);
    }

    open_cnt = 0;
    bool any_focused = false;
    for (int i = 0; i < count; i++) {
        PcPort *p = ports[i];
        if (!p || p->closed) continue;
        open_cnt++;
        if (SDL_AtomicSet(&p->wake_pending, 0) != 0) redraws[i] = 1;
        if (ctxs[i] && ctxs[i]->has_dirty) redraws[i] = 1;
        sync_cursor(p, ctxs[i]);
        if (p->win && (SDL_GetWindowFlags(p->win) & SDL_WINDOW_INPUT_FOCUS)) {
            any_focused = true;
            sync_ime(p, ctxs[i]);
        }
    }
    if (!any_focused && g_global_text_input) {
        SDL_StopTextInput();
        g_global_text_input = false;
        if (g_global_text_owner) {
            g_global_text_owner->text_input_active = false;
            g_global_text_owner->has_ime_rect = false;
            g_global_text_owner = NULL;
        }
    }
    return open_cnt;
}

/** Legacy wrapper polling the default port instance. */
int pc_poll(GuiCtx *ctx, int *redraw, int wait_ms)
{
    return pc_port_poll(&g_default_port, ctx, redraw, wait_ms);
}

/** Upload the software surface pixels and present the SDL renderer frame. */
void pc_port_present(PcPort *p)
{
    if (!p || p->gpu || p->headless || !p->ren || !p->tex || !p->screen) return;
    g_active_port = p;
    SDL_UpdateTexture(p->tex, NULL, p->screen->pixels, p->screen->pitch);
    SDL_RenderClear(p->ren);
    SDL_RenderCopy(p->ren, p->tex, NULL, NULL);
    SDL_RenderPresent(p->ren);
}

/** Legacy wrapper presenting the default port frame. */
void pc_present(void)
{
    pc_port_present(&g_default_port);
}

/** Dump the software ARGB8888 surface pixels to a binary P6 PPM file at @p path. */
void pc_port_dump_ppm(const PcPort *p, const char *path)
{
    if (!p || !p->screen || !path) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", p->screen->w, p->screen->h);
    const uint8_t *base = (const uint8_t *)p->screen->pixels;
    for (int y = 0; y < p->screen->h; y++) {
        const uint8_t *row = base + (size_t)y * (size_t)p->screen->pitch;
        for (int x = 0; x < p->screen->w; x++) {
            uint32_t px = 0u;
            memcpy(&px, row + (size_t)x * sizeof(uint32_t), sizeof(px));
            fputc((int)((px >> 16) & 0xFFu), f);
            fputc((int)((px >> 8) & 0xFFu), f);
            fputc((int)(px & 0xFFu), f);
        }
    }
    fclose(f);
}

/** Legacy wrapper dumping the default port framebuffer to a PPM file. */
void pc_dump_ppm(const char *path)
{
    pc_port_dump_ppm(&g_default_port, path);
}

/** Clean up the legacy global default port instance. */
void pc_shutdown(void)
{
    port_cleanup_in_place(&g_default_port);
}
