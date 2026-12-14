/*
 * examples/codex_agent/agent_main.c - Codex-style AI agent desktop for eGUI.
 *
 * Modeled on the OpenAI Codex *web/desktop* UI (not the terminal):
 *   - centered single-column conversation stream (bubble-style user/agent
 *     messages), light card aesthetic, rounded corners
 *   - left collapsible session sidebar with history list + "New task" button
 *   - top model picker (select) + status LED / spinner
 *   - agent tool-call cards (collapsible running/ok/err pills) and streaming
 *     Markdown rendered incrementally by the zero-malloc SPSC worker
 *   - bottom composer: multi-line textarea, Enter=submit / Shift+Enter=newline,
 *     `/` slash-command + `@` file-mention autocomplete, circular send button
 *
 * Reuses the shared pc_worker.{h,c} SDL2 background-thread AI stack and the
 * pc_port desktop port; compiles its own two Codex-styled CSS sheets.
 */
#include "egui/egui.h"
#include "egui/async.h"
#include "egui/ft.h"
#include "agent_style_light.h"
#include "agent_style_dark.h"
#include "font_ui.h"
#include "pc_port.h"
#include "pc_worker.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define AGENT_MAX_TURNS  8u
#define AGENT_MAX_BLOCKS 128u
#define AGENT_MODEL      "GPT-5-Codex"
#define AGENT_WORKDIR    "~/workspace/source/c/egui"

static GuiCtx g_ctx;
static EguiFtEngine *g_ft;
static bool g_dark;
static bool g_headless_mode;
static bool g_borderless_mode;
static GuiIdx g_theme_btn = EGUI_NULL_IDX;
static GuiIdx g_attach_btn = EGUI_NULL_IDX;

/* composer / palette / status buffers (caller-owned, zero heap) */
static char g_prompt_buf[1024];
static char g_attach_path[256];
static char g_attach_label[64];
static char g_mention_label[72];
static char g_mention_insert[76];
static char g_copy_buf[2048];
static char g_status_buf[128] =
    "Ready · / 斜杠命令 · @ 文件提及 · Ctrl+K 面板 · Enter 发送";

/* streaming session state */
typedef struct {
    char user_prompt[512];
    char tool_title[96];
    char tool_output[384];
    char reply_md[2048];
    uint32_t reply_full_len;
    uint32_t reply_visible_len;
    uint16_t tool_status;
    bool tool_collapsed_default;
} AgentTurn;

static AgentTurn g_turns[AGENT_MAX_TURNS];
static uint32_t g_turn_count;
static GuiDocBlock g_blocks[AGENT_MAX_BLOCKS];
static uint32_t g_block_count;
static bool g_blocks_bound;
static bool g_streaming;
static uint32_t g_demo_seq;
static PcWorker g_worker;
static uint32_t g_active_job_id;

/* sidebar session history (zero-malloc, fixed slots) */
#define AGENT_SESS_SLOTS 8u
typedef struct {
    char title[48];
    GuiIdx row;
} AgentSess;
static AgentSess g_sessions[AGENT_SESS_SLOTS];
static uint32_t g_session_count;

/* node handles */
static GuiIdx g_docview, g_prompt, g_status_label;
static GuiIdx g_send_btn, g_stop_btn, g_attach_chip, g_status_led;
static GuiIdx g_model_sel, g_newtask_btn, g_sidebar, g_sandbox_chip;
static GuiIdx g_cmd_btn, g_bottom_btn, g_sidebar_btn, g_tree, g_sidebar_div;
static bool g_sidebar_visible = true;
static uint32_t g_active_sess = 0u;
static uint32_t g_preview_px[48 * 24];
static GuiImage g_preview_img;

/* autocomplete scratch */
enum { AC_NONE = 0, AC_SLASH = 1, AC_MENTION = 2 };
static uint8_t g_ac_mode;
static uint16_t g_ac_start;
static uint16_t g_ac_end;
static bool g_ac_suppress;

static void toggle_theme(void);
static void on_cmd_select(uint16_t item_idx, uint32_t id, void *user);
static void on_newtask_click(GuiIdx node, void *user);
static void on_stop_click(GuiIdx node, void *user);
static void on_bottom_click(GuiIdx node, void *user);

/* ============================ small helpers ============================ */

static const char *agent_basename(const char *path)
{
    if (!path) return "";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base[0] ? base : path;
}

static void set_status(const char *msg)
{
    snprintf(g_status_buf, sizeof(g_status_buf), "%s", msg ? msg : "");
    if (g_status_label != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_status_label, g_status_buf);
}

static void set_streaming_ui(bool streaming)
{
    g_streaming = streaming;
    if (g_stop_btn != EGUI_NULL_IDX) egui_set_state(&g_ctx, g_stop_btn, ST_DISABLED, !streaming);
}

/* rebuild the virtualized DocView block list from the turn ring */
static void rebuild_blocks(bool follow_bottom)
{
    if (g_docview == EGUI_NULL_IDX) return;
    uint32_t n = 0u;
    for (uint32_t t = 0u; t < g_turn_count && n < AGENT_MAX_BLOCKS; t++) {
        const AgentTurn *turn = &g_turns[t];
        if (t > 0u && n < AGENT_MAX_BLOCKS) {
            GuiDocBlock *b = &g_blocks[n++];
            memset(b, 0, sizeof(*b));
            b->kind = EGUI_DOC_DIVIDER;
        }
        if (n < AGENT_MAX_BLOCKS) {
            GuiDocBlock *b = &g_blocks[n++];
            memset(b, 0, sizeof(*b));
            b->kind = EGUI_DOC_PARAGRAPH;
            b->flags = (uint16_t)(EGUI_DOC_ROLE_USER | EGUI_DOC_PLAIN_TEXT);
            b->text = turn->user_prompt;
            b->text_len = (uint32_t)strlen(turn->user_prompt);
        }
        if (turn->tool_title[0] && n < AGENT_MAX_BLOCKS) {
            static const GuiDocAction k_tool_acts[2] = {
                { "Reject",  2u, EGUI_DOC_ACT_DANGER,  0u },
                { "Approve", 1u, EGUI_DOC_ACT_PRIMARY, 0u }
            };
            GuiDocBlock *b = &g_blocks[n++];
            memset(b, 0, sizeof(*b));
            b->kind = EGUI_DOC_TOOL_CALL;
            b->flags = (uint16_t)(turn->tool_status | EGUI_DOC_ANSI |
                                  (turn->tool_collapsed_default ? EGUI_DOC_COLLAPSED : 0u));
            b->title = turn->tool_title;
            b->title_len = (uint16_t)strlen(turn->tool_title);
            b->text = turn->tool_output;
            b->text_len = (uint32_t)strlen(turn->tool_output);
            b->id = t;
            if (t + 1u == g_turn_count) {
                b->actions = k_tool_acts;
                b->action_count = 2u;
            }
        }
        if (turn->reply_visible_len > 0u && n < AGENT_MAX_BLOCKS) {
            uint32_t parsed = egui_md_parse_blocks(turn->reply_md, turn->reply_visible_len,
                                                   &g_blocks[n], AGENT_MAX_BLOCKS - n);
            n += parsed;
        }
        if (t == 0u && n < AGENT_MAX_BLOCKS && g_preview_img.pixels != NULL) {
            GuiDocBlock *ib = &g_blocks[n++];
            memset(ib, 0, sizeof(*ib));
            ib->kind = EGUI_DOC_IMAGE;
            ib->title = "Rendered UI Snapshot (48x24 ARGB8888)";
            ib->title_len = (uint16_t)strlen(ib->title);
            ib->id = 900u;
            ib->image = &g_preview_img;
        }
    }
    if (!g_blocks_bound || n != g_block_count) {
        g_block_count = n;
        g_blocks_bound = true;
        egui_docview_set_blocks(&g_ctx, g_docview, g_blocks, g_block_count);
    } else {
        egui_docview_notify_changed(&g_ctx, g_docview, follow_bottom);
    }
}

