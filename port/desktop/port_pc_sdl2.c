/*
 * port_pc_sdl2.c - native PC desktop SDL2 backend for eGUI (EGUI_DESKTOP=1).
 */
#include "egui/egui.h"
#include "pc_port.h"
#include "port_pc_gpu.h"

#include <SDL.h>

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

typedef struct {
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
    PcGpuCtx *gpu;
    int use_gpu;
    uint32_t last_tick_ms;
    Uint32 wake_event;
    SDL_atomic_t wake_pending;
    PcDropFileFn on_drop_file;
    void *drop_file_user;
} PcPort;

static PcPort g_pc;

__attribute__((weak)) void egui_pc_toggle_theme(void);
void egui_pc_toggle_theme(void) { }

static int alloc_tiles(int w)
{
    if (w <= g_pc.tile_cap_w && g_pc.tiles[0] && g_pc.tiles[1]) return 0;
    size_t count = (size_t)w * EGUI_TILE_H;
    GuiColor *t0 = (GuiColor *)realloc(g_pc.tiles[0], count * sizeof(GuiColor));
    if (!t0) return -1;
    g_pc.tiles[0] = t0;
    GuiColor *t1 = (GuiColor *)realloc(g_pc.tiles[1], count * sizeof(GuiColor));
    if (!t1) return -1;
    g_pc.tiles[1] = t1;
    g_pc.tile_cap_w = w;
    return 0;
}

static int create_backing(int w, int h)
{
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (alloc_tiles(w) != 0) return -1;

    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) {
        fprintf(stderr, "pc_sdl2: surface error: %s\n", SDL_GetError());
        return -1;
    }
    if (g_pc.screen) SDL_FreeSurface(g_pc.screen);
    g_pc.screen = surf;

    if (!g_pc.headless && g_pc.ren) {
        SDL_Texture *tex = SDL_CreateTexture(g_pc.ren, SDL_PIXELFORMAT_ARGB8888,
                                             SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!tex) {
            fprintf(stderr, "pc_sdl2: texture error: %s\n", SDL_GetError());
            return -1;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
        if (g_pc.tex) SDL_DestroyTexture(g_pc.tex);
        g_pc.tex = tex;
    }
    g_pc.width = w;
    g_pc.height = h;
    return 0;
}

static void pc_flush(const GuiRect *area, const GuiColor *pixels)
{
    if (!g_pc.screen || !pixels || area->x2 < area->x1 || area->y2 < area->y1) return;
    int w = g_pc.screen->w, h = g_pc.screen->h;
    int32_t span = (int32_t)(area->x2 - area->x1 + 1);
    uint8_t *base = (uint8_t *)g_pc.screen->pixels;
    for (int16_t y = area->y1; y <= area->y2 && y < h; y++) {
        if (y >= 0 && area->x1 < w) {
            int16_t x1 = area->x1 < 0 ? 0 : area->x1;
            int16_t x2 = area->x2 >= w ? (int16_t)(w - 1) : area->x2;
            if (x1 <= x2) {
                uint32_t *dst = (uint32_t *)(base + (int32_t)y * g_pc.screen->pitch) + x1;
                memcpy(dst, pixels + (x1 - area->x1), (size_t)(x2 - x1 + 1) * sizeof(GuiColor));
            }
        }
        pixels += span;
    }
}

static uint16_t compute_scale_q8(int win_w, int out_w)
{
    if (win_w <= 0 || out_w <= win_w) return 256u;
    uint32_t sq = ((uint32_t)out_w * 256u + (uint32_t)(win_w / 2)) / (uint32_t)win_w;
    if (sq < 256u) sq = 256u;
    if (sq > 768u) sq = 768u;
    return (uint16_t)sq;
}

