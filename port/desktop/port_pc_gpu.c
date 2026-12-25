/*
 * port_pc_gpu.c - OpenGL 3.3 Core 2D SDF GPU render backend for eGUI.
 *
 * Renders rounded rectangles, anti-aliased borders, soft box shadows,
 * cached FreeType glyph atlas text, and images in batched GPU draw calls.
 */
#include "port_pc_gpu.h"

#ifdef EGUI_HAVE_GL

#include <SDL_opengl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GPU_ATLAS_W 1024
#define GPU_ATLAS_H 1024
#define GPU_GLYPH_CAP 2048u
#define GPU_IMG_CAP 32u
#define GPU_MAX_VERTS 4096u

typedef struct {
    float x, y;
    float u, v;
    float cx, cy, hw, hh;
    float rad, bw, mode, extra;
    float r, g, b, a;
    float br, bg, bb, ba;
} GpuVert;

typedef struct {
    uint64_t key;
    float u0, v0, u1, v1;
    uint16_t w, h;
    bool valid;
} GpuGlyphEntry;

typedef struct {
    const void *pixels;
    uint64_t hash;
    uint16_t w, h;
    uint8_t fmt;
    uint32_t last_used;
    GLuint tex;
} GpuImgEntry;

struct PcGpuCtx {
    SDL_Window *win;
    SDL_GLContext gl;
    GLuint prog;
    GLuint vao;
    GLuint vbo;
    GLuint atlas_tex;
    GLint u_screen;
    GLint u_tex;

    int phys_w;
    int phys_h;
    uint16_t scale_q8;

    int shelf_x;
    int shelf_y;
    int shelf_h;
    GpuGlyphEntry glyphs[GPU_GLYPH_CAP];
    GpuImgEntry imgs[GPU_IMG_CAP];
    uint32_t use_seq;

    GpuVert verts[GPU_MAX_VERTS];
    uint32_t vert_count;
    GuiRect cur_clip;
    GLuint cur_tex;

    GuiRenderBackend backend;

    /* GL 3.3 function pointers loaded via SDL_GL_GetProcAddress */
    PFNGLCREATESHADERPROC glCreateShader;
    PFNGLSHADERSOURCEPROC glShaderSource;
    PFNGLCOMPILESHADERPROC glCompileShader;
    PFNGLGETSHADERIVPROC glGetShaderiv;
    PFNGLGETSHADERINFOLOGPROC glGetShaderInfoLog;
    PFNGLDELETESHADERPROC glDeleteShader;
    PFNGLCREATEPROGRAMPROC glCreateProgram;
    PFNGLATTACHSHADERPROC glAttachShader;
    PFNGLLINKPROGRAMPROC glLinkProgram;
    PFNGLGETPROGRAMIVPROC glGetProgramiv;
    PFNGLGETPROGRAMINFOLOGPROC glGetProgramInfoLog;
    PFNGLUSEPROGRAMPROC glUseProgram;
    PFNGLDELETEPROGRAMPROC glDeleteProgram;
    PFNGLGETUNIFORMLOCATIONPROC glGetUniformLocation;
    PFNGLUNIFORM2FPROC glUniform2f;
    PFNGLUNIFORM1IPROC glUniform1i;
    PFNGLGENVERTEXARRAYSPROC glGenVertexArrays;
    PFNGLBINDVERTEXARRAYPROC glBindVertexArray;
    PFNGLDELETEVERTEXARRAYSPROC glDeleteVertexArrays;
    PFNGLGENBUFFERSPROC glGenBuffers;
    PFNGLBINDBUFFERPROC glBindBuffer;
    PFNGLBUFFERDATAPROC glBufferData;
    PFNGLBUFFERSUBDATAPROC glBufferSubData;
    PFNGLDELETEBUFFERSPROC glDeleteBuffers;
    PFNGLENABLEVERTEXATTRIBARRAYPROC glEnableVertexAttribArray;
    PFNGLVERTEXATTRIBPOINTERPROC glVertexAttribPointer;
    PFNGLACTIVETEXTUREPROC glActiveTexture;
};

static const char *k_vs_src = "#version 330 core\n"
                              "layout(location=0) in vec2 a_pos;\n"
                              "layout(location=1) in vec2 a_uv;\n"
                              "layout(location=2) in vec4 a_box;\n"
                              "layout(location=3) in vec4 a_meta;\n"
                              "layout(location=4) in vec4 a_fill;\n"
                              "layout(location=5) in vec4 a_border;\n"
                              "uniform vec2 u_screen;\n"
                              "out vec2 v_pos;\n"
                              "out vec2 v_uv;\n"
                              "out vec4 v_box;\n"
                              "out vec4 v_meta;\n"
                              "out vec4 v_fill;\n"
                              "out vec4 v_border;\n"
                              "void main() {\n"
                              "    vec2 ndc = (a_pos / u_screen) * 2.0 - 1.0;\n"
                              "    ndc.y = -ndc.y;\n"
                              "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
                              "    v_pos = a_pos;\n"
                              "    v_uv = a_uv;\n"
                              "    v_box = a_box;\n"
                              "    v_meta = a_meta;\n"
                              "    v_fill = a_fill;\n"
                              "    v_border = a_border;\n"
                              "}\n";

