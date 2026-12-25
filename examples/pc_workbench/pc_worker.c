/*
 * pc_worker.c - Real background SDL2 worker thread for the eGUI PC Workbench.
 */
#if (defined(__linux__) || defined(__APPLE__)) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pc_worker.h"
#include "egui/egui.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#if defined(__linux__) || defined(__APPLE__)
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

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

static bool worker_push_chunked_code_blocking(PcWorker *w, uint32_t job_id, uint8_t kind,
                                              uint8_t flags, int32_t code, const char *text,
                                              uint32_t len, uint32_t chunk_bytes,
                                              uint32_t step_delay_ms);

static bool worker_push_chunked_blocking(PcWorker *w, uint32_t job_id, uint8_t kind, uint8_t flags,
                                         const char *text, uint32_t len, uint32_t chunk_bytes,
                                         uint32_t step_delay_ms)
{
    return worker_push_chunked_code_blocking(w, job_id, kind, flags, 0, text, len, chunk_bytes,
                                             step_delay_ms);
}

static bool worker_wait_approval(PcWorker *w, uint32_t job_id, int32_t req_id, const char *title,
                                 int *out_decision, char *out_feedback, size_t fb_cap)
{
    if (!w || !w->appr_mu || !w->appr_cv) return false;
    if (out_feedback && fb_cap > 0u) out_feedback[0] = '\0';

    SDL_LockMutex(w->req_mu);
    bool auto_ok = w->session_auto_approve;
    SDL_UnlockMutex(w->req_mu);
    if (auto_ok) {
        if (out_decision) *out_decision = 2;
        return true;
    }

    GuiWorkerEvent req;
    memset(&req, 0, sizeof(req));
    req.job_id = job_id;
    req.kind = EGUI_WORKER_EV_APPROVAL_REQ;
    req.code = req_id;
    req.flags = (uint8_t)EGUI_DOC_STATUS_RUNNING;
    size_t tlen = title ? strlen(title) : 0u;
    if (tlen >= EGUI_WORKER_CHUNK_CAP) tlen = EGUI_WORKER_CHUNK_CAP - 1u;
    req.len = (uint16_t)tlen;
    if (tlen > 0u) memcpy(req.text, title, tlen);
    req.text[tlen] = '\0';
    SDL_LockMutex(w->appr_mu);
    w->appr_waiting = true;
    w->appr_ready = false;
    w->appr_job_id = job_id;
    w->appr_req_id = req_id;
    w->appr_decision = 0;
    w->appr_feedback[0] = '\0';
    SDL_UnlockMutex(w->appr_mu);

    if (!worker_push_blocking(w, job_id, &req)) {
        SDL_LockMutex(w->appr_mu);
        w->appr_waiting = false;
        w->appr_ready = false;
        SDL_UnlockMutex(w->appr_mu);
        return false;
    }

    SDL_LockMutex(w->appr_mu);
    while (!w->appr_ready && !worker_is_cancelled(w, job_id)) {
        (void)SDL_CondWaitTimeout(w->appr_cv, w->appr_mu, 20u);
    }
    bool got = w->appr_ready && !worker_is_cancelled(w, job_id);
    int dec = w->appr_decision;
    if (got && out_feedback && fb_cap > 0u) {
        snprintf(out_feedback, fb_cap, "%s", w->appr_feedback);
    }
    w->appr_waiting = false;
    w->appr_ready = false;
    SDL_UnlockMutex(w->appr_mu);

    if (!got) return false;
    if (dec == 2) {
        SDL_LockMutex(w->req_mu);
        w->session_auto_approve = true;
        SDL_UnlockMutex(w->req_mu);
    }
    if (out_decision) *out_decision = dec;
    return true;
}

#if defined(__linux__) || defined(__APPLE__)
static bool worker_emit_text(PcWorker *w, uint32_t job_id, uint8_t kind, uint8_t flags,
                             const char *text)
{
    GuiWorkerEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.job_id = job_id;
    ev.kind = kind;
    ev.flags = flags;
    size_t len = text ? strlen(text) : 0u;
    if (len >= EGUI_WORKER_CHUNK_CAP) len = EGUI_WORKER_CHUNK_CAP - 1u;
    ev.len = (uint16_t)len;
    if (len > 0u) memcpy(ev.text, text, len);
    ev.text[len] = '\0';
    return worker_push_blocking(w, job_id, &ev);
}

static size_t utf8_safe_prefix(const char *buf, size_t total)
{
    if (total == 0u) return 0u;
    size_t emit_len = total;
    size_t back = 0u;
    while (back < 3u && emit_len > 0u && (((uint8_t)buf[emit_len - 1u] & 0xC0u) == 0x80u)) {
        emit_len--;
        back++;
    }
    if (emit_len == 0u) return total;
    uint8_t lead = (uint8_t)buf[emit_len - 1u];
    size_t expect = (lead < 0x80u)              ? 1u
                    : ((lead & 0xE0u) == 0xC0u) ? 2u
                    : ((lead & 0xF0u) == 0xE0u) ? 3u
                    : ((lead & 0xF8u) == 0xF0u) ? 4u
                                                : 1u;
    if (total - (emit_len - 1u) < expect) return emit_len - 1u;
    return total;
}

static bool write_all_fd(int fd, const char *buf, size_t len)
{
    size_t off = 0u;
    while (off < len) {
        ssize_t wn = write(fd, buf + off, len - off);
        if (wn > 0)
            off += (size_t)wn;
        else if (wn < 0 && errno == EINTR)
            continue;
        else
            return false;
    }
    return true;
}

static const char *json_skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