/* ============================ seed + worker ============================ */

static void seed_welcome(void)
{
    pc_worker_cancel(&g_worker);
    g_active_job_id = 0u;
    set_streaming_ui(false);
    g_turn_count = 1u;
    g_blocks_bound = false;
    g_demo_seq = 0u;
    AgentTurn *t0 = &g_turns[0];
    memset(t0, 0, sizeof(*t0));
    snprintf(t0->user_prompt, sizeof(t0->user_prompt), "%s",
             "Explain this repository's zero-malloc architecture in Codex style.");
    snprintf(t0->tool_title, sizeof(t0->tool_title), "%s",
             "apply_patch(\"src/core/egui_core.c\")");
    snprintf(t0->tool_output, sizeof(t0->tool_output), "%s",
             "\x1b[32mPASS\x1b[0m static node pool + O(1) free list verified\n"
             "\x1b[36mINFO\x1b[0m Lines changed: +0 -0 · 0 malloc · 0 float\n"
             "\x1b[33mBUDGET\x1b[0m GuiNode <= 40B, CssComputed <= 32B");
    snprintf(t0->reply_md, sizeof(t0->reply_md), "%s",
             "# Codex · eGUI Session\n"
             "Streaming through the **lock-free SPSC** ring, rendered with *incremental* Markdown.\n\n"
             "> Tool cards support ANSI colors, inline Approve/Reject actions, and syntax highlighting.\n\n"
             "- `src/core/egui_core.c`: static node pool, O(1) free list, zero heap\n"
             "- `src/core/egui_layout.c`: integer flexbox, no float, auto-grow composer\n"
             "- `src/async/egui_async.c`: `_Atomic` SPSC queue + cooperative cancel token\n\n"
             "| Component | Allocation | Budget |\n"
             "| :--- | :---: | :---: |\n"
             "| `GuiNode` | static pool | <= 40 B |\n"
             "| `CssComputed` | caller stack | <= 32 B |\n"
             "| `SPSC ring` | caller slots | 0 malloc |\n\n"
             "```c\n"
             "/* Zero-malloc SPSC event drain on the GUI thread */\n"
             "egui_worker_queue_poll(&w->queue, 32u, on_worker_event, ctx);\n"
             "```");
    t0->reply_full_len = (uint32_t)strlen(t0->reply_md);
    t0->reply_visible_len = t0->reply_full_len;
    t0->tool_status = EGUI_DOC_STATUS_OK;
    t0->tool_collapsed_default = false;
    if (g_docview != EGUI_NULL_IDX) {
        egui_docview_set_flags(&g_ctx, g_docview,
                               (uint8_t)(EGUI_DOCVIEW_SELECTABLE |
                                         EGUI_DOCVIEW_SMOOTH_SCROLL));
    }
    rebuild_blocks(false);
    if (g_docview != EGUI_NULL_IDX) egui_docview_set_scroll(&g_ctx, g_docview, 0);
    set_status("Ready · Enter 发送 · Shift+Enter 换行 · 拖拽文件可直接附加");
}

static void on_worker_wake(void *user)
{
    (void)user;
    pc_wake();
}

static void append_bounded(char *dst, uint32_t cap, uint32_t *io_len,
                           const char *src, uint16_t src_len)
{
    if (!dst || !io_len || !src || src_len == 0u || cap <= 1u) return;
    uint32_t cur = *io_len;
    if (cur >= cap - 1u) return;
    uint32_t avail = (cap - 1u) - cur;
    uint32_t copy = (src_len < avail) ? (uint32_t)src_len : avail;
    memcpy(dst + cur, src, copy);
    cur += copy;
    dst[cur] = '\0';
    *io_len = cur;
}

typedef struct {
    bool changed;
} DrainCtx;