static const char *k_fs_src = "#version 330 core\n"
                              "in vec2 v_pos;\n"
                              "in vec2 v_uv;\n"
                              "in vec4 v_box;\n"
                              "in vec4 v_meta;\n"
                              "in vec4 v_fill;\n"
                              "in vec4 v_border;\n"
                              "uniform sampler2D u_tex;\n"
                              "out vec4 o_color;\n"
                              "float sdRoundBox(vec2 p, vec2 b, float r) {\n"
                              "    vec2 q = abs(p) - b + r;\n"
                              "    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
                              "}\n"
                              "float sdSegment(vec2 p, vec2 a, vec2 b) {\n"
                              "    vec2 pa = p - a, ba = b - a;\n"
                              "    float denom = dot(ba, ba);\n"
                              "    float h = (denom > 1e-6) ? clamp(dot(pa, ba) / denom, 0.0, 1.0) "
                              ": 0.0;\n"
                              "    return length(pa - ba * h);\n"
                              "}\n"
                              "void main() {\n"
                              "    int mode = int(v_meta.z + 0.5);\n"
                              "    if (mode == 0) {\n"
                              "        float d = sdRoundBox(v_pos - v_box.xy, v_box.zw, "
                              "v_meta.x);\n"
                              "        float outer_a = 1.0 - smoothstep(-0.5, 0.5, d);\n"
                              "        if (outer_a <= 0.001) discard;\n"
                              "        vec4 col = v_fill;\n"
                              "        if (v_meta.y > 0.0) {\n"
                              "            float di = d + v_meta.y;\n"
                              "            float fill_mask = 1.0 - smoothstep(-0.5, 0.5, di);\n"
                              "            col = mix(v_border, v_fill, fill_mask);\n"
                              "        }\n"
                              "        col.a *= outer_a;\n"
                              "        o_color = col;\n"
                              "    } else if (mode == 1) {\n"
                              "        float d = sdRoundBox(v_pos - v_box.xy, v_box.zw, "
                              "v_meta.x);\n"
                              "        float sp = max(v_meta.w, 1.0);\n"
                              "        float t = clamp(1.0 - max(d, 0.0) / sp, 0.0, 1.0);\n"
                              "        float a = v_fill.a * t * t;\n"
                              "        if (a <= 0.001) discard;\n"
                              "        o_color = vec4(v_fill.rgb, a);\n"
                              "    } else if (mode == 2) {\n"
                              "        float cov = texture(u_tex, v_uv).r;\n"
                              "        float lum = dot(v_fill.rgb, vec3(0.299, 0.587, 0.114));\n"
                              "        float c = max(cov, 0.0);\n"
                              "        if (c <= 0.001) discard;\n"
                              "        float adj = mix(pow(c, 1.15), sqrt(c), lum);\n"
                              "        float a = v_fill.a * adj;\n"
                              "        if (a <= 0.001) discard;\n"
                              "        o_color = vec4(v_fill.rgb, a);\n"
                              "    } else if (mode == 4) {\n"
                              "        float d = sdSegment(v_pos, v_box.xy, v_box.zw) - v_meta.x;\n"
                              "        float a = v_fill.a * (1.0 - smoothstep(-0.5, 0.5, d));\n"
                              "        if (a <= 0.001) discard;\n"
                              "        o_color = vec4(v_fill.rgb, a);\n"
                              "    } else {\n"
                              "        vec4 tex = texture(u_tex, v_uv);\n"
                              "        o_color = vec4(tex.rgb * v_fill.rgb, tex.a * v_fill.a);\n"
                              "    }\n"
                              "}\n";