static const char *json_skip_value(const char *p)
{
    p = json_skip_ws(p);
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1])
                p += 2;
            else
                p++;
        }
        if (*p == '"') p++;
        return p;
    }
    if (*p == '{' || *p == '[') {
        char open_c = *p++;
        char close_c = (open_c == '{') ? '}' : ']';
        int depth = 1;
        while (*p && depth > 0) {
            if (*p == '"') {
                const char *next = json_skip_value(p);
                if (next <= p) break;
                p = next;
                continue;
            }
            if (*p == open_c)
                depth++;
            else if (*p == close_c)
                depth--;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']')
        p++;
    return p;
}

static const char *json_find_key(const char *obj, const char *key)
{
    const char *p = json_skip_ws(obj);
    if (*p != '{') return NULL;
    p++;
    size_t klen = strlen(key);
    while (*p) {
        p = json_skip_ws(p);
        if (*p == '}' || *p == '\0') break;
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '"') {
            const char *next = json_skip_value(p);
            if (next <= p) return NULL;
            p = next;
            continue;
        }
        const char *ks = p + 1;
        const char *ke = ks;
        while (*ke && *ke != '"') {
            if (*ke == '\\' && ke[1])
                ke += 2;
            else
                ke++;
        }
        size_t cur_klen = (size_t)(ke - ks);
        p = (*ke == '"') ? (ke + 1) : ke;
        p = json_skip_ws(p);
        if (*p == ':') p++;
        p = json_skip_ws(p);
        if (cur_klen == klen && strncmp(ks, key, klen) == 0) return p;
        const char *next = json_skip_value(p);
        if (next <= p) return NULL;
        p = next;
    }
    return NULL;
}

static bool parse_hex4(const char *p, uint32_t *out)
{
    uint32_t code = 0u;
    for (int i = 0; i < 4; i++) {
        char hx = p[i];
        uint32_t d;
        if (hx >= '0' && hx <= '9')
            d = (uint32_t)(hx - '0');
        else if (hx >= 'a' && hx <= 'f')
            d = (uint32_t)(hx - 'a' + 10);
        else if (hx >= 'A' && hx <= 'F')
            d = (uint32_t)(hx - 'A' + 10);
        else
            return false;
        code = (code << 4) | d;
    }
    *out = code;
    return true;
}

