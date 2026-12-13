/*
 * pc_worker.c - Real background SDL2 worker thread for the eGUI PC Workbench.
 */
#include "pc_worker.h"
#include "egui/egui.h"

#include <stdio.h>
#include <string.h>

static const char *worker_basename(const char *path)
{
    if (!path) return "";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base[0] ? base : path;
}

static bool worker_is_cancelled(PcWorker *w, uint32_t job_id)
{
    if (egui_cancel_is_requested(&w->cancel)) return true;
    return atomic_load_explicit(&w->active_job_id, memory_order_acquire) != job_id;
}

static bool worker_sleep_cancelable(PcWorker *w, uint32_t job_id, uint32_t ms)
{
    uint32_t waited = 0u;
    while (waited < ms) {
        if (worker_is_cancelled(w, job_id)) return false;
        uint32_t step = ms - waited;
        if (step > 5u) step = 5u;
        SDL_Delay(step);
        waited += step;
    }
    return !worker_is_cancelled(w, job_id);
}

static bool worker_push_blocking(PcWorker *w, uint32_t job_id, const GuiWorkerEvent *ev)
{
    for (;;) {
        if (worker_is_cancelled(w, job_id)) return false;
        if (egui_worker_queue_push(&w->queue, ev)) return true;
        SDL_Delay(1u);
    }
}

static bool worker_push_chunked_blocking(PcWorker *w, uint32_t job_id, uint8_t kind,
                                         uint8_t flags, const char *text, uint32_t len,
                                         uint32_t chunk_bytes, uint32_t step_delay_ms)
{
    if (!text || len == 0u) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = job_id;
        ev.kind = kind;
        ev.flags = flags;
        return worker_push_blocking(w, job_id, &ev);
    }

    uint32_t max_ev = (uint32_t)(EGUI_WORKER_CHUNK_CAP - 1u);
    if (chunk_bytes == 0u || chunk_bytes > max_ev) chunk_bytes = max_ev;

    uint32_t off = 0u;
    while (off < len) {
        if (worker_is_cancelled(w, job_id)) return false;

        uint32_t orig_end = off + chunk_bytes;
        if (orig_end > len) orig_end = len;
        uint32_t end = orig_end;
        if (end < len) {
            uint32_t steps = 0u;
            while (end > off && (((uint8_t)text[end] & 0xC0u) == 0x80u) && steps < 4u) {
                end--;
                steps++;
            }
            if (end == off || (((uint8_t)text[end] & 0xC0u) == 0x80u)) {
                end = orig_end;
            }
        }

        uint16_t slice_len = (uint16_t)(end - off);
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = job_id;
        ev.kind = kind;
        /* Mark DONE/OK flag on the final chunk of TOOL_OUTPUT so UI switches pill state. */
        ev.flags = (end >= len) ? flags : (uint8_t)EGUI_DOC_STATUS_RUNNING;
        ev.len = slice_len;
        if (slice_len > 0u) memcpy(ev.text, text + off, slice_len);
        ev.text[slice_len] = '\0';

        if (!worker_push_blocking(w, job_id, &ev)) return false;
        off = end;

        if (off < len && step_delay_ms > 0u) {
            if (!worker_sleep_cancelable(w, job_id, step_delay_ms)) return false;
        }
    }
    return true;
}