/** Dynamically resolve all required OpenGL 3.3 function pointers via SDL_GL_GetProcAddress. */
static bool load_gl_procs(PcGpuCtx *g)
{
#define LOAD_GL(type, name)                       \
    do {                                          \
        void *sym = SDL_GL_GetProcAddress(#name); \
        if (!sym) return false;                   \
        memcpy(&g->name, &sym, sizeof(sym));      \
    } while (0)

    LOAD_GL(PFNGLCREATESHADERPROC, glCreateShader);
    LOAD_GL(PFNGLSHADERSOURCEPROC, glShaderSource);
    LOAD_GL(PFNGLCOMPILESHADERPROC, glCompileShader);
    LOAD_GL(PFNGLGETSHADERIVPROC, glGetShaderiv);
    LOAD_GL(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog);
    LOAD_GL(PFNGLDELETESHADERPROC, glDeleteShader);
    LOAD_GL(PFNGLCREATEPROGRAMPROC, glCreateProgram);
    LOAD_GL(PFNGLATTACHSHADERPROC, glAttachShader);
    LOAD_GL(PFNGLLINKPROGRAMPROC, glLinkProgram);
    LOAD_GL(PFNGLGETPROGRAMIVPROC, glGetProgramiv);
    LOAD_GL(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog);
    LOAD_GL(PFNGLUSEPROGRAMPROC, glUseProgram);
    LOAD_GL(PFNGLDELETEPROGRAMPROC, glDeleteProgram);
    LOAD_GL(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation);
    LOAD_GL(PFNGLUNIFORM2FPROC, glUniform2f);
    LOAD_GL(PFNGLUNIFORM1IPROC, glUniform1i);
    LOAD_GL(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays);
    LOAD_GL(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray);
    LOAD_GL(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays);
    LOAD_GL(PFNGLGENBUFFERSPROC, glGenBuffers);
    LOAD_GL(PFNGLBINDBUFFERPROC, glBindBuffer);
    LOAD_GL(PFNGLBUFFERDATAPROC, glBufferData);
    LOAD_GL(PFNGLBUFFERSUBDATAPROC, glBufferSubData);
    LOAD_GL(PFNGLDELETEBUFFERSPROC, glDeleteBuffers);
    LOAD_GL(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray);
    LOAD_GL(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer);
    LOAD_GL(PFNGLACTIVETEXTUREPROC, glActiveTexture);
#undef LOAD_GL
    return true;
}

/** Compile a GLSL shader stage and log diagnostics to stderr on failure. */
static GLuint compile_shader(PcGpuCtx *g, GLenum kind, const char *src)
{
    GLuint sh = g->glCreateShader(kind);
    g->glShaderSource(sh, 1, &src, NULL);
    g->glCompileShader(sh);
    GLint ok = 0;
    g->glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        g->glGetShaderInfoLog(sh, (GLsizei)sizeof(log), NULL, log);
        fprintf(stderr, "pc_gpu shader error: %s\n", log);
        g->glDeleteShader(sh);
        return 0u;
    }
    return sh;
}

/** Unpack a packed 32-bit ARGB GuiColor into normalized RGBA float[4] shader attributes. */
static void unpack_color(GuiColor c, float out[4])
{
    out[0] = (float)((c >> 16) & 0xFFu) / 255.0f;
    out[1] = (float)((c >> 8) & 0xFFu) / 255.0f;
    out[2] = (float)(c & 0xFFu) / 255.0f;
    out[3] = (float)((c >> 24) & 0xFFu) / 255.0f;
}

/** Upload accumulated vertex quads and draw the current scissor/texture batch. */
static void gpu_flush(PcGpuCtx *g)
{
    if (g->vert_count == 0u) return;

    int x1 = (int)g->cur_clip.x1;
    int y1 = (int)g->cur_clip.y1;
    int x2 = (int)g->cur_clip.x2;
    int y2 = (int)g->cur_clip.y2;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= g->phys_w) x2 = g->phys_w - 1;
    if (y2 >= g->phys_h) y2 = g->phys_h - 1;
    if (x2 < x1 || y2 < y1) {
        g->vert_count = 0u;
        return;
    }
    int sw = x2 - x1 + 1;
    int sh = y2 - y1 + 1;
    int sy = g->phys_h - (y1 + sh);

    g->glUseProgram(g->prog);
    g->glUniform2f(g->u_screen, (float)g->phys_w, (float)g->phys_h);
    g->glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g->cur_tex ? g->cur_tex : g->atlas_tex);
    g->glUniform1i(g->u_tex, 0);

    glScissor(x1, sy, sw, sh);

    g->glBindVertexArray(g->vao);
    g->glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    g->glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(GPU_MAX_VERTS * sizeof(GpuVert)), NULL,
                    GL_STREAM_DRAW);
    g->glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(g->vert_count * sizeof(GpuVert)), g->verts);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g->vert_count);
    g->vert_count = 0u;
}

/** Return true when two screen-space clip rectangles match exactly. */
static bool rect_eq(GuiRect a, GuiRect b)
{
    return a.x1 == b.x1 && a.y1 == b.y1 && a.x2 == b.x2 && a.y2 == b.y2;
}