static size_t encode_utf8_cp(uint32_t cp, char out[4])
{
    if (cp == 0u || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return 0u;
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1u;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4u;
}

static bool json_get_str(const char *obj, const char *key, char *out, size_t cap)
{
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const char *v = json_find_key(obj, key);
    if (!v || *v != '"') return false;
    v++;
    size_t o = 0u;
    while (*v && *v != '"') {
        char ch = *v++;
        if (ch == '\\' && *v) {
            char esc = *v++;
            if (esc == 'n')
                ch = '\n';
            else if (esc == 'r')
                ch = '\r';
            else if (esc == 't')
                ch = '\t';
            else if (esc == 'b')
                ch = '\b';
            else if (esc == 'f')
                ch = '\f';
            else if (esc == 'u' && v[0] && v[1] && v[2] && v[3]) {
                uint32_t cp = 0u;
                if (parse_hex4(v, &cp)) {
                    v += 4;
                    if (cp >= 0xD800u && cp <= 0xDBFFu && v[0] == '\\' && v[1] == 'u' && v[2] &&
                        v[3] && v[4] && v[5]) {
                        uint32_t lo = 0u;
                        if (parse_hex4(v + 2, &lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                            v += 6;
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                        }
                    }
                    char u8[4];
                    size_t un = encode_utf8_cp(cp, u8);
                    if (un > 0u && o + un < cap) {
                        memcpy(out + o, u8, un);
                        o += un;
                    }
                    continue;
                }
                ch = esc;
            } else {
                ch = esc;
            }
        }
        if (o + 1u < cap) out[o++] = ch;
    }
    out[o] = '\0';
    return true;
}

static bool json_get_int(const char *obj, const char *key, int32_t *out)
{
    const char *v = json_find_key(obj, key);
    if (!v) return false;
    if (*v != '-' && !isdigit((unsigned char)*v)) return false;
    char *endp = NULL;
    long val = strtol(v, &endp, 10);
    if (endp == v) return false;
    if (out) *out = (int32_t)val;
    return true;
}

static void json_escape_into(const char *src, char *dst, size_t cap)
{
    if (!dst || cap == 0u) return;
    size_t o = 0u;
    for (size_t i = 0u; src && src[i] && o + 3u < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[o++] = '\\';
            dst[o++] = (char)c;
        } else if (c == '\n') {
            dst[o++] = '\\';
            dst[o++] = 'n';
        } else if (c == '\r') {
            dst[o++] = '\\';
            dst[o++] = 'r';
        } else if (c == '\t') {
            dst[o++] = '\\';
            dst[o++] = 't';
        } else if (c >= 0x20u) {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
}

static bool worker_dispatch_jsonl_line(PcWorker *w, uint32_t job_id, const char *line, int in_wr_fd,
                                       bool *ok_out)
{
    const char *s = json_skip_ws(line);
    if (*s != '{') return false;
    char ev_type[48];
    if (!json_get_str(s, "type", ev_type, sizeof(ev_type))) return false;

    char title_buf[256];
    char text_buf[3584];
    char status_buf[32];
    int32_t ev_id = 0;
    (void)json_get_int(s, "id", &ev_id);
    bool has_title = json_get_str(s, "title", title_buf, sizeof(title_buf));
    bool has_text = json_get_str(s, "text", text_buf, sizeof(text_buf));
    bool has_status = json_get_str(s, "status", status_buf, sizeof(status_buf));

    bool ok = true;
    if (strcmp(ev_type, "thinking") == 0) {
        const char *msg = has_text ? text_buf : (has_title ? title_buf : "");
        ok = worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_THINKING, 0u, ev_id, msg,
                                               (uint32_t)strlen(msg), 96u, 0u);
    } else if (strcmp(ev_type, "plan") == 0) {
        const char *msg = has_text ? text_buf : (has_title ? title_buf : "");
        ok = worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_PLAN, 0u, ev_id, msg,
                                               (uint32_t)strlen(msg), 96u, 0u);
    } else if (strcmp(ev_type, "tool_start") == 0) {
        const char *msg = has_title ? title_buf : (has_text ? text_buf : "tool");
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = job_id;
        ev.kind = EGUI_WORKER_EV_TOOL_START;
        ev.code = ev_id;
        ev.flags = (uint8_t)EGUI_DOC_STATUS_RUNNING;
        size_t l = strlen(msg);
        if (l >= EGUI_WORKER_CHUNK_CAP) l = EGUI_WORKER_CHUNK_CAP - 1u;
        ev.len = (uint16_t)l;
        if (l > 0u) memcpy(ev.text, msg, l);
        ok = worker_push_blocking(w, job_id, &ev);
    } else if (strcmp(ev_type, "tool_output") == 0) {
        uint8_t fl = (uint8_t)EGUI_DOC_STATUS_OK;
        if (has_status) {
            if (strcmp(status_buf, "running") == 0)
                fl = (uint8_t)EGUI_DOC_STATUS_RUNNING;
            else if (strcmp(status_buf, "error") == 0 || strcmp(status_buf, "err") == 0) {
                fl = (uint8_t)EGUI_DOC_STATUS_ERR;
            }
        }
        const char *msg = has_text ? text_buf : "";
        ok = worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT, fl, ev_id,
                                               msg, (uint32_t)strlen(msg), 96u, 0u);
    } else if (strcmp(ev_type, "diff") == 0) {
        const char *msg = has_text ? text_buf : "";
        ok = worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_DIFF, 0u, ev_id, msg,
                                               (uint32_t)strlen(msg), 96u, 0u);
    } else if (strcmp(ev_type, "delta") == 0 || strcmp(ev_type, "text") == 0) {
        const char *msg = has_text ? text_buf : "";
        ok = worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA, 0u, ev_id, msg,
                                               (uint32_t)strlen(msg), 96u, 0u);
    } else if (strcmp(ev_type, "status") == 0) {
        const char *msg = has_text ? text_buf : (has_title ? title_buf : "");
        ok = worker_emit_text(w, job_id, EGUI_WORKER_EV_STATUS, 0u, msg);
    } else if (strcmp(ev_type, "usage") == 0) {
        int32_t tokens = 0, pct = 0;
        (void)json_get_int(s, "tokens", &tokens);
        (void)json_get_int(s, "context_pct", &pct);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = job_id;
        ev.kind = EGUI_WORKER_EV_USAGE;
        ev.code = tokens;
        ev.flags = (uint8_t)pct;
        if (has_text) {
            size_t tl = strlen(text_buf);
            if (tl >= sizeof(ev.text)) tl = sizeof(ev.text) - 1u;
            if (tl > 0u) memcpy(ev.text, text_buf, tl);
            ev.text[tl] = '\0';
        } else {
            snprintf(ev.text, sizeof(ev.text), "%d tok · %d%% ctx", (int)tokens, (int)pct);
        }
        ev.len = (uint16_t)strlen(ev.text);
        ok = worker_push_blocking(w, job_id, &ev);
    } else if (strcmp(ev_type, "approval_request") == 0) {
        const char *msg = has_title ? title_buf : (has_text ? text_buf : "Approve action");
        int decision = 0;
        char fb[256];
        ok = worker_wait_approval(w, job_id, ev_id, msg, &decision, fb, sizeof(fb));
        if (ok && in_wr_fd >= 0) {
            char esc_fb[384];
            char resp[512];
            json_escape_into(fb, esc_fb, sizeof(esc_fb));
            int rn = snprintf(resp, sizeof(resp),
                              "{\"type\":\"approval_response\",\"id\":%d,\"decision\":\"%s\","
                              "\"feedback\":\"%s\"}\n",
                              (int)ev_id, (decision > 0) ? "approve" : "reject", esc_fb);
            if (rn > 0) (void)write_all_fd(in_wr_fd, resp, (size_t)rn);
        }
    } else if (strcmp(ev_type, "error") == 0) {
        const char *msg = has_text ? text_buf : (has_title ? title_buf : "Backend JSONL error");
        ok = worker_emit_text(w, job_id, EGUI_WORKER_EV_ERROR, 0u, msg);
    }

    if (ok_out) *ok_out = ok;
    return true;
}

static char *alloc_env_kv(const char *k, const char *v)
{
    size_t kl = strlen(k);
    size_t vl = v ? strlen(v) : 0u;
    char *s = (char *)malloc(kl + 1u + vl + 1u);
    if (!s) return NULL;
    memcpy(s, k, kl);
    s[kl] = '=';
    if (vl > 0u) memcpy(s + kl + 1u, v, vl);
    s[kl + 1u + vl] = '\0';
    return s;
}

static bool is_egui_override_env(const char *entry)
{
    static const char *const k_ov[] = {"EGUI_CWD=",   "EGUI_PROMPT=", "EGUI_ATTACH=",
                                       "EGUI_MODEL=", "EGUI_EFFORT=", "EGUI_SANDBOX="};
    for (size_t i = 0u; i < sizeof(k_ov) / sizeof(k_ov[0]); i++) {
        size_t kl = strlen(k_ov[i]);
        if (strncmp(entry, k_ov[i], kl) == 0) return true;
    }
    return false;
}

