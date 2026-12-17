/*
 * port_pc_gpu.h - optional OpenGL 3.3 SDF 2D GPU render backend for eGUI.
 */
#ifndef EGUI_PORT_PC_GPU_H
#define EGUI_PORT_PC_GPU_H

#include "egui/egui.h"
#include <SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PcGpuCtx PcGpuCtx;

/** Create an OpenGL 3.3 SDF 2D render context attached to @p win (NULL if GL init fails). */
PcGpuCtx *pc_gpu_create(SDL_Window *win);
/** Release all OpenGL textures, buffers, shader programs, and GL context owned by @p gpu. */
void pc_gpu_destroy(PcGpuCtx *gpu);
/** Return the GuiRenderBackend vtable wired to @p gpu for egui_set_render_backend(). */
const GuiRenderBackend *pc_gpu_backend(PcGpuCtx *gpu);
/** Update the physical drawable dimensions tracked by @p gpu after a window resize. */
void pc_gpu_resize(PcGpuCtx *gpu, int phys_w, int phys_h);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_PORT_PC_GPU_H */
