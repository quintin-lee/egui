/*
 * agent_store.c - Multi-session, unbounded buffer & JSONL persistence store.
 */
#if (defined(__linux__) || defined(__APPLE__)) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "agent_store.h"
#include "egui/egui_config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#endif

static void safe_copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= cap) len = cap - 1u;
    if (len > 0u) memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool agent_next_cap(uint32_t cur, uint32_t init_cap, size_t elem_size, uint32_t *out_cap)
{
    if (elem_size == 0u || cur > 0x3FFFFFFFu) return false;
    uint32_t nc = (cur == 0u) ? init_cap : (cur * 2u);
    if (nc == 0u || (size_t)nc > SIZE_MAX / elem_size) return false;
    *out_cap = nc;
    return true;
}

void agent_buf_init(AgentBuf *b)
{
    if (!b) return;
    b->data = NULL;
    b->len = 0u;
    b->cap = 0u;
}

void agent_buf_free(AgentBuf *b)
{
    if (!b) return;
    free(b->data);
    b->data = NULL;
    b->len = 0u;
    b->cap = 0u;
}

void agent_buf_clear(AgentBuf *b)
{
    if (!b) return;
    b->len = 0u;
    if (b->data && b->cap > 0u) b->data[0] = '\0';
}

static bool agent_buf_reserve(AgentBuf *b, uint32_t needed)
{
    if (needed <= b->cap) return true;
    uint32_t nc = (b->cap == 0u) ? 256u : b->cap;
    while (nc < needed) {
        if (nc > 0x3FFFFFFFu) {
            nc = needed;
            break;
        }
        nc *= 2u;
    }
    char *nb = (char *)realloc(b->data, (size_t)nc);
    if (!nb) return false;
    b->data = nb;
    b->cap = nc;
    return true;
}

bool agent_buf_set(AgentBuf *b, const char *s, uint32_t len)
{
    if (!b) return false;
    if (!s || len == 0u) {
        agent_buf_clear(b);
        return true;
    }
    if (len >= 0x7FFFFFFFu) return false;
    if (!agent_buf_reserve(b, len + 1u)) return false;
    memcpy(b->data, s, len);
    b->data[len] = '\0';
    b->len = len;
    return true;
}

bool agent_buf_append(AgentBuf *b, const char *s, uint32_t len)
{
    if (!b) return false;
    if (!s || len == 0u) return true;
    if (len >= 0x7FFFFFFFu || b->len > 0x7FFFFFFFu - len - 1u) return false;
    if (!agent_buf_reserve(b, b->len + len + 1u)) return false;
    memcpy(b->data + b->len, s, len);
    b->len += len;
    b->data[b->len] = '\0';
    return true;
}

static void agent_turn_init(AgentTurn *t)
{
    memset(t, 0, sizeof(*t));
    agent_buf_init(&t->user_prompt);
    agent_buf_init(&t->thinking);
    agent_buf_init(&t->plan);
    agent_buf_init(&t->diff_text);
    agent_buf_init(&t->reply_md);
    t->thinking_collapsed = true;
}

static void agent_turn_free(AgentTurn *t)
{
    if (!t) return;
    agent_buf_free(&t->user_prompt);
    agent_buf_free(&t->thinking);
    agent_buf_free(&t->plan);
    for (uint32_t i = 0u; i < t->tool_count; i++) {
        agent_buf_free(&t->tools[i].output);
    }
    free(t->tools);
    t->tools = NULL;
    t->tool_count = 0u;
    t->tool_cap = 0u;
    agent_buf_free(&t->diff_text);
    agent_buf_free(&t->reply_md);
}

static void agent_session_init(AgentSession *s, uint32_t id, const char *title, const char *cwd,
                               const char *branch)
{
    memset(s, 0, sizeof(*s));
    s->id = id;
    safe_copy_str(s->title, sizeof(s->title), title ? title : "New Task");
    safe_copy_str(s->cwd, sizeof(s->cwd), cwd ? cwd : ".");
    safe_copy_str(s->branch, sizeof(s->branch), branch ? branch : "main");
}

static void agent_session_free(AgentSession *s)
{
    if (!s) return;
    for (uint32_t i = 0u; i < s->turn_count; i++) {
        agent_turn_free(&s->turns[i]);
    }
    free(s->turns);
    s->turns = NULL;
    s->turn_count = 0u;
    s->turn_cap = 0u;
}