static void free_child_envp(char **envp, char *owned[6], size_t owned_cnt)
{
    for (size_t i = 0u; i < owned_cnt; i++)
        free(owned[i]);
    free(envp);
}

static char **build_child_envp(const PcWorker *w, char *owned[6], size_t *owned_cnt)
{
    *owned_cnt = 0u;
    size_t base_cnt = 0u;
    if (environ) {
        while (environ[base_cnt] != NULL)
            base_cnt++;
    }
    char **envp = (char **)calloc(base_cnt + 7u, sizeof(char *));
    if (!envp) return NULL;

    size_t out = 0u;
    for (size_t i = 0u; i < base_cnt; i++) {
        if (!is_egui_override_env(environ[i])) {
            envp[out++] = environ[i];
        }
    }
    struct {
        const char *k;
        const char *v;
    } kvs[6] = {
        {"EGUI_CWD", w->work_cwd[0] ? w->work_cwd : NULL},
        {"EGUI_PROMPT", w->work_prompt},
        {"EGUI_ATTACH", w->work_attach[0] ? w->work_attach : NULL},
        {"EGUI_MODEL", w->work_model[0] ? w->work_model : NULL},
        {"EGUI_EFFORT", w->work_effort[0] ? w->work_effort : NULL},
        {"EGUI_SANDBOX", w->work_sandbox[0] ? w->work_sandbox : NULL},
    };
    for (size_t i = 0u; i < 6u; i++) {
        if (!kvs[i].v) continue;
        char *kv = alloc_env_kv(kvs[i].k, kvs[i].v);
        if (!kv) {
            free_child_envp(envp, owned, *owned_cnt);
            *owned_cnt = 0u;
            return NULL;
        }
        owned[(*owned_cnt)++] = kv;
        envp[out++] = kv;
    }
    envp[out] = NULL;
    return envp;
}

static pid_t waitpid_nohang_eintr(pid_t pid, int *st)
{
    pid_t r;
    do {
        r = waitpid(pid, st, WNOHANG);
    } while (r < 0 && errno == EINTR);
    return r;
}

