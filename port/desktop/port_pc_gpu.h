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

PcGpuCtx *pc_gpu_create(SDL_Window *win);
void pc_gpu_destroy(PcGpuCtx *gpu);
const GuiRenderBackend *pc_gpu_backend(PcGpuCtx *gpu);
void pc_gpu_resize(PcGpuCtx *gpu, int phys_w, int phys_h);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_PORT_PC_GPU_H */
