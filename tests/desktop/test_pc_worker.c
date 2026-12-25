/* tests/desktop/test_pc_worker.c - unit tests for examples/pc_workbench/pc_worker.c. */
#if defined(__linux__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "pc_worker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__)
#include <unistd.h>
#endif

static int g_checks;
static int g_fail;

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

typedef struct {
    uint32_t job_id;
    uint32_t ev_mask;
    uint8_t term_kind;
    bool got_term;
    bool got_approval;
    int32_t appr_req_id;
    char tool_out[1024];
    size_t tool_out_len;
    char text_out[4096];
    size_t text_out_len;
} WorkerCapture;

static uint32_t g_wake_hits;
static void on_worker_wake(void *user)
{
    (void)user;
    g_wake_hits++;
}

static void on_worker_ev(const GuiWorkerEvent *ev, void *user)
{
    WorkerCapture *cap = (WorkerCapture *)user;
    if (ev->job_id != cap->job_id) return;
    if (ev->kind < 32u) cap->ev_mask |= (1u << ev->kind);

    if (ev->kind == EGUI_WORKER_EV_TOOL_OUTPUT) {
        size_t n = ev->len;
        if (cap->tool_out_len + n < sizeof(cap->tool_out)) {
            memcpy(cap->tool_out + cap->tool_out_len, ev->text, n);
            cap->tool_out_len += n;
            cap->tool_out[cap->tool_out_len] = '\0';
        }
    } else if (ev->kind == EGUI_WORKER_EV_TEXT_DELTA) {
        size_t n = ev->len;
        if (cap->text_out_len + n < sizeof(cap->text_out)) {
            memcpy(cap->text_out + cap->text_out_len, ev->text, n);
            cap->text_out_len += n;
            cap->text_out[cap->text_out_len] = '\0';
        }
    } else if (ev->kind == EGUI_WORKER_EV_APPROVAL_REQ) {
        cap->got_approval = true;
        cap->appr_req_id = ev->code;
    } else if (ev->kind == EGUI_WORKER_EV_DONE || ev->kind == EGUI_WORKER_EV_CANCELLED ||
               ev->kind == EGUI_WORKER_EV_ERROR) {
        cap->got_term = true;
        cap->term_kind = ev->kind;
    }
}

static bool drain_until(PcWorker *w, WorkerCapture *cap, bool stop_on_approval)
{
    uint32_t start = SDL_GetTicks();
    while ((uint32_t)(SDL_GetTicks() - start) < 5000u) {
        (void)egui_worker_queue_poll(&w->queue, 0u, on_worker_ev, cap);
        if (stop_on_approval && cap->got_approval) return true;
        if (cap->got_term && !pc_worker_is_busy(w)) return true;
        SDL_Delay(5u);
    }
    return false;
}