static int worker_run_posix_backend(PcWorker *w, uint32_t job_id)
{
    snprintf(w->work_tool_title, sizeof(w->work_tool_title), "cli(\"%.80s\")", w->work_backend_cmd);
    if (!worker_emit_text(w, job_id, EGUI_WORKER_EV_TOOL_START, (uint8_t)EGUI_DOC_STATUS_RUNNING,
                          w->work_tool_title)) {
        return 0;
    }

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
        if (in_pipe[0] >= 0) close(in_pipe[0]);
        if (in_pipe[1] >= 0) close(in_pipe[1]);
        if (out_pipe[0] >= 0) close(out_pipe[0]);
        if (out_pipe[1] >= 0) close(out_pipe[1]);
        (void)worker_emit_text(w, job_id, EGUI_WORKER_EV_ERROR, 0u, "Failed to open backend pipes");
        return -1;
    }
    (void)fcntl(in_pipe[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(in_pipe[1], F_SETFD, FD_CLOEXEC);
    (void)fcntl(out_pipe[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(out_pipe[1], F_SETFD, FD_CLOEXEC);

    char *owned_env[6] = {NULL};
    size_t owned_env_cnt = 0u;
    char **child_envp = build_child_envp(w, owned_env, &owned_env_cnt);
    char *const sh_argv[] = {(char *)"sh", (char *)"-c", w->work_backend_cmd, NULL};

    pid_t pid = fork();
    if (pid < 0) {
        free_child_envp(child_envp, owned_env, owned_env_cnt);
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);
        (void)worker_emit_text(w, job_id, EGUI_WORKER_EV_ERROR, 0u,
                               "fork() failed for backend command");
        return -1;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        if (dup2(in_pipe[0], STDIN_FILENO) < 0 || dup2(out_pipe[1], STDOUT_FILENO) < 0 ||
            dup2(out_pipe[1], STDERR_FILENO) < 0) {
            _exit(126);
        }
        if (in_pipe[0] > STDERR_FILENO) close(in_pipe[0]);
        if (in_pipe[1] > STDERR_FILENO) close(in_pipe[1]);
        if (out_pipe[0] > STDERR_FILENO) close(out_pipe[0]);
        if (out_pipe[1] > STDERR_FILENO) close(out_pipe[1]);
        if (w->work_cwd[0]) {
            if (chdir(w->work_cwd) != 0) { /* keep parent cwd */
            }
        }
        execve("/bin/sh", sh_argv, child_envp ? child_envp : environ);
        _exit(127);
    }
    (void)setpgid(pid, pid);
    free_child_envp(child_envp, owned_env, owned_env_cnt);

    close(in_pipe[0]);
    close(out_pipe[1]);

    size_t plen = strlen(w->work_prompt);
    if (write_all_fd(in_pipe[1], w->work_prompt, plen)) {
        (void)write_all_fd(in_pipe[1], "\n", 1u);
    }
    bool bidirectional = (strstr(w->work_backend_cmd, "--jsonl") != NULL ||
                          strstr(w->work_backend_cmd, "app-server") != NULL);
    int in_wr_fd = -1;
    if (bidirectional) {
        in_wr_fd = in_pipe[1];
    } else {
        close(in_pipe[1]);
    }

    int fl = fcntl(out_pipe[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(out_pipe[0], F_SETFL, fl | O_NONBLOCK);

    char raw[256];
    char carry[4];
    size_t carry_len = 0u;
    char line_buf[4096];
    size_t line_len = 0u;
    bool discard_jsonl = false;
    bool cancelled = false;

    for (;;) {
        if (worker_is_cancelled(w, job_id)) {
            cancelled = true;
            break;
        }
        struct pollfd pfd;
        pfd.fd = out_pipe[0];
        pfd.events = POLLIN | POLLHUP;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 20);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        if (carry_len > 0u) memcpy(raw, carry, carry_len);
        ssize_t rn = read(out_pipe[0], raw + carry_len, sizeof(raw) - carry_len - 1u);
        if (rn > 0) {
            size_t total = carry_len + (size_t)rn;
            size_t emit_len = utf8_safe_prefix(raw, total);
            carry_len = total - emit_len;
            if (carry_len > 0u) memcpy(carry, raw + emit_len, carry_len);
            raw[emit_len] = '\0';

            size_t off = 0u;
            while (off < emit_len && !cancelled) {
                const char *nl = (const char *)memchr(raw + off, '\n', emit_len - off);
                if (nl) {
                    size_t seg = (size_t)(nl - (raw + off));
                    if (discard_jsonl) {
                        discard_jsonl = false;
                        line_len = 0u;
                        off += seg + 1u;
                        continue;
                    }
                    size_t take = (seg < sizeof(line_buf) - line_len - 1u)
                                      ? seg
                                      : (sizeof(line_buf) - line_len - 1u);
                    if (take > 0u) {
                        memcpy(line_buf + line_len, raw + off, take);
                        line_len += take;
                    }
                    line_buf[line_len] = '\0';
                    bool ok = true;
                    if (!worker_dispatch_jsonl_line(w, job_id, line_buf, in_wr_fd, &ok)) {
                        if (line_len + 1u < sizeof(line_buf)) line_buf[line_len++] = '\n';
                        ok = worker_push_chunked_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA, 0u,
                                                          line_buf, (uint32_t)line_len, 96u, 0u);
                    }
                    line_len = 0u;
                    off += seg + 1u;
                    if (!ok) cancelled = true;
                } else {
                    if (discard_jsonl) break;
                    size_t rem = emit_len - off;
                    if (line_len == 0u && *json_skip_ws(raw + off) != '{') {
                        if (!worker_push_chunked_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA, 0u,
                                                          raw + off, (uint32_t)rem, 96u, 0u)) {
                            cancelled = true;
                        }
                        break;
                    }
                    size_t take = (rem < sizeof(line_buf) - line_len - 1u)
                                      ? rem
                                      : (sizeof(line_buf) - line_len - 1u);
                    if (take > 0u) {
                        memcpy(line_buf + line_len, raw + off, take);
                        line_len += take;
                    }
                    if (line_len + 1u >= sizeof(line_buf)) {
                        /* Discard oversized JSONL objects until newline instead of dumping raw
                         * JSON. */
                        discard_jsonl = true;
                        line_len = 0u;
                    }
                    break;
                }
            }
        } else if (rn == 0) {
            break;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            break;
        }
    }

    if (!cancelled && carry_len > 0u) {
        size_t take = (carry_len < sizeof(line_buf) - line_len - 1u)
                          ? carry_len
                          : (sizeof(line_buf) - line_len - 1u);
        if (take > 0u) {
            memcpy(line_buf + line_len, carry, take);
            line_len += take;
        }
    }
    if (!cancelled && line_len > 0u) {
        line_buf[line_len] = '\0';
        bool ok = true;
        if (!worker_dispatch_jsonl_line(w, job_id, line_buf, in_wr_fd, &ok)) {
            (void)worker_push_chunked_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA, 0u, line_buf,
                                               (uint32_t)line_len, 96u, 0u);
        }
    }

    if (in_wr_fd >= 0) close(in_wr_fd);
    close(out_pipe[0]);
    if (cancelled) {
        if (kill(-pid, SIGTERM) < 0 && errno == ESRCH) (void)kill(pid, SIGTERM);
        int st = 0;
        if (waitpid_nohang_eintr(pid, &st) == 0) {
            SDL_Delay(20u);
            if (waitpid_nohang_eintr(pid, &st) == 0) {
                if (kill(-pid, SIGKILL) < 0 && errno == ESRCH) (void)kill(pid, SIGKILL);
                while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
                }
            }
        }
        return 0;
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    snprintf(w->work_tool_output, sizeof(w->work_tool_output),
             "Backend process exited with status %d", code);
    if (code != 0) {
        (void)worker_emit_text(w, job_id, EGUI_WORKER_EV_ERROR, 0u, w->work_tool_output);
        return -1;
    }
    return worker_emit_text(w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT, (uint8_t)EGUI_DOC_STATUS_OK,
                            w->work_tool_output)
               ? 1
               : 0;
}
#endif

static bool worker_push_chunked_code_blocking(PcWorker *w, uint32_t job_id, uint8_t kind,
                                              uint8_t flags, int32_t code, const char *text,
                                              uint32_t len, uint32_t chunk_bytes,
                                              uint32_t step_delay_ms)
{
    if (!text || len == 0u) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = job_id;
        ev.kind = kind;
        ev.flags = flags;
        ev.code = code;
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
        ev.code = code;
        /* Mark DONE/OK flag on the final chunk of TOOL_OUTPUT so UI switches pill state. */
        ev.flags = (kind == EGUI_WORKER_EV_TOOL_OUTPUT)
                       ? ((end >= len) ? flags : (uint8_t)EGUI_DOC_STATUS_RUNNING)
                       : flags;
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
                 "Command Palette: Ctrl+K | Slash commands: /help /diff /table /verify /theme "
                 "/clear\n"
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
                 "- Routed via `SDL_DROPFILE` -> [drop hook](egui://drop) "
                 "(`pc_set_drop_file_cb()`)\n"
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
                 "> Press Enter to send, Shift+Enter for newline, or Ctrl+Z / Ctrl+Y in the "
                 "composer.\n\n"
                 "- Background thread wakes SDL via `pc_wake()` on every SPSC push\n"
                 "- Code pills copy directly via `SDL_SetClipboardText()`",
                 w->work_prompt);
    }
}

