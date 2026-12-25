/*
 * egui_async.c - Zero-malloc lock-free SPSC worker event ring queue and
 *                atomic cancellation token implementation.
 *
 * Concurrency model & memory ordering invariants:
 *   - `tail` is owned exclusively by the single producer thread; `head` is
 *     owned exclusively by the single consumer (UI) thread.
 *   - Monotonically increasing unsigned 32-bit indices wrap naturally in modular
 *     arithmetic and map into `slots` via `index & q->mask` (requiring a
 *     power-of-two capacity >= 2 so the full buffer is usable without ambiguity).
 *   - Producer writes the slot payload, publishes `tail` with
 *     `memory_order_release`, and only then fires `wake_cb` so the woken
 *     UI thread immediately observes the committed event via `memory_order_acquire`.
 */
#include "egui/async.h"

#include <string.h>

/**
 * Return true if `v` is a power of two >= 2 (minimum SPSC ring size).
 * @param v  Candidate capacity.
 * @return   true if `v >= 2` and exactly one bit is set.
 */
static bool is_pow2_u32(uint32_t v)
{
    return v >= 2u && ((v & (v - 1u)) == 0u);
}

/**
 * Initialize a lock-free SPSC worker event queue over caller-owned storage.
 * @param q          Queue struct to initialize.
 * @param slots      Caller-owned array of `capacity` event slots.
 * @param capacity   Slot count; must be a power of two >= 2.
 * @param wake_cb    Optional callback invoked on producer push to wake the UI loop.
 * @param wake_user  Opaque context pointer forwarded to `wake_cb`.
 * @return           true on success; false if pointers are NULL or `capacity` is invalid.
 */
bool egui_worker_queue_init(GuiWorkerQueue *q, GuiWorkerEvent *slots, uint32_t capacity,
                            GuiWakeFn wake_cb, void *wake_user)
{
    if (!q || !slots || !is_pow2_u32(capacity)) return false;
    q->slots = slots;
    q->mask = capacity - 1u;
    atomic_init(&q->head, 0u);
    atomic_init(&q->tail, 0u);
    atomic_init(&q->dropped, 0u);
    atomic_init(&q->wake_count, 0u);
    q->wake_cb = wake_cb;
    q->wake_user = wake_user;
    return true;
}

/**
 * Reset queue indices and counters to empty.
 * Call only when both producer and consumer are quiescent.
 * @param q  Queue to reset (no-op if NULL).
 */
void egui_worker_queue_reset(GuiWorkerQueue *q)
{
    if (!q) return;
    atomic_store_explicit(&q->head, 0u, memory_order_release);
    atomic_store_explicit(&q->tail, 0u, memory_order_release);
    atomic_store_explicit(&q->dropped, 0u, memory_order_release);
    atomic_store_explicit(&q->wake_count, 0u, memory_order_release);
}

/**
 * Producer-side push of a single `GuiWorkerEvent`.
 * Clamps payload text to `EGUI_WORKER_CHUNK_CAP - 1` bytes, zero-pads the
 * trailing bytes in the ring slot, publishes `tail`, and fires `wake_cb`.
 * @param q   Initialized queue.
 * @param ev  Source event to copy into the ring.
 * @return    true if enqueued; false (and increments `dropped`) if queue is full or args invalid.
 */
bool egui_worker_queue_push(GuiWorkerQueue *q, const GuiWorkerEvent *ev)
{
    if (!q || !q->slots || !ev) return false;

    /* Relaxed load of producer-owned `tail`; acquire `head` to observe consumer frees. */
    uint32_t tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit(&q->head, memory_order_acquire);
    if ((uint32_t)(tail - head) > q->mask) {
        atomic_fetch_add_explicit(&q->dropped, 1u, memory_order_relaxed);
        return false;
    }

    GuiWorkerEvent *dst = &q->slots[tail & q->mask];
    dst->job_id = ev->job_id;
    dst->kind = ev->kind;
    dst->flags = ev->flags;
    dst->code = ev->code;

    uint16_t max_bytes = (uint16_t)(EGUI_WORKER_CHUNK_CAP - 1u);
    uint16_t n = ev->len;
    if (n > max_bytes) n = max_bytes;
    dst->len = n;
    if (n > 0u) memcpy(dst->text, ev->text, n);
    dst->text[n] = '\0';
    if ((size_t)n + 1u < sizeof(dst->text)) {
        memset(dst->text + n + 1u, 0, sizeof(dst->text) - (size_t)n - 1u);
    }

    /* Snapshot wake state and bump wake_count before release-store so a consumer
     * that tears down `q` immediately upon observing a terminal event cannot race. */
    GuiWakeFn wake_cb = q->wake_cb;
    void *wake_user = q->wake_user;
    if (wake_cb) {
        atomic_fetch_add_explicit(&q->wake_count, 1u, memory_order_relaxed);
    }

    /* Release-store commits all slot fields before consumer sees incremented `tail`. */
    atomic_store_explicit(&q->tail, tail + 1u, memory_order_release);

    if (wake_cb) wake_cb(wake_user);
    return true;
}