int main(void)
{
    PcWorker *w = (PcWorker *)calloc(1u, sizeof(PcWorker));
    CHECK(w != NULL);
    if (!w) return 1;

    /* 1. Init and idle shutdown */
    CHECK(pc_worker_init(w, on_worker_wake, NULL, 0u));
    CHECK(!pc_worker_is_busy(w));
    pc_worker_shutdown(w);

    /* 2. Standard prompt streaming */
    g_wake_hits = 0u;
    CHECK(pc_worker_init(w, on_worker_wake, NULL, 0u));
    uint32_t j1 = pc_worker_submit(w, "Inspect core", "/tmp/a.c", 1u, true);
    CHECK(j1 > 0u);
    WorkerCapture cap;
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j1;
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_TOOL_START)) != 0u);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_TOOL_OUTPUT)) != 0u);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_TEXT_DELTA)) != 0u);
    CHECK(g_wake_hits > 0u);

    /* 3. Structured demo with /diff */
    PcWorkerSubmitOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.prompt = "/diff";
    opts.model = "Nova-Pro";
    opts.effort = "high";
    opts.sandbox = "workspace-write";
    opts.cwd = ".";
    opts.structured_demo = true;
    uint32_t j2 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j2;
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_THINKING)) != 0u);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_PLAN)) != 0u);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_DIFF)) != 0u);
    CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_USAGE)) != 0u);
    pc_worker_shutdown(w);

    /* 4. Interactive approval workflows (step_delay_ms = 5 enables /approve-demo) */
    CHECK(pc_worker_init(w, on_worker_wake, NULL, 5u));
    opts.prompt = "/approve-demo";
    opts.structured_demo = true;

    /* 4a. Reject */
    uint32_t j3 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j3;
    CHECK(drain_until(w, &cap, true));
    CHECK(cap.got_approval && cap.appr_req_id == 42);
    pc_worker_respond_approval(w, j3, cap.appr_req_id, 0, "user denied");
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
    CHECK(strstr(cap.tool_out, "user denied") != NULL);

    /* 4b. Approve once */
    uint32_t j4 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j4;
    CHECK(drain_until(w, &cap, true));
    pc_worker_respond_approval(w, j4, cap.appr_req_id, 1, NULL);
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
    CHECK(strstr(cap.tool_out, "Approved") != NULL);

    /* 4c. Session auto-approve (decision=2 -> next job must skip approval prompt) */
    uint32_t j5 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j5;
    CHECK(drain_until(w, &cap, true));
    pc_worker_respond_approval(w, j5, cap.appr_req_id, 2, NULL);
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);

    uint32_t j6 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j6;
    CHECK(drain_until(w, &cap, false));
    CHECK(!cap.got_approval && cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);

    /* 4d. Reset session approval & cancel while waiting for approval */
    pc_worker_reset_session_approval(w);
    uint32_t j7 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j7;
    CHECK(drain_until(w, &cap, true));
    CHECK(cap.got_approval);
    pc_worker_cancel(w);
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_CANCELLED);

    /* 5. Real POSIX backend command with env passing */