static bool worker_emit_tool_step(PcWorker *w, uint32_t job_id, int32_t tool_id, const char *title,
                                  const char *output, uint32_t step_ms)
{
    GuiWorkerEvent tev;
    memset(&tev, 0, sizeof(tev));
    tev.job_id = job_id;
    tev.kind = EGUI_WORKER_EV_TOOL_START;
    tev.code = tool_id;
    tev.flags = (uint8_t)EGUI_DOC_STATUS_RUNNING;
    size_t tl = strlen(title);
    if (tl >= EGUI_WORKER_CHUNK_CAP) tl = EGUI_WORKER_CHUNK_CAP - 1u;
    tev.len = (uint16_t)tl;
    if (tl > 0u) memcpy(tev.text, title, tl);
    if (!worker_push_blocking(w, job_id, &tev)) return false;
    if (step_ms > 2u && !worker_sleep_cancelable(w, job_id, step_ms * 2u)) return false;
    return worker_push_chunked_code_blocking(
        w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT, (uint8_t)EGUI_DOC_STATUS_OK, tool_id, output,
        (uint32_t)strlen(output), 96u, step_ms > 2u ? step_ms : 0u);
}

static bool worker_run_structured_demo(PcWorker *w, uint32_t job_id, uint32_t variant,
                                       bool mono_loaded, uint32_t step_ms)
{
    worker_build_payload(w, variant, mono_loaded);

    char think_msg[256];
    snprintf(think_msg, sizeof(think_msg),
             "Model=%s · Effort=%s · Sandbox=%s\n"
             "Inspecting workspace files and validating constraints before applying changes.",
             w->work_model[0] ? w->work_model : "Nova-Pro",
             w->work_effort[0] ? w->work_effort : "medium",
             w->work_sandbox[0] ? w->work_sandbox : "workspace-write");
    if (!worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_THINKING, 0u, 0, think_msg,
                                           (uint32_t)strlen(think_msg), 96u,
                                           step_ms > 2u ? step_ms : 0u)) {
        return false;
    }

    static const char k_plan[] = "[x] Inspect workspace symbols and call sites\n"
                                 "[x] Verify zero-malloc / MCU footprint invariants\n"
                                 "[x] Stream diff & markdown summary";
    if (!worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_PLAN, 0u, 0, k_plan,
                                           (uint32_t)(sizeof(k_plan) - 1u), 96u, 0u)) {
        return false;
    }

    if (!worker_emit_tool_step(w, job_id, 1, w->work_tool_title, w->work_tool_output, step_ms)) {
        return false;
    }

    if (strncmp(w->work_prompt, "/approve-demo", 13) == 0 && step_ms > 2u) {
        static const char k_sh_title[] = "shell(\"cmake --build build && ctest\")";
        static const char k_sh_wait[] = "Awaiting sandbox execution approval...";
        GuiWorkerEvent tev;
        memset(&tev, 0, sizeof(tev));
        tev.job_id = job_id;
        tev.kind = EGUI_WORKER_EV_TOOL_START;
        tev.code = 2;
        tev.flags = (uint8_t)EGUI_DOC_STATUS_RUNNING;
        tev.len = (uint16_t)(sizeof(k_sh_title) - 1u);
        memcpy(tev.text, k_sh_title, tev.len);
        if (!worker_push_blocking(w, job_id, &tev)) return false;
        if (!worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT,
                                               (uint8_t)EGUI_DOC_STATUS_RUNNING, 2, k_sh_wait,
                                               (uint32_t)(sizeof(k_sh_wait) - 1u), 96u, 0u)) {
            return false;
        }
        int dec = 0;
        char fb[256];
        if (!worker_wait_approval(w, job_id, 42, "shell: cmake --build build && ctest", &dec, fb,
                                  sizeof(fb))) {
            return false;
        }
        if (dec == 0) {
            const char *rej = fb[0] ? fb : "Command execution rejected by user";
            (void)worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT,
                                                    (uint8_t)EGUI_DOC_STATUS_ERR, 2, rej,
                                                    (uint32_t)strlen(rej), 96u, 0u);
        } else {
            (void)worker_push_chunked_code_blocking(
                w, job_id, EGUI_WORKER_EV_TOOL_OUTPUT, (uint8_t)EGUI_DOC_STATUS_OK, 2,
                "\nApproved -> 100% tests passed", 30u, 96u, 0u);
        }
    } else {
        if (!worker_emit_tool_step(w, job_id, 2, "read_file(\"include/egui/egui_types.h\")",
                                   "\x1b[32mOK\x1b[0m GuiNode <= 40B · CssComputed <= 32B",
                                   step_ms)) {
            return false;
        }
    }

    if (variant == 0u || strncmp(w->work_prompt, "/diff", 5) == 0) {
        static const char k_patch[] = "@@ -1798,3 +1798,4 @@\n"
                                      "     if (follow_bottom && sticky_bottom) {\n"
                                      "-        egui_docview_set_scroll(ctx, dv, max_s);\n"
                                      "+        egui_docview_scroll_to_bottom(ctx, dv);\n"
                                      "+        egui_invalidate_node(ctx, dv);\n"
                                      "     }\n";
        if (!worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_DIFF, 0u, 0, k_patch,
                                               (uint32_t)(sizeof(k_patch) - 1u), 96u, 0u)) {
            return false;
        }
    }

    uint32_t md_len = (uint32_t)strlen(w->work_reply_md);
    uint32_t chunk_sz = (step_ms > 2u) ? 28u : 96u;
    if (!worker_push_chunked_code_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA, 0u, 0,
                                           w->work_reply_md, md_len, chunk_sz, step_ms)) {
        return false;
    }

    GuiWorkerEvent uev;
    memset(&uev, 0, sizeof(uev));
    uev.job_id = job_id;
    uev.kind = EGUI_WORKER_EV_USAGE;
    uev.code = 1480;
    uev.flags = 14u;
    snprintf(uev.text, sizeof(uev.text), "1.5k tok · 14%% ctx");
    uev.len = (uint16_t)strlen(uev.text);
    return worker_push_blocking(w, job_id, &uev);
}