static void on_worker_event(const GuiWorkerEvent *ev, void *user)
{
    DrainCtx *dc = (DrainCtx *)user;
    if (!ev || ev->job_id == 0u || ev->job_id != g_active_job_id) return;
    if (g_turn_count == 0u) return;
    AgentTurn *t = &g_turns[g_turn_count - 1u];

    switch (ev->kind) {
    case EGUI_WORKER_EV_TOOL_START:
        snprintf(t->tool_title, sizeof(t->tool_title), "%.*s", (int)ev->len, ev->text);
        t->tool_output[0] = '\0';
        t->tool_status = (ev->flags != 0u) ? ev->flags : (uint8_t)EGUI_DOC_STATUS_RUNNING;
        if (dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_TOOL_OUTPUT: {
        uint32_t cur = (uint32_t)strlen(t->tool_output);
        append_bounded(t->tool_output, (uint32_t)sizeof(t->tool_output), &cur, ev->text, ev->len);
        if (ev->flags != 0u) t->tool_status = ev->flags;
        if (dc) dc->changed = true;
        break;
    }
    case EGUI_WORKER_EV_TEXT_DELTA: {
        uint32_t cur = t->reply_visible_len;
        append_bounded(t->reply_md, (uint32_t)sizeof(t->reply_md), &cur, ev->text, ev->len);
        t->reply_visible_len = cur;
        t->reply_full_len = cur;
        if (dc) dc->changed = true;
        break;
    }
    case EGUI_WORKER_EV_STATUS:
        if (ev->len > 0u) set_status(ev->text);
        break;
    case EGUI_WORKER_EV_DONE:
        t->tool_status = EGUI_DOC_STATUS_OK;
        g_active_job_id = 0u;
        set_streaming_ui(false);
        set_status("Ready · 流式回复完成 · 可拖拽选择并 Ctrl+C 复制");
        if (dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_CANCELLED:
        if (t->tool_status == EGUI_DOC_STATUS_RUNNING) t->tool_status = EGUI_DOC_STATUS_OK;
        g_active_job_id = 0u;
        set_streaming_ui(false);
        set_status("已中止 · 点击发送继续新的请求");
        if (dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_ERROR:
        t->tool_status = EGUI_DOC_STATUS_ERR;
        if (ev->len > 0u) {
            uint32_t cur = (uint32_t)strlen(t->tool_output);
            append_bounded(t->tool_output, (uint32_t)sizeof(t->tool_output), &cur,
                          ev->text, ev->len);
        }
        g_active_job_id = 0u;
        set_streaming_ui(false);
        set_status("Worker error · 后台任务出错");
        if (dc) dc->changed = true;
        break;
    default:
        break;
    }
}

static bool drain_worker_events(void)
{
    DrainCtx dc = { false };
    uint32_t n = egui_worker_queue_poll(&g_worker.queue, 32u, on_worker_event, &dc);
    if (dc.changed) {
        rebuild_blocks(true);
        return true;
    }
    return n > 0u;
}

/* ============================ slash commands + submit ============================ */

static void refresh_sessions_ui(void)
{
    for (uint32_t i = 0u; i < AGENT_SESS_SLOTS; i++) {
        if (g_sessions[i].row == EGUI_NULL_IDX) continue;
        bool vis = (i < g_session_count);
        egui_set_visible(&g_ctx, g_sessions[i].row, vis);
        if (vis) {
            egui_set_text(&g_ctx, g_sessions[i].row, g_sessions[i].title);
            egui_set_state(&g_ctx, g_sessions[i].row, ST_CHECKED, i == g_active_sess);
        }
    }
}

static void add_session(const char *title)
{
    if (g_session_count >= AGENT_SESS_SLOTS) {
        memmove(&g_sessions[0], &g_sessions[1],
                (AGENT_SESS_SLOTS - 1u) * sizeof(g_sessions[0]));
        g_session_count = AGENT_SESS_SLOTS - 1u;
    }
    snprintf(g_sessions[g_session_count].title, sizeof(g_sessions[0].title), "%.38s",
             title ? title : "Task");
    g_active_sess = g_session_count;
    g_session_count++;
    refresh_sessions_ui();
}

static void on_session_click(GuiIdx node, void *user)
{
    (void)user;
    for (uint32_t i = 0u; i < g_session_count; i++) {
        if (g_sessions[i].row == node) {
            g_active_sess = i;
            refresh_sessions_ui();
            char msg[80];
            snprintf(msg, sizeof(msg), "Session: %.44s", g_sessions[i].title);
            set_status(msg);
            break;
        }
    }
}

static void submit_prompt(const char *raw)
{
    char trimmed[512];
    size_t len = raw ? strlen(raw) : 0u;
    size_t start = 0u;
    while (start < len && isspace((unsigned char)raw[start])) start++;
    while (len > start && isspace((unsigned char)raw[len - 1u])) len--;
    size_t tlen = len - start;
    if (tlen >= sizeof(trimmed)) tlen = sizeof(trimmed) - 1u;
    if (tlen > 0u) memcpy(trimmed, raw + start, tlen);
    trimmed[tlen] = '\0';

    if (strcmp(trimmed, "/clear") == 0) {
        g_attach_path[0] = '\0';
        if (g_attach_chip != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_attach_chip, false);
        if (g_prompt != EGUI_NULL_IDX) {
            egui_textarea_set_text(&g_ctx, g_prompt, "");
            egui_textarea_clear_history(&g_ctx, g_prompt);
        }
        seed_welcome();
        set_status("会话已重置 · Session cleared");
        return;
    }
    if (strcmp(trimmed, "/theme") == 0) {
        if (g_prompt != EGUI_NULL_IDX) {
            egui_textarea_set_text(&g_ctx, g_prompt, "");
            egui_textarea_clear_history(&g_ctx, g_prompt);
        }
        toggle_theme();
        return;
    }

    if (trimmed[0] == '\0' && g_attach_path[0] == '\0') {
        set_status("请输入指令或拖入文件 · Enter a prompt or drop a file");
        return;
    }
    if (trimmed[0] == '\0') {
        snprintf(trimmed, sizeof(trimmed), "Inspect attached file and summarize key points.");
    }

    if (g_streaming) {
        pc_worker_cancel(&g_worker);
        g_active_job_id = 0u;
        if (g_turn_count > 0u) g_turns[g_turn_count - 1u].tool_status = EGUI_DOC_STATUS_OK;
    }

    if (g_turn_count >= AGENT_MAX_TURNS) {
        memmove(&g_turns[0], &g_turns[1], (AGENT_MAX_TURNS - 1u) * sizeof(AgentTurn));
        g_turn_count = AGENT_MAX_TURNS - 1u;
        g_blocks_bound = false;
    }
    AgentTurn *nt = &g_turns[g_turn_count++];
    memset(nt, 0, sizeof(*nt));

    char att_copy[256];
    snprintf(att_copy, sizeof(att_copy), "%s", g_attach_path);
    const char *att_base = att_copy[0] ? agent_basename(att_copy) : NULL;
    if (att_base) {
        snprintf(nt->user_prompt, sizeof(nt->user_prompt), "%.380s\n[Attached: %.96s]",
                 trimmed, att_base);
    } else {
        snprintf(nt->user_prompt, sizeof(nt->user_prompt), "%s", trimmed);
    }
    add_session(nt->user_prompt);

    bool is_diff = (strncmp(trimmed, "/diff", 5) == 0);
    bool is_table = (strncmp(trimmed, "/table", 6) == 0 || strncmp(trimmed, "/verify", 7) == 0);
    uint32_t variant = is_diff ? 0u : (is_table ? 1u : (g_demo_seq % 3u));
    g_demo_seq++;

    snprintf(nt->tool_title, sizeof(nt->tool_title), "dispatch_agent()");
    nt->tool_output[0] = '\0';
    nt->reply_md[0] = '\0';
    nt->reply_full_len = 0u;
    nt->reply_visible_len = 0u;
    nt->tool_status = EGUI_DOC_STATUS_RUNNING;
    nt->tool_collapsed_default = false;

    g_attach_path[0] = '\0';
    if (g_attach_chip != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_attach_chip, false);
    if (g_prompt != EGUI_NULL_IDX) {
        egui_textarea_set_text(&g_ctx, g_prompt, "");
        egui_textarea_clear_history(&g_ctx, g_prompt);
    }

    bool mono_loaded = (g_ft && egui_ft_has_mono(g_ft));
    if (g_docview != EGUI_NULL_IDX) {
        egui_docview_set_flags(&g_ctx, g_docview,
                               (uint8_t)(EGUI_DOCVIEW_SELECTABLE |
                                         EGUI_DOCVIEW_FOLLOW_BOTTOM |
                                         EGUI_DOCVIEW_SMOOTH_SCROLL));
    }
    rebuild_blocks(true);
    if (g_docview != EGUI_NULL_IDX) {
        egui_docview_scroll_to_bottom(&g_ctx, g_docview);
        set_streaming_ui(true);
        set_status("Streaming... 后台 agent 运行中 (pc_wake 驱动)");
        g_active_job_id = pc_worker_submit(&g_worker, trimmed, att_copy, variant, mono_loaded);
    }
}

static void on_prompt_submit(GuiIdx node, const char *text, void *user)
{
    (void)user;
    submit_prompt(text ? text : egui_textarea_get_text(&g_ctx, node));
}

static void on_send_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    submit_prompt(egui_textarea_get_text(&g_ctx, g_prompt));
}

static void on_stop_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (!g_streaming) return;
    pc_worker_cancel(&g_worker);
    g_active_job_id = 0u;
    if (g_turn_count > 0u) g_turns[g_turn_count - 1u].tool_status = EGUI_DOC_STATUS_OK;
    rebuild_blocks(false);
    set_streaming_ui(false);
    set_status("已中止 · Stopped");
    egui_toast_show(&g_ctx, "Generation stopped", EGUI_TOAST_INFO, 1500u);
}

static void on_bottom_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_docview != EGUI_NULL_IDX) egui_docview_scroll_to_bottom(&g_ctx, g_docview);
}