/**
 * Producer-side push that splits arbitrarily long UTF-8 text into bounded chunks.
 * If `text` is NULL or `len == 0`, pushes one metadata-only event with `len = 0`
 * and returns 0. Stops early if the ring fills up mid-stream.
 * @param q       Initialized queue.
 * @param job_id  Logical job identifier stamped on every chunk event.
 * @param kind    Event kind (`GuiWorkerEventKind`).
 * @param flags   Caller-defined event flags.
 * @param code    Status/error integer code.
 * @param text    UTF-8 byte buffer (need not be NUL-terminated).
 * @param len     Number of bytes from `text` to split and enqueue.
 * @return        Total input bytes successfully enqueued.
 */
uint32_t egui_worker_queue_push_chunked(GuiWorkerQueue *q, uint32_t job_id, uint8_t kind,
                                        uint8_t flags, int32_t code, const char *text,
                                        uint32_t len)
{
    if (!q || !q->slots) return 0u;
    if (!text || len == 0u) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = job_id;
        ev.kind = kind;
        ev.flags = flags;
        ev.code = code;
        ev.len = 0u;
        (void)egui_worker_queue_push(q, &ev);
        return 0u;
    }

    uint32_t max_chunk = (uint32_t)(EGUI_WORKER_CHUNK_CAP - 1u);
    uint32_t off = 0u;
    while (off < len) {
        uint32_t rem = len - off;
        uint32_t orig_end = off + ((rem < max_chunk) ? rem : max_chunk);
        uint32_t end = orig_end;
        if (end < len) {
            /* Backtrack across at most 3 UTF-8 continuation bytes (`10xxxxxx`) so a
             * multi-byte code point is never torn across two chunk events. */
            uint32_t steps = 0u;
            while (end > off && (((uint8_t)text[end] & 0xC0u) == 0x80u) && steps < 4u) {
                end--;
                steps++;
            }
            /* Fallback to raw chunk size if no UTF-8 lead byte was found nearby. */
            if (end == off || (((uint8_t)text[end] & 0xC0u) == 0x80u)) {
                end = orig_end;
            }
        }
        uint16_t slice_len = (uint16_t)(end - off);
        GuiWorkerEvent ev;
        ev.job_id = job_id;
        ev.kind = kind;
        ev.flags = flags;
        ev.len = slice_len;
        ev.code = code;
        if (slice_len > 0u) memcpy(ev.text, text + off, slice_len);
        ev.text[slice_len] = '\0';
        if (!egui_worker_queue_push(q, &ev)) break;
        off = end;
    }
    return off;
}

/**
 * Consumer-side pop of a single queued event.
 * @param q       Initialized queue.
 * @param out_ev  Output struct populated when an event is available.
 * @return        true if an event was popped; false if queue is empty or args invalid.
 */