void agent_store_init(AgentStore *st, const char *state_path, bool persist_enabled)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->next_id = 1u;
    st->persist_enabled = persist_enabled;
    safe_copy_str(st->model, sizeof(st->model), "Nova-Pro");
    safe_copy_str(st->effort, sizeof(st->effort), "medium");
    safe_copy_str(st->sandbox, sizeof(st->sandbox), "workspace-write");
    if (state_path && state_path[0]) {
        safe_copy_str(st->state_path, sizeof(st->state_path), state_path);
    } else if (persist_enabled) {
        const char *home = getenv("HOME");
        if (home && home[0]) {
            snprintf(st->state_path, sizeof(st->state_path),
                     "%.460s/.local/share/egui-agent/sessions.jsonl", home);
        }
    }
}

void agent_store_free(AgentStore *st)
{
    if (!st) return;
    for (uint32_t i = 0u; i < st->count; i++) {
        agent_session_free(&st->sessions[i]);
    }
    free(st->sessions);
    st->sessions = NULL;
    st->count = 0u;
    st->cap = 0u;
    st->active = 0u;
}

AgentSession *agent_store_new_session(AgentStore *st, const char *title, const char *cwd,
                                      const char *branch)
{
    if (!st) return NULL;
    if (st->count >= st->cap) {
        uint32_t nc = 0u;
        if (!agent_next_cap(st->cap, 8u, sizeof(*st->sessions), &nc)) return NULL;
        AgentSession *ns = (AgentSession *)realloc(st->sessions, (size_t)nc * sizeof(*ns));
        if (!ns) return NULL;
        st->sessions = ns;
        st->cap = nc;
    }
    AgentSession *s = &st->sessions[st->count];
    agent_session_init(s, st->next_id++, title, cwd, branch);
    st->active = st->count;
    st->count++;
    return s;
}

bool agent_store_delete_session(AgentStore *st, uint32_t idx)
{
    if (!st || idx >= st->count) return false;
    agent_session_free(&st->sessions[idx]);
    if (idx + 1u < st->count) {
        memmove(&st->sessions[idx], &st->sessions[idx + 1u],
                (size_t)(st->count - idx - 1u) * sizeof(AgentSession));
    }
    st->count--;
    if (st->count == 0u)
        st->active = 0u;
    else if (st->active >= st->count)
        st->active = st->count - 1u;
    else if (st->active > idx)
        st->active--;
    return true;
}

static bool clone_turn(AgentTurn *dst, const AgentTurn *src)
{
    agent_turn_init(dst);
    if (!agent_buf_set(&dst->user_prompt, src->user_prompt.data, src->user_prompt.len) ||
        !agent_buf_set(&dst->thinking, src->thinking.data, src->thinking.len) ||
        !agent_buf_set(&dst->plan, src->plan.data, src->plan.len) ||
        !agent_buf_set(&dst->diff_text, src->diff_text.data, src->diff_text.len) ||
        !agent_buf_set(&dst->reply_md, src->reply_md.data, src->reply_md.len)) {
        return false;
    }
    dst->tokens = src->tokens;
    dst->context_pct = src->context_pct;
    dst->thinking_collapsed = src->thinking_collapsed;
    safe_copy_str(dst->usage_label, sizeof(dst->usage_label), src->usage_label);
    if (src->tool_count > 0u) {
        dst->tools = (AgentToolCall *)calloc(src->tool_count, sizeof(AgentToolCall));
        if (!dst->tools) return false;
        dst->tool_cap = src->tool_count;
        for (uint32_t i = 0u; i < src->tool_count; i++) {
            AgentToolCall *dt = &dst->tools[i];
            const AgentToolCall *st_tc = &src->tools[i];
            dt->id = st_tc->id;
            safe_copy_str(dt->title, sizeof(dt->title), st_tc->title);
            agent_buf_init(&dt->output);
            (void)agent_buf_set(&dt->output, st_tc->output.data, st_tc->output.len);
            dt->status = st_tc->status;
            dt->collapsed = st_tc->collapsed;
            dt->awaiting_approval = false;
            dt->approval_req_id = 0;
            dst->tool_count++;
        }
    }
    return true;
}