static void on_model_select(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    static const char *names[3] = { "GPT-5-Codex", "GPT-5-Codex-Lite", "o4-mini" };
    char msg[48];
    snprintf(msg, sizeof(msg), "Model: %s", names[idx < 3u ? idx : 0u]);
    set_status(msg);
}

static void on_newtask_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    submit_prompt("/clear");
    if (g_prompt != EGUI_NULL_IDX) egui_textarea_set_text(&g_ctx, g_prompt, "");
}

static void on_sandbox_toggle(GuiIdx node, void *user)
{
    (void)user;
    bool on = !egui_chip_is_checked(&g_ctx, node);
    egui_set_state(&g_ctx, node, ST_CHECKED, on);
    set_status(on ? "Sandbox: read-only · 只读沙箱" : "Sandbox: workspace write · 可写工作区");
}

/* ============================ autocomplete (/ @) ============================ */

static const GuiAutoItem g_slash_items[] = {
    { "/help",   "Show slash commands",   "/help ",   1u },
    { "/diff",   "Preview unified diff",  "/diff ",   2u },
    { "/table",  "Render Markdown table", "/table ", 3u },
    { "/verify", "Run ASan/UBSan plan",   "/verify ", 4u },
    { "/theme",  "Toggle light / dark",   "/theme",   5u },
    { "/clear",  "New agent session",     "/clear",   6u }
};

static GuiAutoItem g_mention_items[6] = {
    { "@src/core/egui_core.c",    "Node pool & tree",   "@src/core/egui_core.c ",    10u },
    { "@src/core/egui_layout.c",  "Integer flexbox",    "@src/core/egui_layout.c ", 11u },
    { "@src/async/egui_async.c",  "SPSC worker ring",   "@src/async/egui_async.c ", 12u },
    { "@include/egui/egui.h",     "Public API & types", "@include/egui/egui.h ",    13u },
    { "@CMakeLists.txt",          "Build & ctest",      "@CMakeLists.txt ",         14u },
    { NULL, NULL, NULL, 0u }
};

static void on_ac_close(void *user)
{
    (void)user;
    g_ac_mode = AC_NONE;
}

static void on_ac_select(uint16_t item_idx, const GuiAutoItem *item, void *user)
{
    (void)item_idx;
    (void)user;
    g_ac_mode = AC_NONE;
    if (!item || g_prompt == EGUI_NULL_IDX) return;
    const char *ins = (item->insert && item->insert[0]) ? item->insert : item->label;
    if (!ins) return;
    g_ac_suppress = true;
    (void)egui_textarea_replace_range(&g_ctx, g_prompt, g_ac_start, g_ac_end, ins);
    g_ac_suppress = false;
}

static void on_prompt_change(GuiIdx node, const char *text, void *user)
{
    (void)user;
    if (g_ac_suppress || !text || node != g_prompt) return;
    uint16_t caret = egui_textarea_get_caret(&g_ctx, node);
    uint16_t tok_start = caret;
    while (tok_start > 0u) {
        char c = text[tok_start - 1u];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') break;
        tok_start--;
    }
    if (tok_start < caret && (text[tok_start] == '/' || text[tok_start] == '@')) {
        uint8_t mode = (text[tok_start] == '/') ? AC_SLASH : AC_MENTION;
        char filter[48];
        uint16_t flen = (uint16_t)(caret - tok_start - 1u);
        if (flen >= sizeof(filter)) flen = (uint16_t)(sizeof(filter) - 1u);
        if (flen > 0u) memcpy(filter, text + tok_start + 1u, flen);
        filter[flen] = '\0';

        GuiRect anchor;
        if (!egui_textarea_caret_rect(&g_ctx, node, &anchor)) {
            g_ac_mode = AC_NONE;
            egui_autocomplete_close(&g_ctx);
            return;
        }
        g_ac_start = tok_start;
        g_ac_end = caret;
        if (egui_autocomplete_is_open(&g_ctx) && g_ac_mode == mode) {
            egui_autocomplete_update(&g_ctx, anchor, filter);
            if (!egui_autocomplete_is_open(&g_ctx)) g_ac_mode = AC_NONE;
            return;
        }
        g_ac_mode = mode;
        if (mode == AC_SLASH) {
            egui_autocomplete_open(&g_ctx, node, anchor, "Commands (/)", g_slash_items,
                                   (uint16_t)(sizeof(g_slash_items) / sizeof(g_slash_items[0])),
                                   filter, on_ac_select, on_ac_close);
        } else {
            uint16_t mcnt = 5u;
            if (g_attach_path[0] != '\0') {
                const char *base = agent_basename(g_attach_path);
                snprintf(g_mention_label, sizeof(g_mention_label), "@%.60s", base);
                snprintf(g_mention_insert, sizeof(g_mention_insert), "@%.60s ", base);
                g_mention_items[5].label = g_mention_label;
                g_mention_items[5].detail = "Attached file";
                g_mention_items[5].insert = g_mention_insert;
                g_mention_items[5].id = 15u;
                mcnt = 6u;
            }
            egui_autocomplete_open(&g_ctx, node, anchor, "Context files (@)", g_mention_items,
                                   mcnt, filter, on_ac_select, on_ac_close);
        }
        if (!egui_autocomplete_is_open(&g_ctx)) g_ac_mode = AC_NONE;
    } else {
        g_ac_mode = AC_NONE;
        egui_autocomplete_close(&g_ctx);
    }
}

/* ============================ DocView callbacks ============================ */

static void on_copy_code(GuiIdx node, uint32_t block_idx, const char *code, uint32_t len,
                         void *user)
{
    (void)node;
    (void)user;
    uint32_t n = len;
    if (n >= (uint32_t)sizeof(g_copy_buf)) n = (uint32_t)sizeof(g_copy_buf) - 1u;
    if (code && n > 0u) memcpy(g_copy_buf, code, n);
    g_copy_buf[n] = '\0';
    pc_set_clipboard_text(g_copy_buf);
    char msg[96];
    snprintf(msg, sizeof(msg), "Copied block #%u (%u bytes)", (unsigned)block_idx, (unsigned)n);
    set_status(msg);
    egui_toast_show(&g_ctx, "Copied to clipboard", EGUI_TOAST_SUCCESS, 1600u);
}

static void on_toggle_block(GuiIdx node, uint32_t block_idx, bool collapsed, void *user)
{
    (void)node;
    (void)user;
    char msg[96];
    snprintf(msg, sizeof(msg), "Tool #%u %s", (unsigned)block_idx,
             collapsed ? "collapsed" : "expanded");
    set_status(msg);
}

static void on_link_click(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                         const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    int ln = (label && label_len > 0u) ? (int)(label_len > 24u ? 24u : label_len) : 0;
    int un = (url && url_len > 0u) ? (int)(url_len > 64u ? 64u : url_len) : 0;
    char msg[128];
    snprintf(msg, sizeof(msg), "Link [%.*s] -> %.*s", ln, label ? label : "", un,
             url ? url : "");
    set_status(msg);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1800u);
}

