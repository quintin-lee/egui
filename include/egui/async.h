/*
 * egui_async.h - Zero-malloc C11 lock-free SPSC worker event ring queue and
 *                cancellation token for bridging background threads to eGUI.
 *
 * Designed for both MCU RTOS tasks and PC desktop threads (paired with
 * pc_wake() or HAL wake callbacks). Uses only caller-owned fixed storage
 * and C11 acquire/release atomics.
 */
#ifndef EGUI_ASYNC_H
#define EGUI_ASYNC_H

#include "egui/egui_config.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
#include <atomic>
typedef std::atomic<uint32_t> egui_atomic_u32;
extern "C" {
#else
#include <stdatomic.h>
typedef _Atomic uint32_t egui_atomic_u32;
#endif

#ifndef EGUI_WORKER_CHUNK_CAP
#define EGUI_WORKER_CHUNK_CAP 120u
#endif

#ifdef __cplusplus
static_assert(EGUI_WORKER_CHUNK_CAP >= 5u && EGUI_WORKER_CHUNK_CAP <= 65536u, "EGUI_WORKER_CHUNK_"
                                                                              "CAP must be in [5, "
                                                                              "65536]");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(EGUI_WORKER_CHUNK_CAP >= 5u && EGUI_WORKER_CHUNK_CAP <= 65536u, "EGUI_WORKER_CHUNK_"
                                                                               "CAP must be in [5, "
                                                                               "65536]");
#endif

typedef enum {
    EGUI_WORKER_EV_NONE = 0,
    EGUI_WORKER_EV_TOOL_START = 1,
    EGUI_WORKER_EV_TOOL_OUTPUT = 2,
    EGUI_WORKER_EV_TEXT_DELTA = 3,
    EGUI_WORKER_EV_STATUS = 4,
    EGUI_WORKER_EV_DONE = 5,
    EGUI_WORKER_EV_CANCELLED = 6,
    EGUI_WORKER_EV_ERROR = 7,
    EGUI_WORKER_EV_THINKING = 8,
    EGUI_WORKER_EV_APPROVAL_REQ = 9,
    EGUI_WORKER_EV_USAGE = 10,
    EGUI_WORKER_EV_DIFF = 11,
    EGUI_WORKER_EV_PLAN = 12,
} GuiWorkerEventKind;

typedef struct {
    uint32_t job_id;
    uint8_t kind;
    uint8_t flags;
    uint16_t len;
    int32_t code;
    char text[EGUI_WORKER_CHUNK_CAP];
} GuiWorkerEvent;

typedef void (*GuiWakeFn)(void *user);
typedef void (*GuiWorkerEventFn)(const GuiWorkerEvent *ev, void *user);

/* Bounded lock-free single-producer / single-consumer ring queue.
 * `capacity` MUST be a power of two >= 2. `slots` is caller-owned. */
typedef struct {
    GuiWorkerEvent *slots;
    uint32_t mask;
    egui_atomic_u32 head;
    egui_atomic_u32 tail;
    egui_atomic_u32 dropped;
    egui_atomic_u32 wake_count;
    GuiWakeFn wake_cb;
    void *wake_user;
} GuiWorkerQueue;

typedef struct {
    egui_atomic_u32 cancelled;
} GuiCancelToken;

/* Initializes `q` over caller-supplied `slots[capacity]`.
 * Returns false if `q` or `slots` is NULL or `capacity` is not a power of 2 >= 2. */
EGUI_API bool egui_worker_queue_init(GuiWorkerQueue *q, GuiWorkerEvent *slots, uint32_t capacity,
                                     GuiWakeFn wake_cb, void *wake_user);

/* Resets queue indices and counters (call only when producer & consumer are idle). */
EGUI_API void egui_worker_queue_reset(GuiWorkerQueue *q);

/* Producer-side push. Invokes `wake_cb` after publishing if non-NULL.
 * Returns false and increments `dropped` if the ring is full. */
EGUI_API bool egui_worker_queue_push(GuiWorkerQueue *q, const GuiWorkerEvent *ev);

/* Producer-side UTF-8-aware chunked text push. Splits `text[0..len]` into
 * events of at most (EGUI_WORKER_CHUNK_CAP - 1) bytes without splitting
 * multi-byte UTF-8 sequences. Returns number of input bytes enqueued. */
EGUI_API uint32_t egui_worker_queue_push_chunked(GuiWorkerQueue *q, uint32_t job_id, uint8_t kind,
                                                 uint8_t flags, int32_t code, const char *text,
                                                 uint32_t len);

/* Consumer-side single-event pop. Returns false when empty. */
EGUI_API bool egui_worker_queue_pop(GuiWorkerQueue *q, GuiWorkerEvent *out_ev);

/* Consumer-side bounded drain. Pops up to `max_events` (0 = drain all currently
 * queued events), calling `on_event` for each. Returns number of events popped. */
EGUI_API uint32_t egui_worker_queue_poll(GuiWorkerQueue *q, uint32_t max_events,
                                         GuiWorkerEventFn on_event, void *user);

/* Lock-free atomic status accessors (non-const pointer per C11 DR-459). */
EGUI_API uint32_t egui_worker_queue_count(GuiWorkerQueue *q);
EGUI_API uint32_t egui_worker_queue_free(GuiWorkerQueue *q);
EGUI_API bool egui_worker_queue_is_empty(GuiWorkerQueue *q);
EGUI_API bool egui_worker_queue_is_full(GuiWorkerQueue *q);
EGUI_API uint32_t egui_worker_queue_dropped(GuiWorkerQueue *q);
EGUI_API uint32_t egui_worker_queue_wake_count(GuiWorkerQueue *q);

/* Cancellation token primitives. */
EGUI_API void egui_cancel_init(GuiCancelToken *tok);
EGUI_API void egui_cancel_request(GuiCancelToken *tok);
EGUI_API void egui_cancel_reset(GuiCancelToken *tok);
EGUI_API bool egui_cancel_is_requested(GuiCancelToken *tok);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_ASYNC_H */