int pc_init(const PcPortConfig *cfg)
{
    memset(&g_pc, 0, sizeof(g_pc));
    SDL_AtomicSet(&g_pc.wake_pending, 0);
    int w = (cfg && cfg->width > 0) ? cfg->width : 960;
    int h = (cfg && cfg->height > 0) ? cfg->height : 640;
    int mw = (cfg && cfg->min_width > 0) ? cfg->min_width : 480;
    int mh = (cfg && cfg->min_height > 0) ? cfg->min_height : 320;
    const char *title = (cfg && cfg->title) ? cfg->title : "eGUI Desktop";
    g_pc.headless = (cfg && cfg->headless) ? 1 : 0;
    g_pc.borderless = (cfg && cfg->borderless) ? 1 : 0;
    g_pc.use_gpu = (cfg && cfg->use_gpu && !g_pc.headless) ? 1 : 0;
    g_pc.win_w = w;
    g_pc.win_h = h;
    g_pc.dpi_scale_q8 = 256u;

    if (g_pc.headless) {
        const char *env_scale = getenv("EGUI_DPI_SCALE");
        if (env_scale && env_scale[0]) {
            double sc = atof(env_scale);
            if (sc >= 1.0 && sc <= 3.0) {
                g_pc.dpi_scale_q8 = (uint16_t)(sc * 256.0 + 0.5);
            }
        }
        int bw = (int)(((int32_t)w * (int32_t)g_pc.dpi_scale_q8 + 128) >> 8);
        int bh = (int)(((int32_t)h * (int32_t)g_pc.dpi_scale_q8 + 128) >> 8);
        return create_backing(bw, bh);
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "pc_sdl2: %s\n", SDL_GetError());
        return -1;
    }
    g_pc.wake_event = SDL_RegisterEvents(1);
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);

    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (g_pc.borderless) flags |= SDL_WINDOW_BORDERLESS;
    if (g_pc.use_gpu) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        flags |= SDL_WINDOW_OPENGL;
    }
    g_pc.win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                w, h, flags);
    if (!g_pc.win) {
        fprintf(stderr, "pc_sdl2: %s\n", SDL_GetError());
        return -1;
    }
    SDL_SetWindowMinimumSize(g_pc.win, mw, mh);

    if (g_pc.use_gpu) {
        g_pc.gpu = pc_gpu_create(g_pc.win);
        if (g_pc.gpu) {
            int real_w = w, real_h = h, out_w = w, out_h = h;
            SDL_GetWindowSize(g_pc.win, &real_w, &real_h);
            SDL_GL_GetDrawableSize(g_pc.win, &out_w, &out_h);
            g_pc.win_w = real_w;
            g_pc.win_h = real_h;
            g_pc.width = out_w > 0 ? out_w : real_w;
            g_pc.height = out_h > 0 ? out_h : real_h;
            g_pc.dpi_scale_q8 = compute_scale_q8(real_w, g_pc.width);
            pc_gpu_resize(g_pc.gpu, g_pc.width, g_pc.height);
            goto init_cursors;
        }
        g_pc.use_gpu = 0;
        SDL_DestroyWindow(g_pc.win);
        flags &= ~(Uint32)SDL_WINDOW_OPENGL;
        g_pc.win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                    w, h, flags);
        if (!g_pc.win) return -1;
        SDL_SetWindowMinimumSize(g_pc.win, mw, mh);
    }

    g_pc.ren = SDL_CreateRenderer(g_pc.win, -1,
                                  SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_pc.ren) {
        g_pc.ren = SDL_CreateRenderer(g_pc.win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!g_pc.ren) {
        fprintf(stderr, "pc_sdl2: %s\n", SDL_GetError());
        return -1;
    }

    int real_w = w, real_h = h;
    SDL_GetWindowSize(g_pc.win, &real_w, &real_h);
    int out_w = real_w, out_h = real_h;
    SDL_GetRendererOutputSize(g_pc.ren, &out_w, &out_h);
    if (out_w < 1) out_w = real_w;
    if (out_h < 1) out_h = real_h;
    g_pc.win_w = real_w;
    g_pc.win_h = real_h;
    g_pc.dpi_scale_q8 = compute_scale_q8(real_w, out_w);
    if (create_backing(out_w, out_h) != 0) return -1;

init_cursors:
    g_pc.cur_default = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
    g_pc.cur_pointer = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND);
    g_pc.cur_text = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_IBEAM);
    g_pc.cur_resize_h = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEWE);
    g_pc.cur_resize_v = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENS);
    g_pc.cur_grab = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
    g_pc.cur_not_allowed = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NO);
    g_pc.active_cursor = EGUI_CURSOR_DEFAULT;
    return 0;
}