AgentSession *agent_store_fork_session(AgentStore *st, uint32_t src_idx)
{
    if (!st || src_idx >= st->count) return NULL;
    /* Copy metadata before array reallocation invalidates src pointer */
    char title[96];
    char cwd[256];
    char branch[64];
    snprintf(title, sizeof(title), "%.88s (fork)", st->sessions[src_idx].title);
    safe_copy_str(cwd, sizeof(cwd), st->sessions[src_idx].cwd);
    safe_copy_str(branch, sizeof(branch), st->sessions[src_idx].branch);

    AgentSession *forked = agent_store_new_session(st, title, cwd, branch);
    if (!forked) return NULL;
    const AgentSession *src = &st->sessions[src_idx];
    for (uint32_t i = 0u; i < src->turn_count; i++) {
        if (forked->turn_count >= forked->turn_cap) {
            uint32_t nc = 0u;
            if (!agent_next_cap(forked->turn_cap, 8u, sizeof(*forked->turns), &nc)) break;
            AgentTurn *nt = (AgentTurn *)realloc(forked->turns, (size_t)nc * sizeof(*nt));
            if (!nt) break;
            forked->turns = nt;
            forked->turn_cap = nc;
        }
        if (!clone_turn(&forked->turns[forked->turn_count], &src->turns[i])) {
            agent_turn_free(&forked->turns[forked->turn_count]);
            break;
        }
        forked->turn_count++;
    }
    return forked;
}

AgentSession *agent_store_find_by_job(AgentStore *st, uint32_t job_id)
{
    if (!st || job_id == 0u) return NULL;
    for (uint32_t i = 0u; i < st->count; i++) {
        if (st->sessions[i].active_job_id == job_id) return &st->sessions[i];
    }
    return NULL;
}

AgentSession *agent_store_active(AgentStore *st)
{
    if (!st || st->count == 0u || st->active >= st->count) return NULL;
    return &st->sessions[st->active];
}

AgentTurn *agent_session_add_turn(AgentSession *sess, const char *user_prompt)
{
    if (!sess) return NULL;
    if (sess->turn_count >= sess->turn_cap) {
        uint32_t nc = 0u;
        if (!agent_next_cap(sess->turn_cap, 8u, sizeof(*sess->turns), &nc)) return NULL;
        AgentTurn *nt = (AgentTurn *)realloc(sess->turns, (size_t)nc * sizeof(*nt));
        if (!nt) return NULL;
        sess->turns = nt;
        sess->turn_cap = nc;
    }
    AgentTurn *t = &sess->turns[sess->turn_count];
    agent_turn_init(t);
    if (user_prompt) {
        (void)agent_buf_set(&t->user_prompt, user_prompt, (uint32_t)strlen(user_prompt));
    }
    sess->turn_count++;
    return t;
}

AgentToolCall *agent_turn_find_or_add_tool(AgentTurn *turn, int32_t tool_id, const char *title)
{
    if (!turn) return NULL;
    if (tool_id != 0) {
        for (uint32_t i = 0u; i < turn->tool_count; i++) {
            if (turn->tools[i].id == tool_id) {
                if (title && title[0]) {
                    safe_copy_str(turn->tools[i].title, sizeof(turn->tools[i].title), title);
                }
                return &turn->tools[i];
            }
        }
    }
    if (turn->tool_count >= turn->tool_cap) {
        uint32_t nc = 0u;
        if (!agent_next_cap(turn->tool_cap, 4u, sizeof(*turn->tools), &nc)) return NULL;
        AgentToolCall *nt = (AgentToolCall *)realloc(turn->tools, (size_t)nc * sizeof(*nt));
        if (!nt) return NULL;
        turn->tools = nt;
        turn->tool_cap = nc;
    }
    AgentToolCall *tc = &turn->tools[turn->tool_count++];
    memset(tc, 0, sizeof(*tc));
    tc->id = tool_id;
    safe_copy_str(tc->title, sizeof(tc->title), title ? title : "tool");
    agent_buf_init(&tc->output);
    tc->status = EGUI_DOC_STATUS_RUNNING;
    return tc;
}