static void worker_build_payload(PcWorker *w, uint32_t variant, bool mono_loaded)
{
    const char *att_base = w->work_attach[0] ? worker_basename(w->work_attach) : NULL;
    bool is_help = (strncmp(w->work_prompt, "/help", 5) == 0);

    if (is_help && !att_base) {
        snprintf(w->work_tool_title, sizeof(w->work_tool_title), "list_commands(\"/\")");
        snprintf(w->work_tool_output, sizeof(w->work_tool_output),
                 "Command Palette: Ctrl+K | Slash commands: /help /diff /table /verify /theme /clear\n"
                 "File mentions: @src/egui_docview.c @src/egui_palette.c @include/egui.h");
        snprintf(w->work_reply_md, sizeof(w->work_reply_md),
                 "## AI Worker Shortcuts & Commands\n"
                 "Press **`Ctrl+K`** anywhere to launch the Command Palette.\n\n"
                 "| Trigger | Behavior | Example |\n"
                 "| :--- | :--- | :--- |\n"
                 "| `Ctrl+K` | Global Command Palette | Toggle Theme / Switch Tab |\n"
                 "| `/` | Slash Command Autocomplete | `/diff`, `/table`, `/clear` |\n"
                 "| `@` | File Context Mentions | `@src/egui_palette.c` |\n");
    } else if (att_base) {
        snprintf(w->work_tool_title, sizeof(w->work_tool_title), "read_file(\"%.72s\")", att_base);
        snprintf(w->work_tool_output, sizeof(w->work_tool_output),
                 "Attached path: %.256s\nValidated UTF-8 stream context; zero dynamic allocations.",
                 w->work_attach);
        snprintf(w->work_reply_md, sizeof(w->work_reply_md),
                 "## File Analysis: %.96s\n"
                 "Prompt received: **%.320s**\n\n"
                 "> Streaming through `egui_md_parse_blocks()` from background worker thread "
                 "renders *partial* code fences and inline ~~drafts~~ without flicker.\n\n"
                 "- Routed via `SDL_DROPFILE` -> [drop hook](egui://drop) (`pc_set_drop_file_cb()`)\n"
                 "- Delivered over lock-free `GuiWorkerQueue` + `pc_wake()`\n\n"
                 "```c\n"
                 "/* Zero-malloc SPSC event drain on GUI thread */\n"
                 "egui_worker_queue_poll(&w->queue, 32u, on_worker_event, ctx);\n"
                 "```",
                 att_base, w->work_prompt);
    } else if (variant == 0u) {
        snprintf(w->work_tool_title, sizeof(w->work_tool_title),
                 "search_code(\"egui_md_parse_blocks\")");
        snprintf(w->work_tool_output, sizeof(w->work_tool_output),
                 "Matched include/egui.h, src/egui_docview.c, tests/test_egui.c\n"
                 "Supports headings, quotes, lists, dividers & unclosed streaming fences.");
        snprintf(w->work_reply_md, sizeof(w->work_reply_md),
                 "## Streaming Markdown & Diff Report\n"
                 "Processing: **%.320s**\n\n"
                 "> Background thread pushes UTF-8 deltas via lock-free SPSC ring and "
                 "wakes SDL via `pc_wake()`, highlighting `inline code`, *italic*, and diffs.\n\n"
                 "- Bounded UTF-8 measurement never overreads slices\n"
                 "- Inspect [src/egui_async.c](egui://src/egui_async.c) for SPSC ring atomics\n\n"
                 "```diff src/egui_docview.c\n"
                 "@@ -1798,3 +1798,4 @@\n"
                 "     if (follow_bottom && sticky_bottom) {\n"
                 "-        egui_docview_set_scroll(ctx, dv, max_s);\n"
                 "+        egui_docview_scroll_to_bottom(ctx, dv);\n"
                 "+        egui_invalidate_node(ctx, dv);\n"
                 "     }\n"
                 "```",
                 w->work_prompt);
    } else if (variant == 1u) {
        snprintf(w->work_tool_title, sizeof(w->work_tool_title),
                 "run_checks(\"ctest --test-dir build-san\")");
        snprintf(w->work_tool_output, sizeof(w->work_tool_output),
                 "Checking MCU & Desktop targets with AddressSanitizer + UBSan...\n"
                 "All widget struct size budgets verified (GuiNode <= 40B, CssComputed <= 32B).");
        snprintf(w->work_reply_md, sizeof(w->work_reply_md),
                 "## Verification Plan\n"
                 "Task: %.320s\n\n"
                 "| Check Target | Sanitizer | Status |\n"
                 "| :--- | :---: | ---: |\n"
                 "| `egui_tests` (MCU) | ASan+UBSan | 100%% Pass |\n"
                 "| `egui_desktop_tests` | SPSC+FreeType2 | 100%% Pass |\n"
                 "| `egui_pc_ai_headless` | Worker+Headless | Verified |\n\n"
                 "```sh\n"
                 "cmake --build build-san -j && ctest --test-dir build-san --output-on-failure\n"
                 "```",
                 w->work_prompt);
    } else {
        snprintf(w->work_tool_title, sizeof(w->work_tool_title), "inspect_input(\"TAG_TEXTAREA\")");
        snprintf(w->work_tool_output, sizeof(w->work_tool_output),
                 "Undo/Redo ring active (0 malloc), Mono font loaded=%s.",
                 mono_loaded ? "true" : "fallback");
        snprintf(w->work_reply_md, sizeof(w->work_reply_md),
                 "## Worker Notes\n"
                 "Request: %.320s\n\n"
                 "> Press Enter to send, Shift+Enter for newline, or Ctrl+Z / Ctrl+Y in the composer.\n\n"
                 "- Background thread wakes SDL via `pc_wake()` on every SPSC push\n"
                 "- Code pills copy directly via `SDL_SetClipboardText()`",
                 w->work_prompt);
    }
}