bool egui_worker_queue_pop(GuiWorkerQueue *q, GuiWorkerEvent *out_ev)
{
    if (!q || !q->slots || !out_ev) return false;

    /* Relaxed load of consumer-owned `head`; acquire `tail` to see producer writes. */
    uint32_t head = atomic_load_explicit(&q->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    if (head == tail) return false;

    *out_ev = q->slots[head & q->mask];
    /* Release-store signals to the producer that this slot may be overwritten. */
    atomic_store_explicit(&q->head, head + 1u, memory_order_release);
    return true;
}

/**
 * Consumer-side bounded drain, invoking `on_event` for each popped item.
 * @param q           Initialized queue.
 * @param max_events  Maximum events to pop (0 = drain up to full capacity).
 * @param on_event    Optional callback per popped event.
 * @param user        Opaque context passed to `on_event`.
 * @return            Number of events popped.
 */
uint32_t egui_worker_queue_poll(GuiWorkerQueue *q, uint32_t max_events,
                                GuiWorkerEventFn on_event, void *user)
{
    if (!q || !q->slots) return 0u;
    uint32_t cap = (max_events == 0u) ? (q->mask + 1u) : max_events;
    uint32_t drained = 0u;
    GuiWorkerEvent ev;
    while (drained < cap && egui_worker_queue_pop(q, &ev)) {
        drained++;
        if (on_event) on_event(&ev, user);
    }
    return drained;
}

/**
 * Approximate number of unread events currently in the queue.
 * @param q  Queue to inspect.
 * @return   Occupancy clamped to `[0, capacity]`.
 */
uint32_t egui_worker_queue_count(GuiWorkerQueue *q)
{
    if (!q || !q->slots) return 0u;
    uint32_t head = atomic_load_explicit(&q->head, memory_order_acquire);
    uint32_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    uint32_t used = (uint32_t)(tail - head);
    uint32_t cap = q->mask + 1u;
    return (used > cap) ? cap : used;
}

/**
 * Approximate number of free slots remaining in the queue.
 * @param q  Queue to inspect.
 * @return   Remaining writable slots, or 0 if full/uninitialized.
 */
uint32_t egui_worker_queue_free(GuiWorkerQueue *q)
{
    if (!q || !q->slots) return 0u;
    uint32_t cap = q->mask + 1u;
    uint32_t used = egui_worker_queue_count(q);
    return (used >= cap) ? 0u : (cap - used);
}

/**
 * Return true when no unread events are present in `q`.
 * @param q  Queue to inspect.
 * @return   true if count is 0 (or `q` is NULL).
 */
bool egui_worker_queue_is_empty(GuiWorkerQueue *q)
{
    return egui_worker_queue_count(q) == 0u;
}

/**
 * Return true when all slots in `q` are currently occupied.
 * @param q  Queue to inspect.
 * @return   true if occupancy >= capacity; false if `q` is NULL or has space.
 */
bool egui_worker_queue_is_full(GuiWorkerQueue *q)
{
    if (!q || !q->slots) return false;
    return egui_worker_queue_count(q) >= (q->mask + 1u);
}

/**
 * Return cumulative count of push attempts dropped due to a full ring.
 * @param q  Queue to inspect.
 * @return   Dropped event counter.
 */
uint32_t egui_worker_queue_dropped(GuiWorkerQueue *q)
{
    if (!q) return 0u;
    return atomic_load_explicit(&q->dropped, memory_order_acquire);
}

/**
 * Return cumulative count of `wake_cb` invocations triggered by pushes.
 * @param q  Queue to inspect.
 * @return   Wake counter.
 */
uint32_t egui_worker_queue_wake_count(GuiWorkerQueue *q)
{
    if (!q) return 0u;
    return atomic_load_explicit(&q->wake_count, memory_order_acquire);
}

/**
 * Initialize a cancellation token to the non-cancelled state (`0`).
 * @param tok  Token to initialize (no-op if NULL).
 */
void egui_cancel_init(GuiCancelToken *tok)
{
    if (!tok) return;
    atomic_init(&tok->cancelled, 0u);
}

/**
 * Request cancellation from any thread (`memory_order_release`).
 * @param tok  Token to mark cancelled (no-op if NULL).
 */
void egui_cancel_request(GuiCancelToken *tok)
{
    if (!tok) return;
    atomic_store_explicit(&tok->cancelled, 1u, memory_order_release);
}

/**
 * Clear the cancellation flag for reuse before starting a new job.
 * @param tok  Token to reset (no-op if NULL).
 */
void egui_cancel_reset(GuiCancelToken *tok)
{
    if (!tok) return;
    atomic_store_explicit(&tok->cancelled, 0u, memory_order_release);
}

/**
 * Poll whether cancellation has been requested (`memory_order_acquire`).
 * @param tok  Token to test.
 * @return     true if cancelled; false if active or `tok` is NULL.
 */
bool egui_cancel_is_requested(GuiCancelToken *tok)
{
    if (!tok) return false;
    return atomic_load_explicit(&tok->cancelled, memory_order_acquire) != 0u;
}