/** Saturate an int32 pixel coordinate to the int16 GuiRect domain. */
static int16_t gpu_clamp16(int32_t v)
{
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

/** Scale a logical GuiRect by Q8.8 DPI factor into physical framebuffer pixels. */
static GuiRect scale_rect_phys(const PcGpuCtx *g, GuiRect r)
{
    int32_t s = (int32_t)g->scale_q8;
    if (s <= 256) return r;
    int32_t x1 = ((int32_t)r.x1 * s + 128) >> 8;
    int32_t y1 = ((int32_t)r.y1 * s + 128) >> 8;
    int32_t x2 = (((int32_t)(r.x2 + 1) * s + 128) >> 8) - 1;
    int32_t y2 = (((int32_t)(r.y2 + 1) * s + 128) >> 8) - 1;
    return (GuiRect){gpu_clamp16(x1), gpu_clamp16(y1), gpu_clamp16(x2), gpu_clamp16(y2)};
}

/** Scale a logical GuiRect to floating-point physical coordinates (avoids int16 overflow). */
static void scale_rect_phys_f(const PcGpuCtx *g, GuiRect r, float *x1, float *y1, float *x2,
                              float *y2)
{
    float s = (float)g->scale_q8 / 256.0f;
    *x1 = (float)r.x1 * s;
    *y1 = (float)r.y1 * s;
    *x2 = (float)((int32_t)r.x2 + 1) * s;
    *y2 = (float)((int32_t)r.y2 + 1) * s;
}

/** Scale a single logical pixel dimension by the active Q8.8 DPI scale. */
static float scale_dim_f(const PcGpuCtx *g, int16_t v)
{
    return (float)v * ((float)g->scale_q8 / 256.0f);
}

/** Flush on clip/texture/capacity change and append a 6-vertex quad to the batch. */
static void push_quad(PcGpuCtx *g, GuiRect clip_phys, GLuint tex, float x1, float y1, float x2,
                      float y2, float u0, float v0, float u1, float v1, float cx, float cy,
                      float hw, float hh, float rad, float bw, float mode, float extra,
                      const float fill[4], const float border[4])
{
    if (clip_phys.x1 > clip_phys.x2 || clip_phys.y1 > clip_phys.y2) return;
    if (g->vert_count > 0u &&
        (!rect_eq(clip_phys, g->cur_clip) || (tex != 0u && tex != g->cur_tex) ||
         g->vert_count + 6u > GPU_MAX_VERTS)) {
        gpu_flush(g);
    }
    g->cur_clip = clip_phys;
    if (tex != 0u) g->cur_tex = tex;

    GpuVert *v = &g->verts[g->vert_count];
    GpuVert tpl = {0.0f,    0.0f,    0.0f,      0.0f,      cx,        cy,       hw,
                   hh,      rad,     bw,        mode,      extra,     fill[0],  fill[1],
                   fill[2], fill[3], border[0], border[1], border[2], border[3]};
    for (int i = 0; i < 6; i++)
        v[i] = tpl;
    v[0].x = x1;
    v[0].y = y1;
    v[0].u = u0;
    v[0].v = v0;
    v[1].x = x2;
    v[1].y = y1;
    v[1].u = u1;
    v[1].v = v0;
    v[2].x = x2;
    v[2].y = y2;
    v[2].u = u1;
    v[2].v = v1;
    v[3].x = x1;
    v[3].y = y1;
    v[3].u = u0;
    v[3].v = v0;
    v[4].x = x2;
    v[4].y = y2;
    v[4].u = u1;
    v[4].v = v1;
    v[5].x = x1;
    v[5].y = y2;
    v[5].u = u0;
    v[5].v = v1;
    g->vert_count += 6u;
}

/** GuiRenderBackend::begin_frame: bind GL context, configure viewport/blend, clear buffer. */
static void gpu_begin_frame(void *user, int16_t log_w, int16_t log_h, uint16_t scale_q8)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    (void)log_w;
    (void)log_h;
    if (g->gl && g->win) {
        if (SDL_GL_MakeCurrent(g->win, g->gl) != 0) return;
    }
    g->scale_q8 = (scale_q8 > 256u) ? scale_q8 : 256u;
    SDL_GL_GetDrawableSize(g->win, &g->phys_w, &g->phys_h);
    if (g->phys_w < 1) g->phys_w = 1;
    if (g->phys_h < 1) g->phys_h = 1;
    glViewport(0, 0, g->phys_w, g->phys_h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, g->phys_w, g->phys_h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    g->vert_count = 0u;
    g->cur_clip = (GuiRect){0, 0, (int16_t)(g->phys_w - 1), (int16_t)(g->phys_h - 1)};
    g->cur_tex = g->atlas_tex;
}

/** GuiRenderBackend::end_frame: flush pending quads, disable scissor, swap window buffers. */
static void gpu_end_frame(void *user)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    gpu_flush(g);
    glDisable(GL_SCISSOR_TEST);
    SDL_GL_SwapWindow(g->win);
}

/** Emit an SDF rounded-rectangle quad (shader mode 0) with optional fill and border. */
static void gpu_draw_rrect(void *user, GuiRect clip, GuiRect box, int16_t radius, GuiColor fill_c,
                           bool draw_fill, int16_t border_w, GuiColor border_c)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    GuiRect pc = scale_rect_phys(g, clip);
    float x1, y1, x2, y2;
    scale_rect_phys_f(g, box, &x1, &y1, &x2, &y2);
    float hw = (x2 - x1) * 0.5f, hh = (y2 - y1) * 0.5f;
    float cx = x1 + hw, cy = y1 + hh;
    float rad = scale_dim_f(g, radius);
    float bw = scale_dim_f(g, border_w);
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    float fc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float bc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (draw_fill) unpack_color(fill_c, fc);
    if (border_w > 0) {
        unpack_color(border_c, bc);
        if (!draw_fill) {
            fc[0] = bc[0];
            fc[1] = bc[1];
            fc[2] = bc[2];
            fc[3] = 0.0f;
        }
    }
    push_quad(g, pc, 0u, x1 - 1.0f, y1 - 1.0f, x2 + 1.0f, y2 + 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, cx, cy,
              hw, hh, rad, bw, 0.0f, 0.0f, fc, bc);
}