GuiHal pc_hal(void)
{
    GuiHal hal;
    hal.screen_w = (int16_t)(g_pc.win_w > 0 ? g_pc.win_w : g_pc.width);
    hal.screen_h = (int16_t)(g_pc.win_h > 0 ? g_pc.win_h : g_pc.height);
    hal.flush_cb = pc_flush;
    hal.fill_rect_cb = NULL;
    return hal;
}

uint16_t pc_dpi_scale_q8(void)
{
    return (g_pc.dpi_scale_q8 > 256u) ? g_pc.dpi_scale_q8 : 256u;
}

static SDL_HitTestResult SDLCALL pc_hit_test(SDL_Window *win, const SDL_Point *pt, void *data)
{
    (void)win;
    (void)data;
    if (!g_pc.borderless || !g_pc.hit_ctx) return SDL_HITTEST_NORMAL;
    int ww = g_pc.win_w, wh = g_pc.win_h;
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
        GuiIdx hit = egui_hit_test(g_pc.hit_ctx, (int16_t)pt->x, (int16_t)pt->y);
        if (hit == EGUI_NULL_IDX ||
            g_pc.hit_ctx->nodes[hit].tag == TAG_BOX ||
            g_pc.hit_ctx->nodes[hit].tag == TAG_LABEL) {
            return SDL_HITTEST_DRAGGABLE;
        }
    }
    return SDL_HITTEST_NORMAL;
}

void pc_sync_dpi(GuiCtx *ctx, EguiFtEngine *ft)
{
    g_pc.ft_eng = ft;
    g_pc.hit_ctx = ctx;
    if (g_pc.win && g_pc.borderless) {
        SDL_SetWindowHitTest(g_pc.win, pc_hit_test, NULL);
    }
    uint16_t s = pc_dpi_scale_q8();
    if (ft) egui_ft_set_dpi_scale(ft, s);
    if (ctx) {
        egui_set_dpi_scale(ctx, s);
        if (g_pc.gpu) egui_set_render_backend(ctx, pc_gpu_backend(g_pc.gpu));
    }
}

void pc_window_minimize(void)
{
    if (!g_pc.headless && g_pc.win) SDL_MinimizeWindow(g_pc.win);
}

void pc_window_toggle_max(void)
{
    if (g_pc.headless || !g_pc.win) return;
    if (g_pc.maximized) {
        SDL_RestoreWindow(g_pc.win);
        g_pc.maximized = 0;
    } else {
        SDL_MaximizeWindow(g_pc.win);
        g_pc.maximized = 1;
    }
}

