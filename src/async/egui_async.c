/*
 * egui_async.c - Zero-malloc lock-free SPSC worker event ring queue & cancel token.
 */
#include "egui/async.h"

#include <string.h>

static bool is_pow2_u32(uint32_t v)
{
    return v >= 2u && ((v & (v - 1u)) == 0u);
}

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

void egui_worker_queue_reset(GuiWorkerQueue *q)
{
    if (!q) return;
    atomic_store_explicit(&q->head, 0u, memory_order_release);
    atomic_store_explicit(&q->tail, 0u, memory_order_release);
    atomic_store_explicit(&q->dropped, 0u, memory_order_release);
    atomic_store_explicit(&q->wake_count, 0u, memory_order_release);
}

bool egui_worker_queue_push(GuiWorkerQueue *q, const GuiWorkerEvent *ev)
{
    if (!q || !q->slots || !ev) return false;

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

    atomic_store_explicit(&q->tail, tail + 1u, memory_order_release);

    if (q->wake_cb) {
        atomic_fetch_add_explicit(&q->wake_count, 1u, memory_order_relaxed);
        q->wake_cb(q->wake_user);
    }
    return true;
}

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

bool egui_worker_queue_pop(GuiWorkerQueue *q, GuiWorkerEvent *out_ev)
{
    if (!q || !q->slots || !out_ev) return false;

    uint32_t head = atomic_load_explicit(&q->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    if (head == tail) return false;

    *out_ev = q->slots[head & q->mask];
    atomic_store_explicit(&q->head, head + 1u, memory_order_release);
    return true;
}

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

uint32_t egui_worker_queue_count(GuiWorkerQueue *q)
{
    if (!q || !q->slots) return 0u;
    uint32_t head = atomic_load_explicit(&q->head, memory_order_acquire);
    uint32_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    uint32_t used = (uint32_t)(tail - head);
    uint32_t cap = q->mask + 1u;
    return (used > cap) ? cap : used;
}

uint32_t egui_worker_queue_free(GuiWorkerQueue *q)
{
    if (!q || !q->slots) return 0u;
    uint32_t cap = q->mask + 1u;
    uint32_t used = egui_worker_queue_count(q);
    return (used >= cap) ? 0u : (cap - used);
}

bool egui_worker_queue_is_empty(GuiWorkerQueue *q)
{
    return egui_worker_queue_count(q) == 0u;
}

bool egui_worker_queue_is_full(GuiWorkerQueue *q)
{
    if (!q || !q->slots) return false;
    return egui_worker_queue_count(q) >= (q->mask + 1u);
}

uint32_t egui_worker_queue_dropped(GuiWorkerQueue *q)
{
    if (!q) return 0u;
    return atomic_load_explicit(&q->dropped, memory_order_acquire);
}

uint32_t egui_worker_queue_wake_count(GuiWorkerQueue *q)
{
    if (!q) return 0u;
    return atomic_load_explicit(&q->wake_count, memory_order_acquire);
}

void egui_cancel_init(GuiCancelToken *tok)
{
    if (!tok) return;
    atomic_init(&tok->cancelled, 0u);
}

void egui_cancel_request(GuiCancelToken *tok)
{
    if (!tok) return;
    atomic_store_explicit(&tok->cancelled, 1u, memory_order_release);
}

void egui_cancel_reset(GuiCancelToken *tok)
{
    if (!tok) return;
    atomic_store_explicit(&tok->cancelled, 0u, memory_order_release);
}

bool egui_cancel_is_requested(GuiCancelToken *tok)
{
    if (!tok) return false;
    return atomic_load_explicit(&tok->cancelled, memory_order_acquire) != 0u;
}