/** Emit a soft drop-shadow SDF quad (shader mode 1) based on elevation level 0..3. */
static void gpu_draw_shadow(void *user, GuiRect clip, GuiRect box, uint8_t radius,
                            uint8_t elevation)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    static const int16_t k_spread[4] = {0, 6, 12, 20};
    static const int16_t k_dy[4] = {0, 2, 4, 8};
    static const float k_alpha[4] = {0.0f, 0.11f, 0.17f, 0.22f};
    uint8_t el = (elevation > 3u) ? 3u : elevation;
    if (el == 0u) return;

    GuiRect pc = scale_rect_phys(g, clip);
    float sp = scale_dim_f(g, k_spread[el]);
    float dy = scale_dim_f(g, k_dy[el]);
    float rad = scale_dim_f(g, (int16_t)radius);
    float x1, y1, x2, y2;
    scale_rect_phys_f(g, box, &x1, &y1, &x2, &y2);
    y1 += dy;
    y2 += dy;
    float hw = (x2 - x1) * 0.5f, hh = (y2 - y1) * 0.5f;
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    float cx = x1 + hw, cy = y1 + hh;
    float fc[4] = {0.0f, 0.0f, 0.0f, k_alpha[el]};
    float bc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    push_quad(g, pc, 0u, x1 - sp, y1 - sp, x2 + sp, y2 + sp, 0.0f, 0.0f, 0.0f, 0.0f, cx, cy, hw, hh,
              rad, 0.0f, 1.0f, sp, fc, bc);
}

static void gpu_flush(PcGpuCtx *g);

/** Look up or shelf-pack an 8-bit glyph bitmap into the R8 GPU atlas, resetting if full. */
static const GpuGlyphEntry *atlas_get_glyph(PcGpuCtx *g, uint64_t key, uint16_t w, uint16_t h,
                                            const uint8_t *alpha)
{
    if (!g || !alpha || w == 0u || h == 0u || (int)w + 1 > GPU_ATLAS_W ||
        (int)h + 1 > GPU_ATLAS_H) {
        return NULL;
    }
    uint32_t mask = GPU_GLYPH_CAP - 1u;
    uint32_t idx = (uint32_t)((key * 11400714819323198485ull) >> 53) & mask;
    GpuGlyphEntry *target = NULL;
    for (uint32_t probe = 0u; probe < GPU_GLYPH_CAP; probe++) {
        GpuGlyphEntry *e = &g->glyphs[(idx + probe) & mask];
        if (!e->valid) {
            target = e;
            break;
        }
        if (e->key == key) return e;
    }
    if (!target) {
        /* Hash table is full: flush pending quads before resetting the glyph cache. */
        gpu_flush(g);
        memset(g->glyphs, 0, sizeof(g->glyphs));
        g->shelf_x = 0;
        g->shelf_y = 0;
        g->shelf_h = 0;
        target = &g->glyphs[idx];
    }
    if (g->shelf_x + (int)w + 1 > GPU_ATLAS_W) {
        g->shelf_x = 0;
        g->shelf_y += g->shelf_h + 1;
        g->shelf_h = 0;
    }
    if (g->shelf_y + (int)h + 1 > GPU_ATLAS_H) {
        /* Atlas is full: flush pending vertices using old UVs before clearing. */
        gpu_flush(g);
        memset(g->glyphs, 0, sizeof(g->glyphs));
        g->shelf_x = 0;
        g->shelf_y = 0;
        g->shelf_h = 0;
        target = &g->glyphs[idx];
    }
    int gx = g->shelf_x;
    int gy = g->shelf_y;
    g->shelf_x += (int)w + 1;
    if ((int)h > g->shelf_h) g->shelf_h = (int)h;

    glBindTexture(GL_TEXTURE_2D, g->atlas_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, gx, gy, (GLsizei)w, (GLsizei)h, GL_RED, GL_UNSIGNED_BYTE,
                    alpha);
    target->key = key;
    target->w = w;
    target->h = h;
    target->u0 = (float)gx / (float)GPU_ATLAS_W;
    target->v0 = (float)gy / (float)GPU_ATLAS_H;
    target->u1 = (float)(gx + (int)w) / (float)GPU_ATLAS_W;
    target->v1 = (float)(gy + (int)h) / (float)GPU_ATLAS_H;
    target->valid = true;
    return target;
}

/** GuiRenderBackend::draw_glyph: upload/fetch atlas glyph and queue an A8 quad (mode 2). */
static void gpu_draw_glyph(void *user, GuiRect clip, int16_t x, int16_t y, uint16_t w, uint16_t h,
                           const uint8_t *alpha, uint64_t glyph_key, GuiColor color)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    if (!alpha || w == 0u || h == 0u) return;
    const GpuGlyphEntry *ge = atlas_get_glyph(g, glyph_key, w, h, alpha);
    if (!ge) return;
    float fc[4];
    float bc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    unpack_color(color, fc);
    push_quad(g, clip, g->atlas_tex, (float)x, (float)y, (float)x + (float)w, (float)y + (float)h,
              ge->u0, ge->v0, ge->u1, ge->v1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, fc,
              bc);
}