static void on_block_action(GuiIdx node, uint32_t block_idx, uint32_t block_id,
                            uint32_t action_id, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    if (block_id < g_turn_count) {
        if (action_id == 1u) {
            g_turns[block_id].tool_status = EGUI_DOC_STATUS_OK;
            rebuild_blocks(false);
            set_status("Approved · 已批准执行并应用更改");
            egui_toast_show(&g_ctx, "Action approved", EGUI_TOAST_SUCCESS, 1500u);
        } else if (action_id == 2u) {
            g_turns[block_id].tool_status = EGUI_DOC_STATUS_ERR;
            rebuild_blocks(false);
            set_status("Rejected · 已拒绝操作");
            egui_toast_show(&g_ctx, "Action rejected", EGUI_TOAST_WARN, 1500u);
        }
    }
}

static void on_attach_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_attach_path[0] = '\0';
    if (g_attach_chip != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_attach_chip, false);
    set_status("附件已移除 · Attachment removed");
}

static void on_drop_file(const char *path, void *user)
{
    (void)user;
    if (!path || !path[0]) return;
    snprintf(g_attach_path, sizeof(g_attach_path), "%s", path);
    snprintf(g_attach_label, sizeof(g_attach_label), "File: %.56s", agent_basename(path));
    if (g_attach_chip != EGUI_NULL_IDX) {
        egui_set_text(&g_ctx, g_attach_chip, g_attach_label);
        egui_set_visible(&g_ctx, g_attach_chip, true);
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "已附加 %s · 按 Enter 发送", agent_basename(path));
    set_status(msg);
    egui_toast_show(&g_ctx, "File attached to agent", EGUI_TOAST_INFO, 1600u);
    pc_wake();
}

/* ============================ command palette ============================ */

enum {
    CMD_THEME = 1, CMD_SUBMIT = 2, CMD_STOP = 3, CMD_BOTTOM = 4, CMD_CLEAR = 5,
    CMD_HELP = 6, CMD_DIFF = 7, CMD_TABLE = 8, CMD_NEWTASK = 9
};

static const GuiCmdItem g_cmd_items[] = {
    { "Toggle Light / Dark",  "Theme",  "Ctrl+D",  CMD_THEME   },
    { "New Task / Clear",     "Agent",  "Cmd+K",   CMD_NEWTASK },
    { "Submit Prompt",        "Agent",  "Enter",   CMD_SUBMIT  },
    { "Stop Generation",      "Agent",  "Esc",     CMD_STOP    },
    { "Scroll to Bottom",     "Agent",  NULL,      CMD_BOTTOM  },
    { "Show /help",           "Help",   NULL,      CMD_HELP    },
    { "Preview /diff",        "Help",   NULL,      CMD_DIFF    },
    { "Preview /table",       "Help",   NULL,      CMD_TABLE   }
};

static void open_cmd_palette(void)
{
    egui_cmdpalette_open(&g_ctx, g_cmd_items,
                         (uint16_t)(sizeof(g_cmd_items) / sizeof(g_cmd_items[0])),
                         "Search commands... (Ctrl+K)", on_cmd_select, NULL);
}

static void on_cmd_select(uint16_t item_idx, uint32_t id, void *user)
{
    (void)item_idx;
    (void)user;
    switch (id) {
    case CMD_THEME:   toggle_theme(); break;
    case CMD_NEWTASK: on_newtask_click(EGUI_NULL_IDX, NULL); break;
    case CMD_SUBMIT:  submit_prompt(egui_textarea_get_text(&g_ctx, g_prompt)); break;
    case CMD_STOP:    on_stop_click(EGUI_NULL_IDX, NULL); break;
    case CMD_BOTTOM:  on_bottom_click(EGUI_NULL_IDX, NULL); break;
    case CMD_HELP:    submit_prompt("/help"); break;
    case CMD_DIFF:    submit_prompt("/diff"); break;
    case CMD_TABLE:   submit_prompt("/table"); break;
    default: break;
    }
}

static void on_open_cmd_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    open_cmd_palette();
}

static void on_sidebar_toggle(GuiIdx node, void *user);

static bool on_shortcut(GuiKey key, uint8_t mods, void *user)
{
    (void)user;
    if (key == EGUI_KEY_CMD_PALETTE) {
        open_cmd_palette();
        return true;
    }
    if ((mods & EGUI_MOD_CTRL) != 0u) {
        if ((int)key == 'b') {
            on_sidebar_toggle(EGUI_NULL_IDX, NULL);
            return true;
        }
        if ((int)key == 'n') {
            on_newtask_click(EGUI_NULL_IDX, NULL);
            return true;
        }
        if ((int)key == '/') {
            egui_toast_show(&g_ctx,
                            "Ctrl+K 面板 · Ctrl+B 侧栏 · Ctrl+N 新任务 · Ctrl+D 主题",
                            EGUI_TOAST_INFO, 2600u);
            return true;
        }
    }
    return false;
}

static void on_attach_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    char path[256];
    if (pc_open_file_dialog("Attach file to Codex", path, sizeof(path))) {
        on_drop_file(path, NULL);
    }
}

static void on_win_min_btn(GuiIdx node, void *user)
{
    (void)node; (void)user;
    pc_window_minimize();
}

static void on_win_max_btn(GuiIdx node, void *user)
{
    (void)node; (void)user;
    pc_window_toggle_max();
}

static void on_win_close_btn(GuiIdx node, void *user)
{
    (void)node; (void)user;
    exit(0);
}

/* ============================ theme + build ============================ */

static void toggle_theme(void)
{
    g_dark = !g_dark;
    egui_set_theme(&g_ctx, g_dark ? &g_agent_dark_sheet : &g_agent_light_sheet);
    if (g_theme_btn != EGUI_NULL_IDX) {
        egui_set_icon(&g_ctx, g_theme_btn, g_dark ? EGUI_ICON_SUN : EGUI_ICON_MOON);
    }
    egui_toast_show(&g_ctx, g_dark ? "Dark theme" : "Light theme", EGUI_TOAST_INFO, 1600u);
}

static void on_theme_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    toggle_theme();
}

static void on_sidebar_anim_step(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)user;
    egui_set_size(ctx, node, (int16_t)val, 0);
}

static void on_sidebar_anim_done(GuiCtx *ctx, GuiIdx node, void *user)
{
    (void)user;
    if (!g_sidebar_visible) {
        egui_set_visible(ctx, node, false);
        if (g_sidebar_div != EGUI_NULL_IDX) egui_set_visible(ctx, g_sidebar_div, false);
    }
}