static int pc_worker_thread_fn(void *arg)
{
    PcWorker *w = (PcWorker *)arg;
    for (;;) {
        uint32_t job_id = 0u;
        uint32_t variant = 0u;
        bool mono_loaded = false;
        uint32_t step_ms = 20u;

        SDL_LockMutex(w->req_mu);
        while (w->running && !w->has_pending) {
            SDL_CondWait(w->req_cv, w->req_mu);
        }
        if (!w->running) {
            w->busy = false;
            SDL_UnlockMutex(w->req_mu);
            break;
        }
        job_id = w->pending_job_id;
        variant = w->pending_variant;
        mono_loaded = w->pending_mono_loaded;
        step_ms = w->step_delay_ms;
        memcpy(w->work_prompt, w->pending_prompt, sizeof(w->work_prompt));
        memcpy(w->work_attach, w->pending_attach, sizeof(w->work_attach));
        w->has_pending = false;
        w->busy = true;
        SDL_UnlockMutex(w->req_mu);

        if (worker_is_cancelled(w, job_id)) {
            GuiWorkerEvent cev;
            memset(&cev, 0, sizeof(cev));
            cev.job_id = job_id;
            cev.kind = EGUI_WORKER_EV_CANCELLED;
            (void)egui_worker_queue_push(&w->queue, &cev);
            SDL_LockMutex(w->req_mu);
            w->busy = false;
            SDL_UnlockMutex(w->req_mu);
            continue;
        }

        worker_build_payload(w, variant, mono_loaded);

        /* Phase 1: Announce tool start */
        GuiWorkerEvent tev;
        memset(&tev, 0, sizeof(tev));
        tev.job_id = job_id;
        tev.kind = EGUI_WORKER_EV_TOOL_START;
        tev.flags = EGUI_DOC_STATUS_RUNNING;
        size_t tlen = strlen(w->work_tool_title);
        if (tlen >= EGUI_WORKER_CHUNK_CAP) tlen = EGUI_WORKER_CHUNK_CAP - 1u;
        tev.len = (uint16_t)tlen;
        if (tlen > 0u) memcpy(tev.text, w->work_tool_title, tlen);
        tev.text[tlen] = '\0';

        bool ok = worker_push_blocking(w, job_id, &tev);
        if (ok && step_ms > 2u) {
            ok = worker_sleep_cancelable(w, job_id, step_ms * 3u);
        }

        /* Phase 2: Tool output & status flip to OK */
        if (ok) {
            uint32_t out_len = (uint32_t)strlen(w->work_tool_output);
            ok = worker_push_chunked_blocking(w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT,
                                              EGUI_DOC_STATUS_OK, w->work_tool_output,
                                              out_len, 96u, step_ms > 2u ? step_ms : 0u);
        }

        /* Phase 3: Stream Markdown deltas cleanly aligned to UTF-8 boundaries */
        if (ok) {
            uint32_t md_len = (uint32_t)strlen(w->work_reply_md);
            uint32_t chunk_sz = (step_ms > 2u) ? 28u : 96u;
            ok = worker_push_chunked_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA,
                                              0u, w->work_reply_md, md_len,
                                              chunk_sz, step_ms);
        }

        /* Phase 4: Emit terminal event (DONE or CANCELLED) */
        GuiWorkerEvent fin;
        memset(&fin, 0, sizeof(fin));
        fin.job_id = job_id;
        fin.kind = ok ? (uint8_t)EGUI_WORKER_EV_DONE : (uint8_t)EGUI_WORKER_EV_CANCELLED;
        (void)egui_worker_queue_push(&w->queue, &fin);

        SDL_LockMutex(w->req_mu);
        w->busy = false;
        SDL_UnlockMutex(w->req_mu);
    }
    return 0;
}