/** Compute FNV-1a hash of image pixel bytes to detect in-place edits or pointer reuse. */
static uint64_t img_pixel_hash(const GuiImage *img)
{
    uint64_t h = 14695981039346656037ull;
    if (!img || !img->pixels || img->w == 0u || img->h == 0u) return h;
    size_t bpp = (img->format == EGUI_IMG_ARGB8888) ? 4u : (img->format == EGUI_IMG_A8 ? 1u : 2u);
    size_t bytes = (size_t)img->w * (size_t)img->h * bpp;
    const uint8_t *p = (const uint8_t *)img->pixels;
    for (size_t i = 0u; i < bytes; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

/** Look up or LRU-upload a GuiImage texture in the small GPU texture cache. */
static GLuint get_image_tex(PcGpuCtx *g, const GuiImage *img)
{
    uint64_t phash = img_pixel_hash(img);
    GpuImgEntry *empty = NULL;
    GpuImgEntry *stale = NULL;
    GpuImgEntry *lru = &g->imgs[0];
    for (uint8_t i = 0u; i < GPU_IMG_CAP; i++) {
        GpuImgEntry *e = &g->imgs[i];
        if (e->tex && e->pixels == img->pixels && e->w == img->w && e->h == img->h &&
            e->fmt == img->format) {
            if (e->hash == phash) {
                e->last_used = ++g->use_seq;
                return e->tex;
            }
            stale = e;
            break;
        }
        if (!e->tex && !empty) {
            empty = e;
        } else if (e->tex && e->last_used < lru->last_used) {
            lru = e;
        }
    }
    if (stale) {
        gpu_flush(g);
        glBindTexture(GL_TEXTURE_2D, stale->tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (img->format == EGUI_IMG_ARGB8888) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)img->w, (GLsizei)img->h, GL_BGRA,
                            GL_UNSIGNED_BYTE, img->pixels);
        } else if (img->format == EGUI_IMG_A8) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)img->w, (GLsizei)img->h, GL_RED,
                            GL_UNSIGNED_BYTE, img->pixels);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)img->w, (GLsizei)img->h, GL_RGB,
                            GL_UNSIGNED_SHORT_5_6_5, img->pixels);
        }
        stale->hash = phash;
        stale->last_used = ++g->use_seq;
        return stale->tex;
    }
    GpuImgEntry *slot = empty ? empty : lru;
    if (slot->tex) {
        /* Flush queued quads referencing the soon-to-be-deleted texture. */
        gpu_flush(g);
        if (g->cur_tex == slot->tex) g->cur_tex = g->atlas_tex;
        glDeleteTextures(1, &slot->tex);
        slot->tex = 0u;
    }
    glGenTextures(1, &slot->tex);
    glBindTexture(GL_TEXTURE_2D, slot->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (img->format == EGUI_IMG_ARGB8888) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)img->w, (GLsizei)img->h, 0, GL_BGRA,
                     GL_UNSIGNED_BYTE, img->pixels);
    } else if (img->format == EGUI_IMG_A8) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, (GLsizei)img->w, (GLsizei)img->h, 0, GL_RED,
                     GL_UNSIGNED_BYTE, img->pixels);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, (GLsizei)img->w, (GLsizei)img->h, 0, GL_RGB,
                     GL_UNSIGNED_SHORT_5_6_5, img->pixels);
    }
    slot->pixels = img->pixels;
    slot->hash = phash;
    slot->w = img->w;
    slot->h = img->h;
    slot->fmt = img->format;
    slot->last_used = ++g->use_seq;
    return slot->tex;
}

/** GuiRenderBackend::draw_image: bind cached texture and emit an image or A8-tinted quad. */
static void gpu_draw_image(void *user, GuiRect clip, int16_t x, int16_t y, const GuiImage *img,
                           GuiColor tint)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    if (!img || !img->pixels || img->w == 0u || img->h == 0u) return;
    GLuint tex = get_image_tex(g, img);
    GuiRect pc = scale_rect_phys(g, clip);
    float dx1, dy1, dx2, dy2;
    scale_rect_phys_f(g,
                      (GuiRect){x, y, gpu_clamp16((int32_t)x + (int32_t)img->w - 1),
                                gpu_clamp16((int32_t)y + (int32_t)img->h - 1)},
                      &dx1, &dy1, &dx2, &dy2);
    float fc[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float bc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float mode = (img->format == EGUI_IMG_A8) ? 2.0f : 3.0f;
    if (img->format == EGUI_IMG_A8) unpack_color(tint, fc);
    push_quad(g, pc, tex, dx1, dy1, dx2, dy2, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
              0.0f, mode, 0.0f, fc, bc);
}