static void on_sidebar_toggle(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_sidebar_visible = !g_sidebar_visible;
    if (g_sidebar == EGUI_NULL_IDX) return;
    if (g_headless_mode) {
        egui_set_size(&g_ctx, g_sidebar, g_sidebar_visible ? 244 : 0, 0);
        egui_set_visible(&g_ctx, g_sidebar, g_sidebar_visible);
        if (g_sidebar_div != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_sidebar_div, g_sidebar_visible);
        return;
    }
    if (g_sidebar_visible) {
        egui_set_visible(&g_ctx, g_sidebar, true);
        if (g_sidebar_div != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_sidebar_div, true);
        int16_t cur_w = g_ctx.nodes[g_sidebar].w;
        if (cur_w < 0 || cur_w > 244) cur_w = 0;
        (void)egui_anim_start(&g_ctx, g_sidebar, 0x5B01u, cur_w, 244, 180u,
                              EGUI_EASE_OUT_QUAD, on_sidebar_anim_step, NULL);
    } else {
        int16_t cur_w = g_ctx.nodes[g_sidebar].w > 0 ? g_ctx.nodes[g_sidebar].w : 244;
        (void)egui_anim_start(&g_ctx, g_sidebar, 0x5B01u, cur_w, 0, 180u,
                              EGUI_EASE_OUT_QUAD, on_sidebar_anim_step, on_sidebar_anim_done);
    }
}

#define AGENT_TREE_MAX 96u

static GuiTreeItem g_tree_items[AGENT_TREE_MAX];
static char g_tree_labels[AGENT_TREE_MAX][48];
static char g_tree_paths[AGENT_TREE_MAX][160];
static uint16_t g_tree_count;

typedef struct {
    char name[48];
    bool is_dir;
} AgentDirEntry;

static int cmp_dir_entry(const void *a, const void *b)
{
    const AgentDirEntry *ea = (const AgentDirEntry *)a;
    const AgentDirEntry *eb = (const AgentDirEntry *)b;
    if (ea->is_dir != eb->is_dir) return ea->is_dir ? -1 : 1;
    return strcmp(ea->name, eb->name);
}

static void scan_dir_rec(const char *fs_path, const char *rel_prefix, uint8_t depth)
{
    if (g_tree_count >= AGENT_TREE_MAX || depth > 2u) return;
    DIR *dir = opendir(fs_path);
    if (!dir) return;

    AgentDirEntry ents[64];
    uint16_t n = 0u;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && n < 64u) {
        const char *nm = de->d_name;
        if (nm[0] == '.') continue;
        if (depth == 0u && (strcmp(nm, "build") == 0 || strcmp(nm, "cmake-build-debug") == 0)) {
            continue;
        }
        char full[512];
        snprintf(full, sizeof(full), "%.200s/%.47s", fs_path, nm);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        snprintf(ents[n].name, sizeof(ents[n].name), "%.47s", nm);
        ents[n].is_dir = S_ISDIR(st.st_mode);
        n++;
    }
    closedir(dir);

    if (n > 1u) qsort(ents, (size_t)n, sizeof(ents[0]), cmp_dir_entry);

    for (uint16_t i = 0u; i < n && g_tree_count < AGENT_TREE_MAX; i++) {
        uint16_t idx = g_tree_count++;
        snprintf(g_tree_labels[idx], sizeof(g_tree_labels[idx]), "%.47s", ents[i].name);
        if (rel_prefix && rel_prefix[0]) {
            snprintf(g_tree_paths[idx], sizeof(g_tree_paths[idx]), "%.100s/%.47s",
                     rel_prefix, ents[i].name);
        } else {
            snprintf(g_tree_paths[idx], sizeof(g_tree_paths[idx]), "%.47s", ents[i].name);
        }
        g_tree_items[idx].label = g_tree_labels[idx];
        g_tree_items[idx].depth = depth;
        g_tree_items[idx].flags = ents[i].is_dir
                                      ? (uint8_t)(EGUI_TREE_HAS_CHILDREN |
                                                  ((depth == 0u &&
                                                    (strcmp(ents[i].name, "src") == 0 ||
                                                     strcmp(ents[i].name, "examples") == 0 ||
                                                     strcmp(ents[i].name, "include") == 0))
                                                       ? EGUI_TREE_EXPANDED
                                                       : 0u))
                                      : 0u;
        if (ents[i].is_dir && depth < 2u) {
            char sub[512];
            snprintf(sub, sizeof(sub), "%.200s/%.47s", fs_path, ents[i].name);
            scan_dir_rec(sub, g_tree_paths[idx], (uint8_t)(depth + 1u));
        }
    }
}

static void init_workspace_tree(void)
{
    g_tree_count = 0u;
    scan_dir_rec(".", "", 0u);
    if (g_tree_count == 0u) {
        static const char *const fb_lbl[4] = { "include", "egui.h", "src", "CMakeLists.txt" };
        static const char *const fb_pth[4] = { "include", "include/egui/egui.h", "src", "CMakeLists.txt" };
        static const uint8_t fb_dep[4] = { 0u, 1u, 0u, 0u };
        static const uint8_t fb_flg[4] = { EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, 0u,
                                           EGUI_TREE_HAS_CHILDREN, 0u };
        for (uint16_t i = 0u; i < 4u; i++) {
            snprintf(g_tree_labels[i], sizeof(g_tree_labels[i]), "%s", fb_lbl[i]);
            snprintf(g_tree_paths[i], sizeof(g_tree_paths[i]), "%s", fb_pth[i]);
            g_tree_items[i].label = g_tree_labels[i];
            g_tree_items[i].depth = fb_dep[i];
            g_tree_items[i].flags = fb_flg[i];
        }
        g_tree_count = 4u;
    }
}

static void on_tree_activate(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    if (item_index >= g_tree_count) return;
    if ((g_tree_items[item_index].flags & EGUI_TREE_HAS_CHILDREN) != 0u) return;
    if (g_prompt != EGUI_NULL_IDX) {
        char ins[180];
        snprintf(ins, sizeof(ins), "@%.159s ", g_tree_paths[item_index]);
        uint16_t cur = egui_textarea_get_caret(&g_ctx, g_prompt);
        (void)egui_textarea_replace_range(&g_ctx, g_prompt, cur, cur, ins);
        char msg[120];
        snprintf(msg, sizeof(msg), "Inserted @%.96s", g_tree_paths[item_index]);
        set_status(msg);
    }
}

static void init_preview_image(void)
{
    for (uint32_t y = 0u; y < 24u; y++) {
        for (uint32_t x = 0u; x < 48u; x++) {
            uint32_t c = 0xFF1E293Bu;
            if (x == 0u || x == 47u || y == 0u || y == 23u) c = 0xFF334155u;
            else if (x < 12u && y > 2u && y < 21u) c = 0xFF0F172Au;
            else if (y >= 4u && y <= 8u && x >= 15u && x <= 42u) c = 0xFF38BDF8u;
            else if (y >= 11u && y <= 15u && x >= 15u && x <= 34u) c = 0xFF4ADE80u;
            else if (y >= 18u && y <= 20u && x >= 15u && x <= 44u) c = 0xFF2563EBu;
            g_preview_px[y * 48u + x] = c;
        }
    }
    g_preview_img.w = 48u;
    g_preview_img.h = 24u;
    g_preview_img.format = EGUI_IMG_ARGB8888;
    g_preview_img.reserved = 0u;
    g_preview_img.pixels = g_preview_px;
}