bool pc_worker_init(PcWorker *w, GuiWakeFn wake_cb, void *wake_user, uint32_t step_delay_ms)
{
    if (!w) return false;
    memset(w, 0, sizeof(*w));
    if (!egui_worker_queue_init(&w->queue, w->slots, PC_WORKER_QUEUE_CAP, wake_cb, wake_user)) {
        return false;
    }
    egui_cancel_init(&w->cancel);
    atomic_init(&w->active_job_id, 0u);
    w->req_mu = SDL_CreateMutex();
    w->req_cv = SDL_CreateCond();
    if (!w->req_mu || !w->req_cv) {
        if (w->req_cv) SDL_DestroyCond(w->req_cv);
        if (w->req_mu) SDL_DestroyMutex(w->req_mu);
        memset(w, 0, sizeof(*w));
        return false;
    }
    w->running = true;
    w->step_delay_ms = step_delay_ms;
    w->thread = SDL_CreateThread(pc_worker_thread_fn, "egui_ai_worker", w);
    if (!w->thread) {
        SDL_DestroyCond(w->req_cv);
        SDL_DestroyMutex(w->req_mu);
        memset(w, 0, sizeof(*w));
        return false;
    }
    return true;
}

void pc_worker_shutdown(PcWorker *w)
{
    if (!w) return;
    if (w->thread) {
        atomic_store_explicit(&w->active_job_id, 0u, memory_order_release);
        egui_cancel_request(&w->cancel);
        SDL_LockMutex(w->req_mu);
        w->running = false;
        w->has_pending = false;
        SDL_CondSignal(w->req_cv);
        SDL_UnlockMutex(w->req_mu);
        SDL_WaitThread(w->thread, NULL);
        w->thread = NULL;
    }
    if (w->req_cv) {
        SDL_DestroyCond(w->req_cv);
        w->req_cv = NULL;
    }
    if (w->req_mu) {
        SDL_DestroyMutex(w->req_mu);
        w->req_mu = NULL;
    }
}

uint32_t pc_worker_submit(PcWorker *w, const char *prompt, const char *attach_path,
                          uint32_t variant, bool mono_loaded)
{
    if (!w || !w->thread || !w->req_mu) return 0u;
    /* Cancel any prior active job so its worker loop exits promptly. */
    egui_cancel_request(&w->cancel);

    SDL_LockMutex(w->req_mu);
    w->next_job_id++;
    if (w->next_job_id == 0u) w->next_job_id = 1u;
    uint32_t job_id = w->next_job_id;

    w->pending_job_id = job_id;
    w->pending_variant = variant;
    w->pending_mono_loaded = mono_loaded;
    snprintf(w->pending_prompt, sizeof(w->pending_prompt), "%s", prompt ? prompt : "");
    snprintf(w->pending_attach, sizeof(w->pending_attach), "%s", attach_path ? attach_path : "");
    w->has_pending = true;

    atomic_store_explicit(&w->active_job_id, job_id, memory_order_release);
    egui_cancel_reset(&w->cancel);
    SDL_CondSignal(w->req_cv);
    SDL_UnlockMutex(w->req_mu);
    return job_id;
}

void pc_worker_cancel(PcWorker *w)
{
    if (!w || !w->req_mu) return;
    atomic_store_explicit(&w->active_job_id, 0u, memory_order_release);
    egui_cancel_request(&w->cancel);
    SDL_LockMutex(w->req_mu);
    w->has_pending = false;
    SDL_UnlockMutex(w->req_mu);
}

bool pc_worker_is_busy(PcWorker *w)
{
    if (!w || !w->req_mu) return false;
    SDL_LockMutex(w->req_mu);
    bool b = w->has_pending || w->busy;
    SDL_UnlockMutex(w->req_mu);
    return b;
}