/** GuiRenderBackend::draw_line: emit axis-aligned rect or capsule-SDF diagonal segment. */
static void gpu_draw_line(void *user, GuiRect clip, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                          int16_t thickness, GuiColor color)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    GuiRect pc = scale_rect_phys(g, clip);
    float s = (float)g->scale_q8 / 256.0f;
    float fx0 = ((float)x0 + 0.5f) * s, fy0 = ((float)y0 + 0.5f) * s;
    float fx1 = ((float)x1 + 0.5f) * s, fy1 = ((float)y1 + 0.5f) * s;
    float dx = fx1 - fx0, dy = fy1 - fy0;
    float len = sqrtf(dx * dx + dy * dy);
    float th = (float)thickness * s;
    if (th < 1.0f) th = 1.0f;
    float fc[4], bc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    unpack_color(color, fc);
    if (len < 0.001f) {
        float r = th * 0.5f;
        push_quad(g, pc, 0u, fx0 - r - 1.0f, fy0 - r - 1.0f, fx0 + r + 1.0f, fy0 + r + 1.0f, 0.0f,
                  0.0f, 0.0f, 0.0f, fx0, fy0, r, r, r, 0.0f, 0.0f, 0.0f, fc, bc);
        return;
    }
    /* Axis-aligned lines use crisp single SDF rect; diagonals step small disks. */
    if (fabsf(dx) < 0.01f || fabsf(dy) < 0.01f) {
        float lx1 = (fx0 < fx1 ? fx0 : fx1) - th * 0.5f;
        float ly1 = (fy0 < fy1 ? fy0 : fy1) - th * 0.5f;
        float lx2 = (fx0 > fx1 ? fx0 : fx1) + th * 0.5f;
        float ly2 = (fy0 > fy1 ? fy0 : fy1) + th * 0.5f;
        float hw = (lx2 - lx1) * 0.5f, hh = (ly2 - ly1) * 0.5f;
        push_quad(g, pc, 0u, lx1 - 1.0f, ly1 - 1.0f, lx2 + 1.0f, ly2 + 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                  lx1 + hw, ly1 + hh, hw, hh, 0.0f, 0.0f, 0.0f, 0.0f, fc, bc);
        return;
    }
    float r = th * 0.5f;
    float min_x = fx0 < fx1 ? fx0 : fx1;
    float min_y = fy0 < fy1 ? fy0 : fy1;
    float max_x = fx0 > fx1 ? fx0 : fx1;
    float max_y = fy0 > fy1 ? fy0 : fy1;
    push_quad(g, pc, 0u, min_x - r - 1.5f, min_y - r - 1.5f, max_x + r + 1.5f, max_y + r + 1.5f,
              0.0f, 0.0f, 0.0f, 0.0f, fx0, fy0, fx1, fy1, r, 0.0f, 4.0f, 0.0f, fc, bc);
}

/** GuiRenderBackend::draw_circle: render a filled or stroked circle via SDF rounded rect. */
static void gpu_draw_circle(void *user, GuiRect clip, int16_t cx, int16_t cy, int16_t radius,
                            GuiColor color, bool filled)
{
    PcGpuCtx *g = (PcGpuCtx *)user;
    GuiRect pc = scale_rect_phys(g, clip);
    float s = (float)g->scale_q8 / 256.0f;
    float fcx = ((float)cx + 0.5f) * s, fcy = ((float)cy + 0.5f) * s;
    float fr = (float)radius * s;
    if (fr < 0.5f) fr = 0.5f;
    float fc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float bc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (filled) {
        unpack_color(color, fc);
    } else {
        unpack_color(color, bc);
        fc[0] = bc[0];
        fc[1] = bc[1];
        fc[2] = bc[2];
        fc[3] = 0.0f;
    }
    push_quad(g, pc, 0u, fcx - fr - 1.0f, fcy - fr - 1.0f, fcx + fr + 1.0f, fcy + fr + 1.0f, 0.0f,
              0.0f, 0.0f, 0.0f, fcx, fcy, fr, fr, fr, filled ? 0.0f : s, 0.0f, 0.0f, fc, bc);
}