static void write_json_str(FILE *fp, const char *s, uint32_t len)
{
    (void)fputc('"', fp);
    for (uint32_t i = 0u; s && i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            (void)fputc('\\', fp);
            (void)fputc((int)c, fp);
        } else if (c == '\n') {
            (void)fputs("\\n", fp);
        } else if (c == '\r') {
            (void)fputs("\\r", fp);
        } else if (c == '\t') {
            (void)fputs("\\t", fp);
        } else if (c < 0x20u) {
            (void)fprintf(fp, "\\u%04x", (unsigned)c);
        } else {
            (void)fputc((int)c, fp);
        }
    }
    (void)fputc('"', fp);
}

static void ensure_parent_dirs(const char *path)
{
    if (!path || !path[0]) return;
    char tmp[512];
    safe_copy_str(tmp, sizeof(tmp), path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
}

bool agent_store_save(const AgentStore *st)
{
    if (!st || !st->persist_enabled || !st->state_path[0]) return false;
    ensure_parent_dirs(st->state_path);
#if defined(__linux__) || defined(__APPLE__)
    char tmp_path[544];
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%.511s.tmp.XXXXXX", st->state_path);
    if (tn < 0 || (size_t)tn >= sizeof(tmp_path)) return false;
    int fd = mkstemp(tmp_path);
    if (fd < 0) return false;
    FILE *fp = fdopen(fd, "w");
    if (!fp) {
        close(fd);
        (void)unlink(tmp_path);
        return false;
    }
#else
    FILE *fp = fopen(st->state_path, "w");
    if (!fp) return false;
#endif

    (void)fputs("{\"type\":\"meta\",\"active\":", fp);
    (void)fprintf(fp, "%u,\"dark\":%d,\"model\":", (unsigned)st->active, st->dark_theme ? 1 : 0);
    write_json_str(fp, st->model, (uint32_t)strlen(st->model));
    (void)fputs(",\"effort\":", fp);
    write_json_str(fp, st->effort, (uint32_t)strlen(st->effort));
    (void)fputs(",\"sandbox\":", fp);
    write_json_str(fp, st->sandbox, (uint32_t)strlen(st->sandbox));
    (void)fputs("}\n", fp);

    for (uint32_t i = 0u; i < st->count; i++) {
        const AgentSession *s = &st->sessions[i];
        (void)fputs("{\"type\":\"session\",\"id\":", fp);
        (void)fprintf(fp, "%u,\"title\":", (unsigned)s->id);
        write_json_str(fp, s->title, (uint32_t)strlen(s->title));
        (void)fputs(",\"cwd\":", fp);
        write_json_str(fp, s->cwd, (uint32_t)strlen(s->cwd));
        (void)fputs(",\"branch\":", fp);
        write_json_str(fp, s->branch, (uint32_t)strlen(s->branch));
        (void)fputs(",\"turns\":[", fp);
        for (uint32_t ti = 0u; ti < s->turn_count; ti++) {
            const AgentTurn *t = &s->turns[ti];
            if (ti > 0u) (void)fputc(',', fp);
            (void)fputs("{\"prompt\":", fp);
            write_json_str(fp, t->user_prompt.data, t->user_prompt.len);
            (void)fputs(",\"thinking\":", fp);
            write_json_str(fp, t->thinking.data, t->thinking.len);
            (void)fputs(",\"plan\":", fp);
            write_json_str(fp, t->plan.data, t->plan.len);
            (void)fputs(",\"diff\":", fp);
            write_json_str(fp, t->diff_text.data, t->diff_text.len);
            (void)fputs(",\"reply\":", fp);
            write_json_str(fp, t->reply_md.data, t->reply_md.len);
            (void)fprintf(fp, ",\"tokens\":%u,\"ctx_pct\":%u,\"usage\":", (unsigned)t->tokens,
                          (unsigned)t->context_pct);
            write_json_str(fp, t->usage_label, (uint32_t)strlen(t->usage_label));
            (void)fputs(",\"tools\":[", fp);
            for (uint32_t k = 0u; k < t->tool_count; k++) {
                const AgentToolCall *tc = &t->tools[k];
                if (k > 0u) (void)fputc(',', fp);
                (void)fprintf(fp,
                              "{\"id\":%d,\"status\":%u,\"collapsed\":%d,\"title\":", (int)tc->id,
                              (unsigned)tc->status, tc->collapsed ? 1 : 0);
                write_json_str(fp, tc->title, (uint32_t)strlen(tc->title));
                (void)fputs(",\"output\":", fp);
                write_json_str(fp, tc->output.data, tc->output.len);
                (void)fputc('}', fp);
            }
            (void)fputs("]}", fp);
        }
        (void)fputs("]}\n", fp);
    }

#if defined(__linux__) || defined(__APPLE__)
    bool ok = (ferror(fp) == 0) && (fflush(fp) == 0) && (fsync(fileno(fp)) == 0);
    if (fclose(fp) != 0) ok = false;
    if (!ok || rename(tmp_path, st->state_path) != 0) {
        (void)unlink(tmp_path);
        return false;
    }
    return true;
#else
    bool ok = (ferror(fp) == 0) && (fflush(fp) == 0);
    if (fclose(fp) != 0) ok = false;
    return ok;
#endif
}

/* ---- minimal streaming JSON parser for loading sessions.jsonl ---- */

static const char *p_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

static bool p_str_buf(const char **pp, AgentBuf *out)
{
    const char *p = p_ws(*pp);
    if (*p != '"') return false;
    p++;
    agent_buf_clear(out);
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && *p) {
            char e = *p++;
            if (e == 'n')
                ch = '\n';
            else if (e == 'r')
                ch = '\r';
            else if (e == 't')
                ch = '\t';
            else if (e == 'b')
                ch = '\b';
            else if (e == 'f')
                ch = '\f';
            else if (e == 'u' && p[0] && p[1] && p[2] && p[3]) {
                unsigned code = 0u;
                for (int k = 0; k < 4; k++) {
                    char hx = p[k];
                    unsigned d;
                    if (hx >= '0' && hx <= '9')
                        d = (unsigned)(hx - '0');
                    else if (hx >= 'a' && hx <= 'f')
                        d = (unsigned)(hx - 'a' + 10);
                    else if (hx >= 'A' && hx <= 'F')
                        d = (unsigned)(hx - 'A' + 10);
                    else {
                        agent_buf_clear(out);
                        return false;
                    }
                    code = (code << 4) | d;
                }
                p += 4;
                if (code == 0u) {
                    agent_buf_clear(out);
                    return false;
                }
                if (code < 0x80u) {
                    char b = (char)code;
                    if (!agent_buf_append(out, &b, 1u)) {
                        agent_buf_clear(out);
                        return false;
                    }
                } else if (code < 0x800u) {
                    char b[2] = {(char)(0xC0u | (code >> 6)), (char)(0x80u | (code & 0x3Fu))};
                    if (!agent_buf_append(out, b, 2u)) {
                        agent_buf_clear(out);
                        return false;
                    }
                } else {
                    char b[3] = {(char)(0xE0u | (code >> 12)),
                                 (char)(0x80u | ((code >> 6) & 0x3Fu)),
                                 (char)(0x80u | (code & 0x3Fu))};
                    if (!agent_buf_append(out, b, 3u)) {
                        agent_buf_clear(out);
                        return false;
                    }
                }
                continue;
            } else {
                ch = e;
            }
        }
        if (!agent_buf_append(out, &ch, 1u)) {
            agent_buf_clear(out);
            return false;
        }
    }
    if (*p == '"') p++;
    *pp = p;
    return true;
}