static int pc_worker_thread_fn(void *arg)
{
    PcWorker *w = (PcWorker *)arg;
    for (;;) {
        uint32_t job_id = 0u;
        uint32_t variant = 0u;
        bool mono_loaded = false;
        bool structured_demo = false;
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
        structured_demo = w->pending_structured_demo;
        step_ms = w->step_delay_ms;
        memcpy(w->work_prompt, w->pending_prompt, sizeof(w->work_prompt));
        memcpy(w->work_attach, w->pending_attach, sizeof(w->work_attach));
        memcpy(w->work_model, w->pending_model, sizeof(w->work_model));
        memcpy(w->work_effort, w->pending_effort, sizeof(w->work_effort));
        memcpy(w->work_sandbox, w->pending_sandbox, sizeof(w->work_sandbox));
        memcpy(w->work_cwd, w->pending_cwd, sizeof(w->work_cwd));
        w->work_structured_demo = structured_demo;
        memcpy(w->work_backend_cmd, w->backend_cmd, sizeof(w->work_backend_cmd));
        w->has_pending = false;
        w->busy = true;
        SDL_UnlockMutex(w->req_mu);

        if (worker_is_cancelled(w, job_id)) {
            GuiWorkerEvent cev;
            memset(&cev, 0, sizeof(cev));
            cev.job_id = job_id;
            cev.kind = EGUI_WORKER_EV_CANCELLED;
            while (!egui_worker_queue_push(&w->queue, &cev)) {
                SDL_LockMutex(w->req_mu);
                bool run = w->running;
                SDL_UnlockMutex(w->req_mu);
                if (!run) break;
                SDL_Delay(1u);
            }
            SDL_LockMutex(w->req_mu);
            w->busy = false;
            SDL_UnlockMutex(w->req_mu);
            continue;
        }

        int res = 1;
#if defined(__linux__) || defined(__APPLE__)
        if (w->work_backend_cmd[0] != '\0') {
            res = worker_run_posix_backend(w, job_id);
        } else
#endif
            if (structured_demo) {
            res = worker_run_structured_demo(w, job_id, variant, mono_loaded, step_ms) ? 1 : 0;
        } else {
            worker_build_payload(w, variant, mono_loaded);

            /* Phase 1: Announce tool start */
            GuiWorkerEvent tev;
            memset(&tev, 0, sizeof(tev));
            tev.job_id = job_id;
            tev.kind = EGUI_WORKER_EV_TOOL_START;
            tev.flags = (uint8_t)EGUI_DOC_STATUS_RUNNING;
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
                                                  (uint8_t)EGUI_DOC_STATUS_OK, w->work_tool_output,
                                                  out_len, 96u, step_ms > 2u ? step_ms : 0u);
            }

            /* Phase 3: Stream Markdown deltas cleanly aligned to UTF-8 boundaries */
            if (ok) {
                uint32_t md_len = (uint32_t)strlen(w->work_reply_md);
                uint32_t chunk_sz = (step_ms > 2u) ? 28u : 96u;
                ok = worker_push_chunked_blocking(w, job_id, EGUI_WORKER_EV_TEXT_DELTA, 0u,
                                                  w->work_reply_md, md_len, chunk_sz, step_ms);
            }
            res = ok ? 1 : 0;
        }

        /* Phase 4: Emit terminal event unless ERROR already closed the job */
        if (res >= 0) {
            GuiWorkerEvent fin;
            memset(&fin, 0, sizeof(fin));
            fin.job_id = job_id;
            fin.kind = (res > 0) ? (uint8_t)EGUI_WORKER_EV_DONE : (uint8_t)EGUI_WORKER_EV_CANCELLED;
            while (!egui_worker_queue_push(&w->queue, &fin)) {
                SDL_LockMutex(w->req_mu);
                bool run = w->running;
                SDL_UnlockMutex(w->req_mu);
                if (!run) break;
                SDL_Delay(1u);
            }
        }

        SDL_LockMutex(w->req_mu);
        w->busy = false;
        SDL_UnlockMutex(w->req_mu);
    }
    return 0;
}

bool pc_worker_init(PcWorker *w, GuiWakeFn wake_cb, void *wake_user, uint32_t step_delay_ms)
{
    if (!w) return false;
#if defined(__linux__) || defined(__APPLE__)
    (void)signal(SIGPIPE, SIG_IGN);
#endif
    memset(w, 0, sizeof(*w));
    if (!egui_worker_queue_init(&w->queue, w->slots, PC_WORKER_QUEUE_CAP, wake_cb, wake_user)) {
        return false;
    }
    egui_cancel_init(&w->cancel);
    atomic_init(&w->active_job_id, 0u);
    w->req_mu = SDL_CreateMutex();
    w->req_cv = SDL_CreateCond();
    w->appr_mu = SDL_CreateMutex();
    w->appr_cv = SDL_CreateCond();
    if (!w->req_mu || !w->req_cv || !w->appr_mu || !w->appr_cv) {
        if (w->appr_cv) SDL_DestroyCond(w->appr_cv);
        if (w->appr_mu) SDL_DestroyMutex(w->appr_mu);
        if (w->req_cv) SDL_DestroyCond(w->req_cv);
        if (w->req_mu) SDL_DestroyMutex(w->req_mu);
        memset(w, 0, sizeof(*w));
        return false;
    }
    w->running = true;
    w->step_delay_ms = step_delay_ms;
    w->thread = SDL_CreateThread(pc_worker_thread_fn, "egui_ai_worker", w);
    if (!w->thread) {
        SDL_DestroyCond(w->appr_cv);
        SDL_DestroyMutex(w->appr_mu);
        SDL_DestroyCond(w->req_cv);
        SDL_DestroyMutex(w->req_mu);
        memset(w, 0, sizeof(*w));
        return false;
    }
    return true;
}