#if defined(__linux__) || defined(__APPLE__)
    pc_worker_set_backend_cmd(w, "printf 'P=%s M=%s\\n' \"$EGUI_PROMPT\" \"$EGUI_MODEL\"");
    opts.prompt = "hello_worker";
    opts.model = "TestModel";
    opts.structured_demo = false;
    uint32_t j8 = pc_worker_submit_ex(w, &opts);
    memset(&cap, 0, sizeof(cap));
    cap.job_id = j8;
    CHECK(drain_until(w, &cap, false));
    CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
    CHECK(strstr(cap.text_out, "P=hello_worker M=TestModel") != NULL);

    /* 6. Bidirectional --jsonl protocol + approval_response + JSONL/exit error paths */
    char tmp_dir[] = "/tmp/egui_pw_XXXXXX";
    char *dir = mkdtemp(tmp_dir);
    CHECK(dir != NULL);
    if (dir) {
        char script_path[200];
        snprintf(script_path, sizeof(script_path), "%s/mock.sh", dir);
        FILE *sf = fopen(script_path, "w");
        CHECK(sf != NULL);
        if (sf) {
            fputs("IFS= read -r _prompt\n", sf);
            fputs("printf '%s\\n' '{\"type\":\"thinking\",\"text\":\"plan step\"}'\n", sf);
            fputs("printf '%s\\n' '{\"type\":\"plan\",\"text\":\"[x] a\"}'\n", sf);
            fputs("printf '%s\\n' '{\"type\":\"tool_start\",\"id\":9,\"title\":\"run\"}'\n", sf);
            fputs("printf '%s\\n' "
                  "'{\"type\":\"tool_output\",\"id\":9,\"status\":\"running\",\"text\":\"busy\"}'"
                  "\n",
                  sf);
            fputs("printf '%s\\n' "
                  "'{\"type\":\"tool_output\",\"id\":9,\"status\":\"ok\",\"text\":\"ok\"}'\n",
                  sf);
            fputs("printf '%s\\n' '{\"type\":\"diff\",\"text\":\"+line\"}'\n", sf);
            fputs("printf '%s\\n' '{\"type\":\"status\",\"text\":\"almost\"}'\n", sf);
            fputs("printf '%s\\n' '{\"type\":\"usage\",\"tokens\":512,\"context_pct\":120}'\n", sf);
            fputs("printf '%s\\n' "
                  "'{\"type\":\"approval_request\",\"id\":77,\"title\":\"confirm\"}'\n",
                  sf);
            fputs("IFS= read -r resp\n", sf);
            fputs("printf '{\"type\":\"delta\",\"text\":\"RESP=%s\"}\\n' \"$(printf '%s' \"$resp\" "
                  "| tr '\"\\\\' '__')\"\n",
                  sf);
            fclose(sf);
        }

        char cmd_buf[256];
        snprintf(cmd_buf, sizeof(cmd_buf), "sh %s --jsonl", script_path);
        pc_worker_set_backend_cmd(w, cmd_buf);
        opts.prompt = "jsonl_test";
        uint32_t j9 = pc_worker_submit_ex(w, &opts);
        memset(&cap, 0, sizeof(cap));
        cap.job_id = j9;
        CHECK(drain_until(w, &cap, true));
        CHECK(cap.got_approval && cap.appr_req_id == 77);
        pc_worker_respond_approval(w, j9, 77, 1, "go \"ahead\"");
        CHECK(drain_until(w, &cap, false));
        CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_THINKING)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_PLAN)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_TOOL_START)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_TOOL_OUTPUT)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_DIFF)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_STATUS)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_USAGE)) != 0u);
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_APPROVAL_REQ)) != 0u);
        CHECK(strstr(cap.text_out, "approval_response") != NULL);
        CHECK(strstr(cap.text_out, "approve") != NULL);
        CHECK(strstr(cap.text_out, "go") != NULL);

        /* JSONL error event + non-zero exit code */
        pc_worker_set_backend_cmd(w, "printf '{\"type\":\"error\",\"text\":\"boom\"}\\n' --jsonl");
        uint32_t j10 = pc_worker_submit_ex(w, &opts);
        memset(&cap, 0, sizeof(cap));
        cap.job_id = j10;
        CHECK(drain_until(w, &cap, false));
        CHECK((cap.ev_mask & (1u << EGUI_WORKER_EV_ERROR)) != 0u);

        pc_worker_set_backend_cmd(w, "echo fail_out; exit 3");
        uint32_t j11 = pc_worker_submit_ex(w, &opts);
        memset(&cap, 0, sizeof(cap));
        cap.job_id = j11;
        CHECK(drain_until(w, &cap, false));
        CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_ERROR);

        /* Malformed JSONL must not spin or hang json_find_key */
        pc_worker_set_backend_cmd(w, "printf "
                                     "'{]}\\n{bad:1}\\n{\"type\":\"delta\",\"text\":\"ok\"}\\n' "
                                     "--jsonl");
        uint32_t j12 = pc_worker_submit_ex(w, &opts);
        memset(&cap, 0, sizeof(cap));
        cap.job_id = j12;
        CHECK(drain_until(w, &cap, false));
        CHECK(cap.got_term && cap.term_kind == EGUI_WORKER_EV_DONE);
        CHECK(strstr(cap.text_out, "ok") != NULL);

        (void)unlink(script_path);
        (void)rmdir(dir);
    }
    pc_worker_set_backend_cmd(w, "");
#endif

    pc_worker_shutdown(w);
    free(w);

    if (g_fail == 0) {
        printf("PASSED: %d pc_worker checks, 0 failures\n", g_checks);
        return 0;
    }
    printf("FAILED: %d of %d pc_worker checks\n", g_fail, g_checks);
    return 1;
}