static void build_ui(void)
{
    init_preview_image();
    egui_init(&g_ctx, pc_hal(), &g_agent_light_sheet);
    egui_set_font(&g_ctx, &g_font_ui);
#ifdef EGUI_USE_FREETYPE
    g_ft = egui_ft_create(NULL, NULL);
    if (g_ft) egui_set_font_backend(&g_ctx, egui_ft_backend(g_ft));
#endif
    pc_sync_dpi(&g_ctx, g_ft);
    egui_set_user_data(&g_ctx, NULL);
    egui_set_on_shortcut(&g_ctx, on_shortcut);
    pc_set_drop_file_cb(on_drop_file, NULL);

    GuiIdx root = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* ---- top bar: model picker + status + actions ---- */
    GuiIdx top = egui_add_node(&g_ctx, root, TAG_BOX, CLS_TOPBAR);
    GuiIdx brand = egui_add_node(&g_ctx, top, TAG_LABEL, CLS_BRAND);
    egui_set_text(&g_ctx, brand, "Codex");

    g_sidebar_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, g_sidebar_btn, "Sidebar");
    egui_set_icon(&g_ctx, g_sidebar_btn, EGUI_ICON_SIDEBAR);
    egui_set_on_click(&g_ctx, g_sidebar_btn, on_sidebar_toggle);
    egui_set_tooltip(&g_ctx, g_sidebar_btn, "Toggle sidebar (Ctrl+B)");

    g_model_sel = egui_add_node(&g_ctx, top, TAG_SELECT, 0);
    static const char *const model_opts[3] = { "GPT-5-Codex", "GPT-5-Codex-Lite", "o4-mini" };
    egui_select_set_options(&g_ctx, g_model_sel, model_opts, 3u, 0);
    egui_select_set_on_change(&g_ctx, g_model_sel, on_model_select);

    g_sandbox_chip = egui_add_node(&g_ctx, top, TAG_CHIP, 0);
    egui_set_text(&g_ctx, g_sandbox_chip, "Sandbox");
    egui_chip_set_flags(&g_ctx, g_sandbox_chip, EGUI_CHIP_CHECKABLE);
    egui_set_on_click(&g_ctx, g_sandbox_chip, on_sandbox_toggle);

    GuiIdx dir_lbl = egui_add_node(&g_ctx, top, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, dir_lbl, AGENT_WORKDIR);

    (void)egui_add_node(&g_ctx, top, TAG_BOX, CLS_GROW);

    (void)egui_add_node(&g_ctx, top, TAG_SPINNER, 0);
    g_status_led = egui_add_node(&g_ctx, top, TAG_LED, 0);
    egui_set_size(&g_ctx, g_status_led, 10, 10);
    egui_led_configure(&g_ctx, g_status_led, 0xFF16a34au, true, 255u);

    g_cmd_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, g_cmd_btn, "Ctrl+K");
    egui_set_icon(&g_ctx, g_cmd_btn, EGUI_ICON_COMMAND);
    egui_set_on_click(&g_ctx, g_cmd_btn, on_open_cmd_btn);
    egui_set_tooltip(&g_ctx, g_cmd_btn, "Open command palette (Ctrl+K)");

    g_theme_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, g_theme_btn, "Theme");
    egui_set_icon(&g_ctx, g_theme_btn, EGUI_ICON_MOON);
    egui_set_on_click(&g_ctx, g_theme_btn, on_theme_btn);
    egui_set_tooltip(&g_ctx, g_theme_btn, "Toggle light / dark (F2)");

    if (g_borderless_mode) {
        GuiIdx min_b = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
        egui_set_text(&g_ctx, min_b, "_");
        egui_set_on_click(&g_ctx, min_b, on_win_min_btn);
        GuiIdx max_b = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
        egui_set_text(&g_ctx, max_b, "[]");
        egui_set_on_click(&g_ctx, max_b, on_win_max_btn);
        GuiIdx cls_b = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
        egui_set_icon(&g_ctx, cls_b, EGUI_ICON_CLOSE);
        egui_set_on_click(&g_ctx, cls_b, on_win_close_btn);
    }

    (void)egui_add_node(&g_ctx, root, TAG_DIVIDER, 0);

    /* ---- workspace: sidebar + main conversation column ---- */
    GuiIdx workspace = egui_add_node(&g_ctx, root, TAG_BOX, CLS_WORKSPACE);

    g_sidebar = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_SIDEBAR);
    GuiIdx sb_hdr = egui_add_node(&g_ctx, g_sidebar, TAG_BOX, CLS_ROW);
    GuiIdx sb_title = egui_add_node(&g_ctx, sb_hdr, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, sb_title, "Codex · Sessions");
    (void)egui_add_node(&g_ctx, sb_hdr, TAG_BOX, CLS_GROW);
    g_newtask_btn = egui_add_node(&g_ctx, sb_hdr, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, g_newtask_btn, "New");
    egui_set_icon(&g_ctx, g_newtask_btn, EGUI_ICON_PLUS);
    egui_set_on_click(&g_ctx, g_newtask_btn, on_newtask_click);
    egui_set_tooltip(&g_ctx, g_newtask_btn, "Start a new agent task (Ctrl+N)");

    GuiIdx sb_hist = egui_add_node(&g_ctx, g_sidebar, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, sb_hist, "RECENT");
    for (uint32_t i = 0u; i < AGENT_SESS_SLOTS; i++) {
        g_sessions[i].row = egui_add_node(&g_ctx, g_sidebar, TAG_BTN, CLS_LIST_ITEM);
        egui_set_visible(&g_ctx, g_sessions[i].row, false);
        egui_set_on_click(&g_ctx, g_sessions[i].row, on_session_click);
        g_sessions[i].title[0] = '\0';
    }
    (void)egui_add_node(&g_ctx, g_sidebar, TAG_DIVIDER, 0);
    GuiIdx sb_files = egui_add_node(&g_ctx, g_sidebar, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, sb_files, "WORKSPACE");
    init_workspace_tree();
    g_tree = egui_add_node(&g_ctx, g_sidebar, TAG_TREE, 0);
    egui_tree_set_items(&g_ctx, g_tree, g_tree_items, g_tree_count);
    egui_tree_set_row_height(&g_ctx, g_tree, 24);
    egui_tree_set_indent(&g_ctx, g_tree, 14);
    egui_tree_set_callbacks(&g_ctx, g_tree, NULL, NULL, on_tree_activate);

    g_sidebar_div = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_VDIV);

    GuiIdx main_pane = egui_add_node(&g_ctx, workspace, TAG_BOX, CLS_MAIN_PANE);

    /* centered single-column conversation */
    GuiIdx conv = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_CONV);

    GuiIdx head = egui_add_node(&g_ctx, conv, TAG_BOX, CLS_ROW);
    GuiIdx head_lbl = egui_add_node(&g_ctx, head, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, head_lbl, "Codex Agent · eGUI Workbench");
    (void)egui_add_node(&g_ctx, head, TAG_BOX, CLS_GROW);
    g_bottom_btn = egui_add_node(&g_ctx, head, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_bottom_btn, "Bottom");
    egui_set_icon(&g_ctx, g_bottom_btn, EGUI_ICON_ARROW_DOWN);
    egui_set_on_click(&g_ctx, g_bottom_btn, on_bottom_click);

    /* agent session stream (virtualized DocView) */
    g_docview = egui_add_node(&g_ctx, conv, TAG_DOCVIEW, CLS_GROW);
    egui_docview_set_flags(&g_ctx, g_docview,
                           (uint8_t)(EGUI_DOCVIEW_SELECTABLE |
                                     EGUI_DOCVIEW_SMOOTH_SCROLL));
    egui_docview_set_on_copy_code(&g_ctx, g_docview, on_copy_code);
    egui_docview_set_on_toggle_block(&g_ctx, g_docview, on_toggle_block);
    egui_docview_set_on_link_click(&g_ctx, g_docview, on_link_click);
    egui_docview_set_on_block_action(&g_ctx, g_docview, on_block_action);

    /* composer card */
    GuiIdx comp = egui_add_node(&g_ctx, conv, TAG_BOX, CLS_COMPOSER);
    g_prompt = egui_add_node(&g_ctx, comp, TAG_TEXTAREA, 0);
    egui_textarea_bind(&g_ctx, g_prompt, g_prompt_buf, (uint16_t)sizeof(g_prompt_buf),
                       "Describe the task for Codex... (/ commands, @ files, Ctrl+K)");
    egui_textarea_set_flags(&g_ctx, g_prompt,
                            (uint8_t)(EGUI_TEXTAREA_ENTER_SUBMIT | EGUI_TEXTAREA_MONO));
    egui_textarea_set_auto_grow(&g_ctx, g_prompt, true, 2u, 6u);
    egui_textarea_set_on_change(&g_ctx, g_prompt, on_prompt_change);
    egui_textarea_set_on_submit(&g_ctx, g_prompt, on_prompt_submit);

    GuiIdx btn_row = egui_add_node(&g_ctx, comp, TAG_BOX, CLS_ROW);
    g_attach_btn = egui_add_node(&g_ctx, btn_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_attach_btn, "Attach");
    egui_set_icon(&g_ctx, g_attach_btn, EGUI_ICON_PAPERCLIP);
    egui_set_on_click(&g_ctx, g_attach_btn, on_attach_btn);
    egui_set_tooltip(&g_ctx, g_attach_btn, "Attach local file");
    g_attach_chip = egui_add_node(&g_ctx, btn_row, TAG_CHIP, 0);
    egui_chip_set_flags(&g_ctx, g_attach_chip, EGUI_CHIP_CLOSABLE);
    egui_chip_set_on_close(&g_ctx, g_attach_chip, on_attach_close);
    egui_set_visible(&g_ctx, g_attach_chip, false);
    g_status_label = egui_add_node(&g_ctx, btn_row, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_status_label, g_status_buf);
    (void)egui_add_node(&g_ctx, btn_row, TAG_BOX, CLS_GROW);
    g_stop_btn = egui_add_node(&g_ctx, btn_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_stop_btn, "Stop");
    egui_set_icon(&g_ctx, g_stop_btn, EGUI_ICON_STOP);
    egui_set_state(&g_ctx, g_stop_btn, ST_DISABLED, true);
    egui_set_on_click(&g_ctx, g_stop_btn, on_stop_click);
    g_send_btn = egui_add_node(&g_ctx, btn_row, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, g_send_btn, "Send");
    egui_set_icon(&g_ctx, g_send_btn, EGUI_ICON_SEND);
    egui_set_on_click(&g_ctx, g_send_btn, on_send_click);

    add_session("eGUI zero-malloc session");
    seed_welcome();
}