static bool p_str_fixed(const char **pp, char *dst, size_t cap, AgentBuf *scratch)
{
    if (!p_str_buf(pp, scratch)) return false;
    safe_copy_str(dst, cap, scratch->data ? scratch->data : "");
    return true;
}

static bool p_int(const char **pp, long *out)
{
    const char *p = p_ws(*pp);
    if (*p != '-' && !isdigit((unsigned char)*p)) return false;
    char *ep = NULL;
    long v = strtol(p, &ep, 10);
    if (ep == p) return false;
    *out = v;
    *pp = ep;
    return true;
}

static const char *p_skip(const char *p)
{
    p = p_ws(p);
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
        char o = *p++;
        char c = (o == '{') ? '}' : ']';
        int d = 1;
        while (*p && d > 0) {
            if (*p == '"') {
                p = p_skip(p);
                continue;
            }
            if (*p == o)
                d++;
            else if (*p == c)
                d--;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']')
        p++;
    return p;
}

static bool parse_tool_obj(const char **pp, AgentTurn *turn, AgentBuf *scratch)
{
    const char *p = p_ws(*pp);
    if (*p != '{') return false;
    p++;
    long tid = 0, status = EGUI_DOC_STATUS_OK, collapsed = 0;
    char title[128] = "tool";
    AgentBuf out;
    agent_buf_init(&out);

    while (*p) {
        p = p_ws(p);
        if (*p == '}') {
            p++;
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        const char *iter_start = p;
        if (!p_str_buf(&p, scratch)) break;
        char key[32];
        safe_copy_str(key, sizeof(key), scratch->data ? scratch->data : "");
        p = p_ws(p);
        if (*p == ':') p++;
        bool ok = false;
        if (strcmp(key, "id") == 0)
            ok = p_int(&p, &tid);
        else if (strcmp(key, "status") == 0)
            ok = p_int(&p, &status);
        else if (strcmp(key, "collapsed") == 0)
            ok = p_int(&p, &collapsed);
        else if (strcmp(key, "title") == 0)
            ok = p_str_fixed(&p, title, sizeof(title), scratch);
        else if (strcmp(key, "output") == 0)
            ok = p_str_buf(&p, &out);
        if (!ok) p = p_skip(p);
        if (p <= iter_start) break;
    }
    AgentToolCall *tc = agent_turn_find_or_add_tool(turn, (int32_t)tid, title);
    if (tc) {
        tc->status = (uint16_t)status;
        tc->collapsed = (collapsed != 0);
        (void)agent_buf_set(&tc->output, out.data, out.len);
    }
    agent_buf_free(&out);
    *pp = p;
    return true;
}

static bool parse_turn_obj(const char **pp, AgentSession *sess, AgentBuf *scratch)
{
    const char *p = p_ws(*pp);
    if (*p != '{') return false;
    p++;
    AgentTurn *t = agent_session_add_turn(sess, "");
    if (!t) {
        *pp = p_skip(*pp);
        return false;
    }

    while (*p) {
        p = p_ws(p);
        if (*p == '}') {
            p++;
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        const char *iter_start = p;
        if (!p_str_buf(&p, scratch)) break;
        char key[32];
        safe_copy_str(key, sizeof(key), scratch->data ? scratch->data : "");
        p = p_ws(p);
        if (*p == ':') p++;
        bool ok = false;
        if (strcmp(key, "prompt") == 0)
            ok = p_str_buf(&p, &t->user_prompt);
        else if (strcmp(key, "thinking") == 0)
            ok = p_str_buf(&p, &t->thinking);
        else if (strcmp(key, "plan") == 0)
            ok = p_str_buf(&p, &t->plan);
        else if (strcmp(key, "diff") == 0)
            ok = p_str_buf(&p, &t->diff_text);
        else if (strcmp(key, "reply") == 0)
            ok = p_str_buf(&p, &t->reply_md);
        else if (strcmp(key, "usage") == 0)
            ok = p_str_fixed(&p, t->usage_label, sizeof(t->usage_label), scratch);
        else if (strcmp(key, "tokens") == 0) {
            long v = 0;
            ok = p_int(&p, &v);
            if (ok) t->tokens = (uint32_t)v;
        } else if (strcmp(key, "ctx_pct") == 0) {
            long v = 0;
            ok = p_int(&p, &v);
            if (ok) t->context_pct = (uint8_t)v;
        } else if (strcmp(key, "tools") == 0) {
            p = p_ws(p);
            if (*p == '[') {
                p++;
                while (*p) {
                    p = p_ws(p);
                    if (*p == ']') {
                        p++;
                        break;
                    }
                    if (*p == ',') {
                        p++;
                        continue;
                    }
                    const char *el_start = p;
                    if (!parse_tool_obj(&p, t, scratch)) p = p_skip(p);
                    if (p <= el_start) break;
                }
                ok = true;
            }
        }
        if (!ok) p = p_skip(p);
        if (p <= iter_start) break;
    }
    *pp = p;
    return true;
}

static bool read_line_alloc(FILE *fp, AgentBuf *line)
{
    static const uint32_t k_max_line = 4u * 1024u * 1024u;
    agent_buf_clear(line);
    char chunk[1024];
    bool any = false;
    bool overflow = false;
    while (fgets(chunk, sizeof(chunk), fp) != NULL) {
        any = true;
        uint32_t n = (uint32_t)strlen(chunk);
        if (!overflow) {
            if (n > k_max_line || line->len > k_max_line - n || !agent_buf_append(line, chunk, n)) {
                overflow = true;
                agent_buf_clear(line);
            }
        }
        if (n > 0u && chunk[n - 1u] == '\n') break;
    }
    return any;
}

bool agent_store_load(AgentStore *st)
{
    if (!st || !st->persist_enabled || !st->state_path[0]) return false;
    FILE *fp = fopen(st->state_path, "r");
    if (!fp) return false;

    AgentBuf line, scratch;
    agent_buf_init(&line);
    agent_buf_init(&scratch);
    long loaded_active = 0;
    bool loaded_any = false;

    while (read_line_alloc(fp, &line)) {
        const char *p = p_ws(line.data ? line.data : "");
        if (*p != '{') continue;
        p++;
        char rec_type[32] = "";
        long active_v = 0, dark_v = 0, id_v = 0;
        char title[96] = "Session", cwd[256] = ".", branch[64] = "main";
        const char *turns_pos = NULL;

        while (*p) {
            p = p_ws(p);
            if (*p == '}') {
                p++;
                break;
            }
            if (*p == ',') {
                p++;
                continue;
            }
            const char *iter_start = p;
            if (!p_str_buf(&p, &scratch)) break;
            char key[32];
            safe_copy_str(key, sizeof(key), scratch.data ? scratch.data : "");
            p = p_ws(p);
            if (*p == ':') p++;
            bool ok = false;
            if (strcmp(key, "type") == 0) {
                ok = p_str_fixed(&p, rec_type, sizeof(rec_type), &scratch);
            } else if (strcmp(key, "active") == 0) {
                ok = p_int(&p, &active_v);
                if (ok) loaded_active = active_v;
            } else if (strcmp(key, "dark") == 0) {
                ok = p_int(&p, &dark_v);
                if (ok) st->dark_theme = (dark_v != 0);
            } else if (strcmp(key, "model") == 0) {
                ok = p_str_fixed(&p, st->model, sizeof(st->model), &scratch);
            } else if (strcmp(key, "effort") == 0) {
                ok = p_str_fixed(&p, st->effort, sizeof(st->effort), &scratch);
            } else if (strcmp(key, "sandbox") == 0) {
                ok = p_str_fixed(&p, st->sandbox, sizeof(st->sandbox), &scratch);
            } else if (strcmp(key, "id") == 0) {
                ok = p_int(&p, &id_v);
            } else if (strcmp(key, "title") == 0) {
                ok = p_str_fixed(&p, title, sizeof(title), &scratch);
            } else if (strcmp(key, "cwd") == 0) {
                ok = p_str_fixed(&p, cwd, sizeof(cwd), &scratch);
            } else if (strcmp(key, "branch") == 0) {
                ok = p_str_fixed(&p, branch, sizeof(branch), &scratch);
            } else if (strcmp(key, "turns") == 0) {
                turns_pos = p_ws(p);
                p = p_skip(p);
                ok = true;
            }
            if (!ok) p = p_skip(p);
            if (p <= iter_start) break;
        }

        if (strcmp(rec_type, "session") == 0 && turns_pos != NULL) {
            AgentSession *cur_sess = agent_store_new_session(st, title, cwd, branch);
            if (cur_sess) {
                if (id_v > 0) {
                    cur_sess->id = (uint32_t)id_v;
                    if (st->next_id <= (uint32_t)id_v) st->next_id = (uint32_t)id_v + 1u;
                }
                cur_sess->run_state = AGENT_RUN_DONE;
                loaded_any = true;
                if (*turns_pos == '[') {
                    const char *tp = turns_pos + 1;
                    while (*tp) {
                        tp = p_ws(tp);
                        if (*tp == ']') break;
                        if (*tp == ',') {
                            tp++;
                            continue;
                        }
                        const char *el_start = tp;
                        if (!parse_turn_obj(&tp, cur_sess, &scratch)) tp = p_skip(tp);
                        if (tp <= el_start) break;
                    }
                }
            }
        }
    }

    if (loaded_any && loaded_active >= 0 && (uint32_t)loaded_active < st->count) {
        st->active = (uint32_t)loaded_active;
    }
    agent_buf_free(&scratch);
    agent_buf_free(&line);
    (void)fclose(fp);
    return loaded_any;
}
