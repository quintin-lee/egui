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
    const char *prompt;
    const char *attach_paths;
    const char *model;
    const char *effort;
    const char *sandbox;
    const char *cwd;
    uint32_t    variant;
    bool        mono_loaded;
    bool        structured_demo;
} PcWorkerSubmitOpts;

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

    /* Approval round-trip synchronization */
    SDL_mutex       *appr_mu;
    SDL_cond        *appr_cv;
    bool             appr_waiting;
    bool             appr_ready;
    uint32_t         appr_job_id;
    int32_t          appr_req_id;
    int              appr_decision;
    char             appr_feedback[256];
    bool             session_auto_approve;

    /* Pending submission staging (protected by req_mu) */
    uint32_t         pending_job_id;
    uint32_t         pending_variant;
    bool             pending_mono_loaded;
    bool             pending_structured_demo;
    char             pending_prompt[1024];
    char             pending_attach[512];
    char             pending_model[64];
    char             pending_effort[24];
    char             pending_sandbox[32];
    char             pending_cwd[256];
    char             backend_cmd[256];

    /* Worker-thread-private formatting buffers (zero malloc) */
    char             work_prompt[1024];
    char             work_attach[512];
    char             work_model[64];
    char             work_effort[24];
    char             work_sandbox[32];
    char             work_cwd[256];
    bool             work_structured_demo;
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

/* Extended submit with model/effort/sandbox/cwd/structured_demo options. */
uint32_t pc_worker_submit_ex(PcWorker *w, const PcWorkerSubmitOpts *opts);

/* Resolves an interactive approval request (`decision`: 0=reject, 1=approve, 2=session). */
void pc_worker_respond_approval(PcWorker *w, uint32_t job_id, int32_t req_id,
                                int decision, const char *feedback);

/* Resets session-level auto-approval state (e.g. when switching sessions). */
void pc_worker_reset_session_approval(PcWorker *w);

/* Requests cancellation of any pending/running job. */
void pc_worker_cancel(PcWorker *w);

/* Returns true if a job is pending or currently executing on the worker thread. */
bool pc_worker_is_busy(PcWorker *w);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_PC_WORKER_H */
