/*
 * pc_worker.h - Real background SDL2 thread worker bridge for the PC workbench.
 * Streams tool execution and Markdown deltas over GuiWorkerQueue + pc_wake().
 */
#ifndef EGUI_PC_WORKER_H
#define EGUI_PC_WORKER_H

#include "egui/async.h"

#include <SDL.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC_WORKER_QUEUE_CAP 128u

typedef struct {
    GuiWorkerEvent   slots[PC_WORKER_QUEUE_CAP];
    GuiWorkerQueue   queue;
    GuiCancelToken   cancel;
    egui_atomic_u32  active_job_id;
    SDL_Thread      *thread;
    SDL_mutex       *req_mu;
    SDL_cond        *req_cv;
    bool             running;
    bool             has_pending;
    bool             busy;
    uint32_t         next_job_id;
    uint32_t         step_delay_ms;

    /* Pending submission staging (protected by req_mu) */
    uint32_t         pending_job_id;
    uint32_t         pending_variant;
    bool             pending_mono_loaded;
    char             pending_prompt[512];
    char             pending_attach[256];
    char             backend_cmd[256];

    /* Worker-thread-private formatting buffers (zero malloc) */
    char             work_prompt[512];
    char             work_attach[256];
    char             work_backend_cmd[256];
    char             work_tool_title[96];
    char             work_tool_output[384];
    char             work_reply_md[2048];
} PcWorker;

/* Initializes synchronization primitives, ring queue, and starts worker thread. */
bool pc_worker_init(PcWorker *w, GuiWakeFn wake_cb, void *wake_user, uint32_t step_delay_ms);

/* Configures an optional POSIX shell command executed per prompt (streams stdout). */
void pc_worker_set_backend_cmd(PcWorker *w, const char *cmd);

/* Signals stop, cancels active work, joins worker thread, and frees OS primitives. */
void pc_worker_shutdown(PcWorker *w);

/* Enqueues a prompt job (preempts any prior active job) and returns new job_id. */
uint32_t pc_worker_submit(PcWorker *w, const char *prompt, const char *attach_path,
                          uint32_t variant, bool mono_loaded);

/* Requests cancellation of any pending/running job. */
void pc_worker_cancel(PcWorker *w);

/* Returns true if a job is pending or currently executing on the worker thread. */
bool pc_worker_is_busy(PcWorker *w);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_PC_WORKER_H */