/* ============================ main loop ============================ */

int main(int argc, char **argv)
{
    PcPortConfig cfg = {
        .title = "Codex Agent · eGUI",
        .width = 980,
        .height = 720,
        .min_width = 560,
        .min_height = 420,
        .headless = 0,
    };
    const char *dump = NULL;
    const char *ai_prompt = NULL;
    const char *drop = NULL;
    const char *backend_cmd = NULL;
    int w = 0, h = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) cfg.headless = 1;
        else if (!strcmp(argv[i], "--borderless")) cfg.borderless = 1;
        else if (!strcmp(argv[i], "--gpu")) cfg.use_gpu = 1;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc &&
                 sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
            cfg.width = w; cfg.height = h;
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--ai-prompt") && i + 1 < argc) ai_prompt = argv[++i];
        else if (!strcmp(argv[i], "--drop") && i + 1 < argc) drop = argv[++i];
        else if (!strcmp(argv[i], "--backend-cmd") && i + 1 < argc) backend_cmd = argv[++i];
    }
    g_headless_mode = (cfg.headless != 0);
    g_borderless_mode = (cfg.borderless != 0);
    if (cfg.headless && !dump) dump = "codex_agent.ppm";

    if (pc_init(&cfg) != 0) return 1;
    if (!pc_worker_init(&g_worker, on_worker_wake, NULL, cfg.headless ? 1u : 20u)) {
        pc_shutdown();
        return 1;
    }
    if (backend_cmd) pc_worker_set_backend_cmd(&g_worker, backend_cmd);

    build_ui();

    if (drop) on_drop_file(drop, NULL);
    if (ai_prompt) submit_prompt(ai_prompt);

    if (cfg.headless) {
        egui_render_frame(&g_ctx, pc_tile_bufs());
        for (int i = 1; i < argc; i++) {
            int v = 0;
            if (!strcmp(argv[i], "--tick") && i + 1 < argc) {
                v = atoi(argv[++i]);
                if (v > 0) (void)egui_tick(&g_ctx, (uint32_t)v);
                if (g_streaming || pc_worker_is_busy(&g_worker)) SDL_Delay(8u);
                (void)drain_worker_events();
            } else if (!strcmp(argv[i], "--wait-ai")) {
                for (int k = 0; k < 500; k++) {
                    (void)drain_worker_events();
                    if (!g_streaming && !pc_worker_is_busy(&g_worker)) break;
                    SDL_Delay(2u);
                }
            } else if (!strcmp(argv[i], "--stop-ai")) {
                on_stop_click(EGUI_NULL_IDX, NULL);
            } else if (!strcmp(argv[i], "--cmd-palette")) {
                open_cmd_palette();
            } else if (!strcmp(argv[i], "--toggle-sidebar")) {
                on_sidebar_toggle(EGUI_NULL_IDX, NULL);
            } else if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
                const char *th = argv[++i];
                g_dark = (strcmp(th, "dark") == 0);
                egui_set_theme(&g_ctx, g_dark ? &g_agent_dark_sheet : &g_agent_light_sheet);
            } else if (!strcmp(argv[i], "--backend-cmd") && i + 1 < argc) {
                i++;
            }
            (void)drain_worker_events();
            egui_render_frame(&g_ctx, pc_tile_bufs());
        }
        pc_dump_ppm(dump);
    } else {
        int redraw = 1;
        for (;;) {
            if (!pc_poll(&g_ctx, &redraw, 100)) break;
            if (drain_worker_events()) redraw = 1;
            if (redraw || g_ctx.has_dirty) {
                egui_render_frame(&g_ctx, pc_tile_bufs());
                pc_present();
                redraw = 0;
            }
        }
    }

    pc_worker_shutdown(&g_worker);
    if (g_ft) egui_ft_destroy(g_ft);
    pc_shutdown();
    return 0;
}