void pc_worker_set_backend_cmd(PcWorker *w, const char *cmd)
{
    if (!w || !w->req_mu) return;
    SDL_LockMutex(w->req_mu);
    snprintf(w->backend_cmd, sizeof(w->backend_cmd), "%s", cmd ? cmd : "");
    SDL_UnlockMutex(w->req_mu);
}

void pc_worker_shutdown(PcWorker *w)
{
    if (!w) return;
    if (w->thread) {
        atomic_store_explicit(&w->active_job_id, 0u, memory_order_release);
        egui_cancel_request(&w->cancel);
        if (w->appr_mu && w->appr_cv) {
            SDL_LockMutex(w->appr_mu);
            SDL_CondSignal(w->appr_cv);
            SDL_UnlockMutex(w->appr_mu);
        }
        SDL_LockMutex(w->req_mu);
        w->running = false;
        w->has_pending = false;
        SDL_CondSignal(w->req_cv);
        SDL_UnlockMutex(w->req_mu);
        SDL_WaitThread(w->thread, NULL);
        w->thread = NULL;
    }
    if (w->appr_cv) {
        SDL_DestroyCond(w->appr_cv);
        w->appr_cv = NULL;
    }
    if (w->appr_mu) {
        SDL_DestroyMutex(w->appr_mu);
        w->appr_mu = NULL;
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

uint32_t pc_worker_submit_ex(PcWorker *w, const PcWorkerSubmitOpts *opts)
{
    if (!w || !w->thread || !w->req_mu || !opts) return 0u;
    /* Cancel any prior active job so its worker loop exits promptly. */
    egui_cancel_request(&w->cancel);
    if (w->appr_mu && w->appr_cv) {
        SDL_LockMutex(w->appr_mu);
        SDL_CondSignal(w->appr_cv);
        SDL_UnlockMutex(w->appr_mu);
    }

    SDL_LockMutex(w->req_mu);
    w->next_job_id++;
    if (w->next_job_id == 0u) w->next_job_id = 1u;
    uint32_t job_id = w->next_job_id;

    w->pending_job_id = job_id;
    w->pending_variant = opts->variant;
    w->pending_mono_loaded = opts->mono_loaded;
    w->pending_structured_demo = opts->structured_demo;
    snprintf(w->pending_prompt, sizeof(w->pending_prompt), "%s", opts->prompt ? opts->prompt : "");
    snprintf(w->pending_attach, sizeof(w->pending_attach), "%s",
             opts->attach_paths ? opts->attach_paths : "");
    snprintf(w->pending_model, sizeof(w->pending_model), "%s", opts->model ? opts->model : "");
    snprintf(w->pending_effort, sizeof(w->pending_effort), "%s", opts->effort ? opts->effort : "");
    snprintf(w->pending_sandbox, sizeof(w->pending_sandbox), "%s",
             opts->sandbox ? opts->sandbox : "");
    snprintf(w->pending_cwd, sizeof(w->pending_cwd), "%s", opts->cwd ? opts->cwd : "");
    w->has_pending = true;

    atomic_store_explicit(&w->active_job_id, job_id, memory_order_release);
    egui_cancel_reset(&w->cancel);
    SDL_CondSignal(w->req_cv);
    SDL_UnlockMutex(w->req_mu);
    return job_id;
}

uint32_t pc_worker_submit(PcWorker *w, const char *prompt, const char *attach_path,
                          uint32_t variant, bool mono_loaded)
{
    PcWorkerSubmitOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.prompt = prompt;
    opts.attach_paths = attach_path;
    opts.variant = variant;
    opts.mono_loaded = mono_loaded;
    opts.structured_demo = false;
    return pc_worker_submit_ex(w, &opts);
}

void pc_worker_respond_approval(PcWorker *w, uint32_t job_id, int32_t req_id, int decision,
                                const char *feedback)
{
    if (!w || !w->appr_mu || !w->appr_cv) return;
    SDL_LockMutex(w->appr_mu);
    if (w->appr_waiting && w->appr_job_id == job_id && w->appr_req_id == req_id) {
        w->appr_decision = decision;
        snprintf(w->appr_feedback, sizeof(w->appr_feedback), "%s", feedback ? feedback : "");
        w->appr_ready = true;
        SDL_CondSignal(w->appr_cv);
    }
    SDL_UnlockMutex(w->appr_mu);
}

void pc_worker_reset_session_approval(PcWorker *w)
{
    if (!w || !w->req_mu) return;
    SDL_LockMutex(w->req_mu);
    w->session_auto_approve = false;
    SDL_UnlockMutex(w->req_mu);
}

void pc_worker_cancel(PcWorker *w)
{
    if (!w || !w->req_mu) return;
    atomic_store_explicit(&w->active_job_id, 0u, memory_order_release);
    egui_cancel_request(&w->cancel);
    if (w->appr_mu && w->appr_cv) {
        SDL_LockMutex(w->appr_mu);
        SDL_CondSignal(w->appr_cv);
        SDL_UnlockMutex(w->appr_mu);
    }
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