#if defined(__linux__) || defined(__APPLE__)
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
        close(pfd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            (void)dup2(devnull, STDERR_FILENO);
            close(devnull);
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

bool pc_open_file_dialog(const char *title, char *out_path, size_t cap)
{
    if (!out_path || cap == 0u || g_pc.headless) return false;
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

GuiColor **pc_tile_bufs(void)
{
    return g_pc.tiles;
}

int pc_resize_surface(GuiCtx *ctx, int w, int h)
{
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    g_pc.win_w = w;
    g_pc.win_h = h;
    int out_w = w, out_h = h;
    if (g_pc.gpu) {
        SDL_GL_GetDrawableSize(g_pc.win, &out_w, &out_h);
        if (out_w < 1) out_w = w;
        if (out_h < 1) out_h = h;
        g_pc.width = out_w;
        g_pc.height = out_h;
        g_pc.dpi_scale_q8 = compute_scale_q8(w, out_w);
        pc_gpu_resize(g_pc.gpu, out_w, out_h);
    } else if (!g_pc.headless && g_pc.ren) {
        SDL_GetRendererOutputSize(g_pc.ren, &out_w, &out_h);
        if (out_w < 1) out_w = w;
        if (out_h < 1) out_h = h;
        g_pc.dpi_scale_q8 = compute_scale_q8(w, out_w);
        if (out_w != g_pc.width || out_h != g_pc.height) {
            if (create_backing(out_w, out_h) != 0) return -1;
        }
    } else {
        out_w = (int)(((int32_t)w * (int32_t)pc_dpi_scale_q8() + 128) >> 8);
        out_h = (int)(((int32_t)h * (int32_t)pc_dpi_scale_q8() + 128) >> 8);
        if (out_w != g_pc.width || out_h != g_pc.height) {
            if (create_backing(out_w, out_h) != 0) return -1;
        }
    }
    if (g_pc.ft_eng) egui_ft_set_dpi_scale(g_pc.ft_eng, pc_dpi_scale_q8());
    if (ctx) {
        egui_set_dpi_scale(ctx, pc_dpi_scale_q8());
        egui_resize(ctx, (int16_t)w, (int16_t)h);
    }
    return 0;
}

static void sync_cursor(const GuiCtx *ctx)
{
    if (g_pc.headless) return;
    GuiCursor c = egui_get_cursor(ctx);
    if (c == g_pc.active_cursor) return;
    g_pc.active_cursor = c;
    SDL_Cursor *sc = g_pc.cur_default;
    switch (c) {
    case EGUI_CURSOR_POINTER:     if (g_pc.cur_pointer) sc = g_pc.cur_pointer; break;
    case EGUI_CURSOR_TEXT:        if (g_pc.cur_text) sc = g_pc.cur_text; break;
    case EGUI_CURSOR_RESIZE_H:    if (g_pc.cur_resize_h) sc = g_pc.cur_resize_h; break;
    case EGUI_CURSOR_RESIZE_V:    if (g_pc.cur_resize_v) sc = g_pc.cur_resize_v; break;
    case EGUI_CURSOR_GRAB:        if (g_pc.cur_grab) sc = g_pc.cur_grab; break;
    case EGUI_CURSOR_NOT_ALLOWED: if (g_pc.cur_not_allowed) sc = g_pc.cur_not_allowed; break;
    default: break;
    }
    if (sc) SDL_SetCursor(sc);
}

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

static void sync_ime(const GuiCtx *ctx)
{
    if (g_pc.headless) return;
    bool want_input = focused_is_text_entry(ctx) || egui_cmdpalette_is_open(ctx);
    if (want_input) {
        if (!g_pc.text_input_active) {
            SDL_StartTextInput();
            g_pc.text_input_active = true;
        }
        GuiRect r;
        if (egui_input_get_ime_rect(ctx, &r)) {
            SDL_Rect sr = { r.x1, r.y1, r.x2 - r.x1 + 1, r.y2 - r.y1 + 1 };
            SDL_SetTextInputRect(&sr);
        }
    } else if (g_pc.text_input_active) {
        SDL_StopTextInput();
        g_pc.text_input_active = false;
    }
}

static void copy_input_selection(const GuiCtx *ctx)
{
    if (!ctx || ctx->focused_node == EGUI_NULL_IDX ||
        ctx->focused_node >= ctx->node_count ||
        (ctx->nodes[ctx->focused_node].reserved & EGUI_NODE_FREE)) {
        return;
    }
    uint8_t tag = ctx->nodes[ctx->focused_node].tag;
    uint16_t a = 0, b = 0;
    const char *src = NULL;
    if (tag == TAG_INPUT) {
        if (!egui_input_get_selection(ctx, ctx->focused_node, &a, &b) || a >= b) return;
        GuiIdx slot_idx = ctx->nodes[ctx->focused_node].input_slot;
        if (slot_idx >= EGUI_MAX_INPUTS || !ctx->inputs[slot_idx].buf) return;
        src = ctx->inputs[slot_idx].buf;
    } else if (tag == TAG_TEXTAREA) {
        if (!egui_textarea_get_selection(ctx, ctx->focused_node, &a, &b) || a >= b) return;
        src = egui_textarea_get_text(ctx, ctx->focused_node);
        if (!src) return;
    } else if (tag == TAG_RICHTEXT) {
        uint32_t ra = 0u, rb = 0u;
        if (!egui_richtext_get_selection(ctx, ctx->focused_node, &ra, &rb) || ra >= rb) return;
        uint32_t span_len = rb - ra;
        uint16_t cap = (span_len >= 65534u) ? 65535u : (uint16_t)(span_len + 1u);
        char *rt_tmp = (char *)malloc((size_t)cap);
        if (!rt_tmp) return;
        if (egui_richtext_copy_selection(ctx, ctx->focused_node, rt_tmp, cap) > 0u) {
            SDL_SetClipboardText(rt_tmp);
        }
        free(rt_tmp);
        return;
    } else if (tag == TAG_DOCVIEW) {
        uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
        if (!egui_docview_get_selection(ctx, ctx->focused_node, &sb, &so, &eb, &eo)) return;
        uint32_t cap = 65536u;
        char *dv_tmp = (char *)malloc((size_t)cap);
        if (!dv_tmp) return;
        if (egui_docview_copy_selection(ctx, ctx->focused_node, dv_tmp, cap) > 0u) {
            SDL_SetClipboardText(dv_tmp);
        }
        free(dv_tmp);
        return;
    } else {
        return;
    }
    size_t len = (size_t)(b - a);
    char *tmp = (char *)malloc(len + 1);
    if (!tmp) return;
    memcpy(tmp, src + a, len);
    tmp[len] = '\0';
    SDL_SetClipboardText(tmp);
    free(tmp);
}

static uint8_t sdl_to_egui_mods(Uint16 mod)
{
    uint8_t m = EGUI_MOD_NONE;
    if (mod & KMOD_SHIFT) m = (uint8_t)(m | EGUI_MOD_SHIFT);
    if (mod & KMOD_CTRL)  m = (uint8_t)(m | EGUI_MOD_CTRL);
    if (mod & KMOD_ALT)   m = (uint8_t)(m | EGUI_MOD_ALT);
    if (mod & KMOD_GUI)   m = (uint8_t)(m | EGUI_MOD_META);
    return m;
}

void pc_wake(void)
{
    if (!SDL_AtomicCAS(&g_pc.wake_pending, 0, 1)) return;
    if (!g_pc.headless && g_pc.wake_event != 0u && g_pc.wake_event != (Uint32)-1) {
        SDL_Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = g_pc.wake_event;
        (void)SDL_PushEvent(&ev);
    }
}

void pc_set_drop_file_cb(PcDropFileFn cb, void *user)
{
    g_pc.on_drop_file = cb;
    g_pc.drop_file_user = user;
}

void pc_set_clipboard_text(const char *utf8)
{
    if (!g_pc.headless && utf8) SDL_SetClipboardText(utf8);
}

static int handle_event(GuiCtx *ctx, const SDL_Event *e, int *redraw)
{
    if (g_pc.wake_event != 0u && g_pc.wake_event != (Uint32)-1 &&
        e->type == g_pc.wake_event) {
        *redraw = 1;
        return 1;
    }
    switch (e->type) {
    case SDL_QUIT:
        return 0;
    case SDL_DROPFILE:
        if (g_pc.on_drop_file && e->drop.file) {
            g_pc.on_drop_file(e->drop.file, g_pc.drop_file_user);
        }
        SDL_free(e->drop.file);
        *redraw = 1;
        break;
    case SDL_WINDOWEVENT:
        if (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            pc_resize_surface(ctx, e->window.data1, e->window.data2);
            *redraw = 1;
        } else if (e->window.event == SDL_WINDOWEVENT_EXPOSED) {
            *redraw = 1;
        } else if (e->window.event == SDL_WINDOWEVENT_LEAVE) {
            egui_input_pointer_leave(ctx);
            *redraw = 1;
        }
        break;
    case SDL_MOUSEMOTION:
        egui_input_pointer_move(ctx, (int16_t)e->motion.x, (int16_t)e->motion.y);
        if (g_pc.mouse_down) {
            egui_input_touch(ctx, (int16_t)e->motion.x, (int16_t)e->motion.y, true);
        }
        *redraw = 1;
        break;
    case SDL_MOUSEBUTTONDOWN:
        if (e->button.button == SDL_BUTTON_LEFT) {
            g_pc.mouse_down = true;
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
            g_pc.mouse_down = false;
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
        egui_input_set_composition(ctx, e->edit.text);
        *redraw = 1;
        break;
    case SDL_KEYDOWN: {
        SDL_Keycode sym = e->key.keysym.sym;
        Uint16 mod = e->key.keysym.mod;
        uint8_t emods = sdl_to_egui_mods(mod);
        bool ctrl = (emods & EGUI_MOD_CTRL) != 0u;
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
        if (ctrl && (sym == SDLK_b || sym == SDLK_n || sym == SDLK_SLASH)) {
            if (!e->key.repeat) {
                GuiKey gk = (sym == SDLK_b) ? (GuiKey)'b'
                            : (sym == SDLK_n) ? (GuiKey)'n' : (GuiKey)'/';
                egui_input_key_mod(ctx, gk, emods, true);
                *redraw = 1;
            }
            break;
        }
        if (sym == SDLK_F2 || (ctrl && sym == SDLK_d)) {
            egui_pc_toggle_theme();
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
            copy_input_selection(ctx);
            egui_input_key_mod(ctx, EGUI_KEY_BACKSPACE, emods, true);
            *redraw = 1;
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

int pc_poll(GuiCtx *ctx, int *redraw, int wait_ms)
{
    uint32_t now = SDL_GetTicks();
    if (g_pc.last_tick_ms == 0u) g_pc.last_tick_ms = now;
    uint32_t dt = now - g_pc.last_tick_ms;
    g_pc.last_tick_ms = now;
    bool timer_active = egui_tick(ctx, dt);
    if ((timer_active || ctx->sb_active_node != EGUI_NULL_IDX) &&
        (wait_ms <= 0 || wait_ms > 30)) {
        wait_ms = 30;
    }

    if (SDL_AtomicSet(&g_pc.wake_pending, 0) != 0) *redraw = 1;
    if (ctx->has_dirty) *redraw = 1;
    if (g_pc.headless) return 1;

    SDL_Event e;
    int have = 0;
    if (*redraw || wait_ms <= 0) {
        have = SDL_PollEvent(&e);
    } else {
        have = SDL_WaitEventTimeout(&e, wait_ms);
    }
    while (have) {
        if (!handle_event(ctx, &e, redraw)) return 0;
        have = SDL_PollEvent(&e);
    }
    if (SDL_AtomicSet(&g_pc.wake_pending, 0) != 0) *redraw = 1;
    if (ctx->has_dirty) *redraw = 1;
    sync_cursor(ctx);
    sync_ime(ctx);
    return 1;
}

void pc_present(void)
{
    if (g_pc.gpu || g_pc.headless || !g_pc.ren || !g_pc.tex || !g_pc.screen) return;
    SDL_UpdateTexture(g_pc.tex, NULL, g_pc.screen->pixels, g_pc.screen->pitch);
    SDL_RenderClear(g_pc.ren);
    SDL_RenderCopy(g_pc.ren, g_pc.tex, NULL, NULL);
    SDL_RenderPresent(g_pc.ren);
}

void pc_dump_ppm(const char *path)
{
    if (!g_pc.screen || !path) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", g_pc.screen->w, g_pc.screen->h);
    const uint8_t *base = (const uint8_t *)g_pc.screen->pixels;
    for (int y = 0; y < g_pc.screen->h; y++) {
        const uint32_t *row = (const uint32_t *)(base + (size_t)y * (size_t)g_pc.screen->pitch);
        for (int x = 0; x < g_pc.screen->w; x++) {
            uint32_t px = row[x];
            fputc((int)((px >> 16) & 0xFFu), f);
            fputc((int)((px >> 8) & 0xFFu), f);
            fputc((int)(px & 0xFFu), f);
        }
    }
    fclose(f);
}

void pc_shutdown(void)
{
    if (g_pc.cur_default) SDL_FreeCursor(g_pc.cur_default);
    if (g_pc.cur_pointer) SDL_FreeCursor(g_pc.cur_pointer);
    if (g_pc.cur_text) SDL_FreeCursor(g_pc.cur_text);
    if (g_pc.cur_resize_h) SDL_FreeCursor(g_pc.cur_resize_h);
    if (g_pc.cur_resize_v) SDL_FreeCursor(g_pc.cur_resize_v);
    if (g_pc.cur_grab) SDL_FreeCursor(g_pc.cur_grab);
    if (g_pc.cur_not_allowed) SDL_FreeCursor(g_pc.cur_not_allowed);
    if (g_pc.gpu) pc_gpu_destroy(g_pc.gpu);
    if (g_pc.screen) SDL_FreeSurface(g_pc.screen);
    if (g_pc.tex) SDL_DestroyTexture(g_pc.tex);
    if (g_pc.ren) SDL_DestroyRenderer(g_pc.ren);
    if (g_pc.win) SDL_DestroyWindow(g_pc.win);
    free(g_pc.tiles[0]);
    free(g_pc.tiles[1]);
    if (!g_pc.headless) SDL_Quit();
    memset(&g_pc, 0, sizeof(g_pc));
}