/** Initialize OpenGL 3.3 context, shaders, VAO/VBO, glyph atlas, and backend vtable. */
PcGpuCtx *pc_gpu_create(SDL_Window *win)
{
    if (!win) return NULL;
    SDL_GLContext gl = SDL_GL_CreateContext(win);
    if (!gl) return NULL;
    SDL_GL_MakeCurrent(win, gl);
    SDL_GL_SetSwapInterval(1);

    PcGpuCtx *g = (PcGpuCtx *)calloc(1u, sizeof(PcGpuCtx));
    if (!g) {
        SDL_GL_DeleteContext(gl);
        return NULL;
    }
    g->win = win;
    g->gl = gl;
    g->scale_q8 = 256u;
    if (!load_gl_procs(g)) {
        pc_gpu_destroy(g);
        return NULL;
    }

    GLuint vs = compile_shader(g, GL_VERTEX_SHADER, k_vs_src);
    GLuint fs = compile_shader(g, GL_FRAGMENT_SHADER, k_fs_src);
    if (!vs || !fs) {
        if (vs) g->glDeleteShader(vs);
        if (fs) g->glDeleteShader(fs);
        pc_gpu_destroy(g);
        return NULL;
    }
    g->prog = g->glCreateProgram();
    g->glAttachShader(g->prog, vs);
    g->glAttachShader(g->prog, fs);
    g->glLinkProgram(g->prog);
    g->glDeleteShader(vs);
    g->glDeleteShader(fs);
    GLint linked = 0;
    g->glGetProgramiv(g->prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        pc_gpu_destroy(g);
        return NULL;
    }
    g->u_screen = g->glGetUniformLocation(g->prog, "u_screen");
    g->u_tex = g->glGetUniformLocation(g->prog, "u_tex");

    g->glGenVertexArrays(1, &g->vao);
    g->glBindVertexArray(g->vao);
    g->glGenBuffers(1, &g->vbo);
    g->glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    g->glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(GPU_MAX_VERTS * sizeof(GpuVert)), NULL,
                    GL_STREAM_DRAW);

    GLsizei stride = (GLsizei)sizeof(GpuVert);
    g->glEnableVertexAttribArray(0);
    g->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride,
                             (const void *)(uintptr_t)offsetof(GpuVert, x));
    g->glEnableVertexAttribArray(1);
    g->glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride,
                             (const void *)(uintptr_t)offsetof(GpuVert, u));
    g->glEnableVertexAttribArray(2);
    g->glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride,
                             (const void *)(uintptr_t)offsetof(GpuVert, cx));
    g->glEnableVertexAttribArray(3);
    g->glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride,
                             (const void *)(uintptr_t)offsetof(GpuVert, rad));
    g->glEnableVertexAttribArray(4);
    g->glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride,
                             (const void *)(uintptr_t)offsetof(GpuVert, r));
    g->glEnableVertexAttribArray(5);
    g->glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride,
                             (const void *)(uintptr_t)offsetof(GpuVert, br));

    glGenTextures(1, &g->atlas_tex);
    glBindTexture(GL_TEXTURE_2D, g->atlas_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, GPU_ATLAS_W, GPU_ATLAS_H, 0, GL_RED, GL_UNSIGNED_BYTE,
                 NULL);

    SDL_GL_GetDrawableSize(win, &g->phys_w, &g->phys_h);
    g->backend.user = g;
    g->backend.begin_frame = gpu_begin_frame;
    g->backend.end_frame = gpu_end_frame;
    g->backend.draw_rrect = gpu_draw_rrect;
    g->backend.draw_shadow = gpu_draw_shadow;
    g->backend.draw_glyph = gpu_draw_glyph;
    g->backend.draw_image = gpu_draw_image;
    g->backend.draw_line = gpu_draw_line;
    g->backend.draw_circle = gpu_draw_circle;
    return g;
}

/** Destroy GL textures, buffers, shader program, and free PcGpuCtx. */
void pc_gpu_destroy(PcGpuCtx *g)
{
    if (!g) return;
    if (g->gl) {
        SDL_GL_MakeCurrent(g->win, g->gl);
        for (uint8_t i = 0u; i < GPU_IMG_CAP; i++) {
            if (g->imgs[i].tex) glDeleteTextures(1, &g->imgs[i].tex);
        }
        if (g->atlas_tex) glDeleteTextures(1, &g->atlas_tex);
        if (g->vbo && g->glDeleteBuffers) g->glDeleteBuffers(1, &g->vbo);
        if (g->vao && g->glDeleteVertexArrays) g->glDeleteVertexArrays(1, &g->vao);
        if (g->prog && g->glDeleteProgram) g->glDeleteProgram(g->prog);
        SDL_GL_DeleteContext(g->gl);
    }
    free(g);
}

/** Return the GuiRenderBackend callback table for @p g (or NULL). */
const GuiRenderBackend *pc_gpu_backend(PcGpuCtx *g)
{
    return g ? &g->backend : NULL;
}

/** Update cached physical drawable width and height on window resize. */
void pc_gpu_resize(PcGpuCtx *g, int phys_w, int phys_h)
{
    if (!g) return;
    g->phys_w = phys_w > 0 ? phys_w : 1;
    g->phys_h = phys_h > 0 ? phys_h : 1;
}

#else /* !EGUI_HAVE_GL */

PcGpuCtx *pc_gpu_create(SDL_Window *win)
{
    (void)win;
    return NULL;
}

void pc_gpu_destroy(PcGpuCtx *gpu)
{
    (void)gpu;
}

const GuiRenderBackend *pc_gpu_backend(PcGpuCtx *gpu)
{
    (void)gpu;
    return NULL;
}

void pc_gpu_resize(PcGpuCtx *gpu, int phys_w, int phys_h)
{
    (void)gpu;
    (void)phys_w;
    (void)phys_h;
}

#endif /* EGUI_HAVE_GL */
