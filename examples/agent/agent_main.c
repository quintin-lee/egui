/*
 * examples/agent/agent_main.c - Nova AI agent desktop workbench for eGUI.
 *
 * 3-pane desktop AI agent UI:
 *   - two-sided conversation stream (right user bubbles / left Nova replies),
 *     rounded cards & clean light/dark themes
 *   - left collapsible session sidebar with history list + "New task" button
 *   - top model picker (select) + status LED / spinner
 *   - agent tool-call cards (collapsible running/ok/err pills) and streaming
 *     Markdown rendered incrementally by the zero-malloc SPSC worker
 *   - bottom composer: multi-line textarea, Enter=submit / Shift+Enter=newline,
 *     `/` slash-command + `@` file-mention autocomplete, circular send button
 *
 * Reuses the shared pc_worker.{h,c} SDL2 background-thread AI stack and the
 * pc_port desktop port; compiles its own two themed CSS sheets.
 */
#include "egui/egui.h"
#include "egui/async.h"
#include "egui/ft.h"
#include "agent_store.h"
#include "agent_git.h"
#include "agent_style_light.h"
#include "agent_style_dark.h"
#include "font_ui.h"
#include "pc_port.h"
#include "pc_worker.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/wait.h>
#include <errno.h>
#include <unistd.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif

#define AGENT_MODEL "Nova-Pro"
#define AGENT_WORKDIR "~/workspace/source/c/egui"

static GuiCtx g_ctx;
static EguiFtEngine *g_ft;
static bool g_dark;
static bool g_headless_mode;
static bool g_borderless_mode;
static GuiIdx g_theme_btn = EGUI_NULL_IDX;
static GuiIdx g_attach_btn = EGUI_NULL_IDX;

/* composer / palette / status buffers */
#define AGENT_MAX_ATTACH 4u
static char g_prompt_buf[1024];
static char g_attach_paths[AGENT_MAX_ATTACH][256];
static char g_attach_labels[AGENT_MAX_ATTACH][64];
static uint32_t g_attach_count;
static char g_mention_label[AGENT_MAX_ATTACH][72];
static char g_mention_insert[AGENT_MAX_ATTACH][76];
static char g_copy_buf[4096];
static char g_status_buf[128] = "Ready · / 斜杠 · @ 文件 · Ctrl+K 面板 · Ctrl+F 搜索 · Enter 发送";

/* multi-session store + dynamic DocView block vector */
typedef struct {
    uint32_t turn_idx;
    uint32_t tool_idx;
    uint8_t role; /* 0 = none, 1 = tool, 2 = thinking */
} AgentBlockMeta;

static AgentStore g_store;
static GuiDocBlock *g_blocks;
static AgentBlockMeta *g_block_meta;
static uint32_t g_block_count;
static uint32_t g_block_cap;
static bool g_blocks_bound;
static bool g_streaming;
static uint32_t g_demo_seq;
static PcWorker g_worker;
static char g_state_file_arg[512];
static char g_font_arg[256];
static char g_cjk_font_arg[256];
static char g_mono_font_arg[256];

/* prompt history & queued follow-up prompts */
#define AGENT_HIST_MAX 32u
#define AGENT_QUEUE_MAX 4u
static char g_prompt_hist[AGENT_HIST_MAX][512];
static uint32_t g_prompt_hist_count;
static int32_t g_prompt_hist_pos = -1;
static char g_prompt_queue[AGENT_QUEUE_MAX][512];
static char g_queue_attach[AGENT_QUEUE_MAX][512];
static uint32_t g_prompt_queue_count;

/* sidebar session history UI slots */
#define AGENT_SESS_SLOTS 12u
typedef struct {
    GuiIdx row;
    uint32_t store_idx;
    char label[64];
} AgentSessSlot;
static AgentSessSlot g_sess_slots[AGENT_SESS_SLOTS];

/* node handles */
static GuiIdx g_docview, g_prompt, g_status_label;
static GuiIdx g_action_btn, g_queue_btn, g_stream_spinner;
static GuiIdx g_attach_row, g_attach_chips[AGENT_MAX_ATTACH];
static GuiIdx g_model_sel, g_effort_sel, g_newtask_btn, g_sidebar, g_sandbox_chip;
static GuiIdx g_cmd_btn, g_more_btn, g_sidebar_btn, g_tree, g_sidebar_div;
static GuiIdx g_thread_title_lbl, g_usage_lbl, g_jump_bar, g_jump_btn;
static GuiIdx g_find_bar, g_find_in, g_find_cnt_lbl;
static GuiIdx g_main_split, g_inspector, g_insp_tabs, g_diff_toggle_btn;
static GuiIdx g_diff_list, g_diff_doc, g_file_doc, g_file_lbl, g_term_doc, g_term_in, g_dir_lbl;
static bool g_sidebar_visible = true;
static bool g_inspector_visible = false;
static bool g_find_visible = false;
static bool g_quit_requested = false;
static int16_t g_insp_ratio = 620;
static uint32_t g_preview_px[48 * 24];
static GuiImage g_preview_img;

/* Find-in-session state */
static char g_find_buf[128];
static char g_find_cnt_text[32] = "0 / 0";
static uint32_t g_find_hits[64];
static uint32_t g_find_hit_count;
static uint32_t g_find_hit_cur;
static char g_thread_title_buf[48] = "Nova Agent";
static char g_usage_text[64] = "";
static char g_sandbox_btn_label[32] = "Sandbox: Workspace";

/* Git & Inspector state */
#define AGENT_GIT_MAX_FILES 64u
static AgentGitInfo g_git_info;
static AgentGitFile g_git_files[AGENT_GIT_MAX_FILES];
static int32_t g_selected_diff_row = -1;
static AgentBuf g_diff_buf;
static AgentBuf g_file_buf;
static AgentBuf g_term_buf;
static GuiDocBlock g_diff_blk[1];
static GuiDocBlock g_file_blk[1];
static GuiDocBlock g_term_blk[1];
static char g_insp_file_path[256];
static char g_term_cmd_buf[256];
static char g_cwd_arg[256];
static char g_cwd_label[96];
static char g_diff_btn_label[32] = "Diff";

static const char *active_cwd(void);
static void refresh_git_inspector(bool reload_diff);
static void reload_workspace_tree(void);
static void refresh_term_doc(void);

static void set_inspector_visible(bool vis);
static void append_term_log(const char *chunk, uint32_t len);
static void open_file_in_inspector(const char *rel_path);
static void sync_topbar_and_usage(void);
static void sync_jump_bar(void);
static void run_find_query(bool jump_first);
static void sync_attach_ui(void);
static void clear_attachments(void);
static void join_attachments(char *out, size_t cap);
static void focus_widget(GuiIdx target);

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
    if (g_stream_spinner != EGUI_NULL_IDX) {
        egui_set_visible(&g_ctx, g_stream_spinner, streaming);
    }
    if (g_queue_btn != EGUI_NULL_IDX) {
        egui_set_visible(&g_ctx, g_queue_btn, streaming);
    }
    if (g_action_btn != EGUI_NULL_IDX) {
        if (streaming) {
            egui_remove_class(&g_ctx, g_action_btn, CLS_PRIMARY);
            egui_add_class(&g_ctx, g_action_btn, CLS_ACTION);
            egui_set_text(&g_ctx, g_action_btn, "Stop");
            egui_set_icon(&g_ctx, g_action_btn, EGUI_ICON_STOP);
            egui_set_tooltip(&g_ctx, g_action_btn, "Stop generation (Esc)");
        } else {
            egui_remove_class(&g_ctx, g_action_btn, CLS_ACTION);
            egui_add_class(&g_ctx, g_action_btn, CLS_PRIMARY);
            egui_set_text(&g_ctx, g_action_btn, "Send");
            egui_set_icon(&g_ctx, g_action_btn, EGUI_ICON_SEND);
            egui_set_tooltip(&g_ctx, g_action_btn, "Send prompt (Enter)");
        }
    }
}

static bool ensure_block_cap(uint32_t needed)
{
    if (needed <= g_block_cap) return true;
    if (needed > 0x10000000u) return false;
    uint32_t nc = (g_block_cap == 0u) ? 64u : g_block_cap;
    while (nc < needed)
        nc = (nc > 0x08000000u) ? needed : (nc * 2u);
    GuiDocBlock *nb = (GuiDocBlock *)realloc(g_blocks, (size_t)nc * sizeof(*nb));
    if (!nb) return false;
    g_blocks = nb;
    AgentBlockMeta *nm = (AgentBlockMeta *)realloc(g_block_meta, (size_t)nc * sizeof(*nm));
    if (!nm) return false;
    g_block_meta = nm;
    g_block_cap = nc;
    return true;
}

static bool push_doc_block(const GuiDocBlock *blk, uint32_t turn_idx, uint32_t tool_idx,
                           uint8_t role)
{
    if (!ensure_block_cap(g_block_count + 1u)) return false;
    g_blocks[g_block_count] = *blk;
    g_block_meta[g_block_count].turn_idx = turn_idx;
    g_block_meta[g_block_count].tool_idx = tool_idx;
    g_block_meta[g_block_count].role = role;
    g_block_count++;
    return true;
}

/* rebuild the virtualized DocView block list from the active session */
static void rebuild_blocks(bool follow_bottom)
{
    if (g_docview == EGUI_NULL_IDX) return;
    const AgentSession *sess = agent_store_active(&g_store);
    const GuiDocBlock *prev_blocks = g_blocks;
    uint32_t prev_count = g_block_count;
    g_block_count = 0u;

    if (sess) {
        static const GuiDocAction k_appr_acts[3] = {{"Reject", 2u, EGUI_DOC_ACT_DANGER, 0u},
                                                    {"Session", 3u, EGUI_DOC_ACT_DEFAULT, 0u},
                                                    {"Approve", 1u, EGUI_DOC_ACT_PRIMARY, 0u}};
        for (uint32_t t = 0u; t < sess->turn_count; t++) {
            const AgentTurn *turn = &sess->turns[t];
            if (t > 0u) {
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_DIVIDER;
                (void)push_doc_block(&b, t, 0u, 0u);
            }
            {
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_PARAGRAPH;
                b.flags = (uint16_t)(EGUI_DOC_ROLE_USER | EGUI_DOC_PLAIN_TEXT);
                b.title = "You";
                b.title_len = 3u;
                b.text = turn->user_prompt.data ? turn->user_prompt.data : "";
                b.text_len = turn->user_prompt.len;
                (void)push_doc_block(&b, t, 0u, 0u);
            }
            if (turn->thinking.len > 0u || turn->plan.len > 0u || turn->tool_count > 0u ||
                turn->diff_text.len > 0u || turn->reply_md.len > 0u) {
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_PARAGRAPH;
                b.flags = (uint16_t)EGUI_DOC_ROLE_ASSISTANT;
                b.title = "Nova";
                b.title_len = 4u;
                (void)push_doc_block(&b, t, 0u, 0u);
            }
            if (turn->thinking.len > 0u) {
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_TOOL_CALL;
                uint16_t st = (sess->run_state == AGENT_RUN_STREAMING &&
                               t + 1u == sess->turn_count && turn->reply_md.len == 0u)
                                  ? (uint16_t)EGUI_DOC_STATUS_RUNNING
                                  : (uint16_t)EGUI_DOC_STATUS_OK;
                b.flags = (uint16_t)(st | EGUI_DOC_ROLE_ASSISTANT |
                                     (turn->thinking_collapsed ? EGUI_DOC_COLLAPSED : 0u));
                b.title = "Thinking · reasoning summary";
                b.title_len = (uint16_t)strlen(b.title);
                b.text = turn->thinking.data;
                b.text_len = turn->thinking.len;
                b.id = ((uint32_t)t << 16) | 0xFFFEu;
                (void)push_doc_block(&b, t, 0u, 2u);
            }
            if (turn->plan.len > 0u) {
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_TOOL_CALL;
                b.flags = (uint16_t)(EGUI_DOC_STATUS_OK | EGUI_DOC_ROLE_ASSISTANT);
                b.title = "Plan · execution steps";
                b.title_len = (uint16_t)strlen(b.title);
                b.text = turn->plan.data;
                b.text_len = turn->plan.len;
                b.id = ((uint32_t)t << 16) | 0xFFFDu;
                (void)push_doc_block(&b, t, 0u, 0u);
            }
            for (uint32_t k = 0u; k < turn->tool_count; k++) {
                const AgentToolCall *tc = &turn->tools[k];
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_TOOL_CALL;
                b.flags = (uint16_t)(tc->status | EGUI_DOC_ANSI | EGUI_DOC_ROLE_ASSISTANT |
                                     (tc->collapsed ? EGUI_DOC_COLLAPSED : 0u));
                b.title = tc->title;
                b.title_len = (uint16_t)strlen(tc->title);
                b.text = tc->output.data ? tc->output.data : "";
                b.text_len = tc->output.len;
                b.id = ((uint32_t)t << 16) | (k & 0xFFFFu);
                if (tc->awaiting_approval) {
                    b.actions = k_appr_acts;
                    b.action_count = 3u;
                }
                (void)push_doc_block(&b, t, k, 1u);
            }
            if (turn->diff_text.len > 0u) {
                GuiDocBlock b;
                memset(&b, 0, sizeof(b));
                b.kind = EGUI_DOC_DIFF;
                b.flags = (uint16_t)EGUI_DOC_ROLE_ASSISTANT;
                b.title = "Workspace Patch";
                b.title_len = (uint16_t)strlen(b.title);
                b.text = turn->diff_text.data;
                b.text_len = turn->diff_text.len;
                (void)push_doc_block(&b, t, 0u, 0u);
            }
            if (turn->reply_md.len > 0u) {
                for (;;) {
                    if (!ensure_block_cap(g_block_count + 64u)) break;
                    uint32_t room = g_block_cap - g_block_count;
                    uint32_t parsed = egui_md_parse_blocks(turn->reply_md.data, turn->reply_md.len,
                                                           &g_blocks[g_block_count], room);
                    if (parsed < room) {
                        for (uint32_t p = 0u; p < parsed; p++) {
                            g_blocks[g_block_count + p].flags |= (uint16_t)EGUI_DOC_ROLE_ASSISTANT;
                            g_block_meta[g_block_count + p].turn_idx = t;
                            g_block_meta[g_block_count + p].tool_idx = 0u;
                            g_block_meta[g_block_count + p].role = 0u;
                        }
                        g_block_count += parsed;
                        break;
                    }
                    if (!ensure_block_cap(g_block_cap * 2u)) {
                        for (uint32_t p = 0u; p < parsed; p++) {
                            g_blocks[g_block_count + p].flags |= (uint16_t)EGUI_DOC_ROLE_ASSISTANT;
                            g_block_meta[g_block_count + p].turn_idx = t;
                            g_block_meta[g_block_count + p].tool_idx = 0u;
                            g_block_meta[g_block_count + p].role = 0u;
                        }
                        g_block_count += parsed;
                        break;
                    }
                }
            }
            if (t == 0u && sess->id == 1u && g_preview_img.pixels != NULL) {
                GuiDocBlock ib;
                memset(&ib, 0, sizeof(ib));
                ib.kind = EGUI_DOC_IMAGE;
                ib.flags = (uint16_t)EGUI_DOC_ROLE_ASSISTANT;
                ib.title = "Rendered UI Snapshot (48x24 ARGB8888)";
                ib.title_len = (uint16_t)strlen(ib.title);
                ib.id = 900u;
                ib.image = &g_preview_img;
                (void)push_doc_block(&ib, t, 0u, 0u);
            }
        }
    }

    if (!g_blocks_bound || g_block_count != prev_count || g_blocks != prev_blocks) {
        int32_t saved_sy = follow_bottom ? -1 : egui_docview_get_scroll(&g_ctx, g_docview);
        g_blocks_bound = true;
        /* Reset DocView's toggle_xor[] so authoritative store collapsed flags never double-flip. */
        egui_docview_set_blocks(&g_ctx, g_docview, NULL, 0u);
        egui_docview_set_blocks(&g_ctx, g_docview, g_blocks, g_block_count);
        if (saved_sy >= 0) egui_docview_set_scroll(&g_ctx, g_docview, saved_sy);
    } else {
        egui_docview_notify_changed(&g_ctx, g_docview, follow_bottom);
    }
    sync_topbar_and_usage();
    sync_jump_bar();
    if (g_find_visible) run_find_query(false);
}

/* ============================ seed + worker ============================ */

static void seed_welcome_into(AgentSession *sess)
{
    if (!sess) return;
    AgentTurn *t0 = agent_session_add_turn(sess, "Explain this repository's zero-malloc "
                                                 "architecture.");
    if (!t0) return;
    AgentToolCall *tc = agent_turn_find_or_add_tool(t0, 1, "apply_patch(\"src/core/egui_core.c\")");
    if (tc) {
        static const char k_out[] = "\x1b[32mPASS\x1b[0m static node pool + O(1) free list "
                                    "verified\n"
                                    "\x1b[36mINFO\x1b[0m Lines changed: +0 -0 · 0 malloc · 0 "
                                    "float\n"
                                    "\x1b[33mBUDGET\x1b[0m GuiNode <= 40B, CssComputed <= 32B";
        (void)agent_buf_set(&tc->output, k_out, (uint32_t)(sizeof(k_out) - 1u));
        tc->status = EGUI_DOC_STATUS_OK;
        tc->collapsed = false;
    }
    static const char k_reply[] = "# Nova · eGUI Session\n"
                                  "Streaming through the **lock-free SPSC** ring, rendered with "
                                  "*incremental* Markdown.\n\n"
                                  "> Tool cards support ANSI colors, real approval round-trips, "
                                  "and syntax highlighting.\n\n"
                                  "- `src/core/egui_core.c`: static node pool, O(1) free list, "
                                  "zero heap\n"
                                  "- `src/core/egui_layout.c`: integer flexbox, no float, "
                                  "auto-grow composer\n"
                                  "- `src/async/egui_async.c`: `_Atomic` SPSC queue + cooperative "
                                  "cancel token\n\n"
                                  "| Component | Allocation | Budget |\n"
                                  "| :--- | :---: | :---: |\n"
                                  "| `GuiNode` | static pool | <= 40 B |\n"
                                  "| `CssComputed` | caller stack | <= 32 B |\n"
                                  "| `SPSC ring` | caller slots | 0 malloc |\n\n"
                                  "```c\n"
                                  "/* Zero-malloc SPSC event drain on the GUI thread */\n"
                                  "egui_worker_queue_poll(&w->queue, 32u, on_worker_event, ctx);\n"
                                  "```";
    (void)agent_buf_set(&t0->reply_md, k_reply, (uint32_t)(sizeof(k_reply) - 1u));
    sess->run_state = AGENT_RUN_DONE;
}

static void refresh_sessions_ui(void);

static void reset_to_welcome_session(void)
{
    pc_worker_cancel(&g_worker);
    g_prompt_queue_count = 0u;
    set_streaming_ui(false);
    g_blocks_bound = false;
    g_demo_seq = 0u;

    const char *icwd = g_cwd_arg[0] ? g_cwd_arg : ".";
    AgentSession *sess =
        agent_store_new_session(&g_store, "eGUI zero-malloc session", icwd, "master");
    seed_welcome_into(sess);
    if (g_docview != EGUI_NULL_IDX) {
        egui_docview_set_flags(&g_ctx, g_docview,
                               (uint8_t)(EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_FOLLOW_BOTTOM |
                                         EGUI_DOCVIEW_SMOOTH_SCROLL));
    }
    refresh_sessions_ui();
    rebuild_blocks(false);
    if (g_docview != EGUI_NULL_IDX) egui_docview_set_scroll(&g_ctx, g_docview, 0);
    set_status("Ready · Enter 发送 · Shift+Enter 换行 · 拖拽文件可直接附加");
}

static void on_worker_wake(void *user)
{
    (void)user;
    pc_wake();
}

static void dispatch_prompt_now(AgentSession *sess, const char *trimmed, const char *attach_path);

typedef struct {
    bool changed;
    bool refresh_sidebar;
} DrainCtx;

static void sync_streaming_from_active(void)
{
    AgentSession *as = agent_store_active(&g_store);
    bool st = (as && (as->run_state == AGENT_RUN_STREAMING || as->run_state == AGENT_RUN_APPROVAL));
    set_streaming_ui(st);
}

static void on_worker_event(const GuiWorkerEvent *ev, void *user)
{
    DrainCtx *dc = (DrainCtx *)user;
    if (!ev || ev->job_id == 0u) return;
    AgentSession *sess = agent_store_find_by_job(&g_store, ev->job_id);
    if (!sess || sess->turn_count == 0u) return;
    AgentTurn *t = &sess->turns[sess->turn_count - 1u];
    bool is_active = (sess == agent_store_active(&g_store));

    switch (ev->kind) {
    case EGUI_WORKER_EV_THINKING:
        if (ev->len > 0u) (void)agent_buf_append(&t->thinking, ev->text, ev->len);
        if (is_active && dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_PLAN:
        if (ev->len > 0u) (void)agent_buf_append(&t->plan, ev->text, ev->len);
        if (is_active && dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_TOOL_START: {
        AgentToolCall *tc = agent_turn_find_or_add_tool(t, ev->code, ev->text);
        if (tc) {
            agent_buf_clear(&tc->output);
            tc->status = (ev->flags != 0u) ? ev->flags : (uint16_t)EGUI_DOC_STATUS_RUNNING;
            tc->awaiting_approval = false;
        }
        if (ev->len > 0u) {
            append_term_log("$ ", 2u);
            append_term_log(ev->text, ev->len);
            append_term_log("\n", 1u);
        }
        if (is_active && dc) dc->changed = true;
        break;
    }
    case EGUI_WORKER_EV_TOOL_OUTPUT: {
        AgentToolCall *tc = agent_turn_find_or_add_tool(t, ev->code, NULL);
        if (tc) {
            if (ev->len > 0u) (void)agent_buf_append(&tc->output, ev->text, ev->len);
            if (ev->flags != 0u) tc->status = ev->flags;
        }
        if (ev->len > 0u) {
            append_term_log(ev->text, ev->len);
            append_term_log("\n", 1u);
        }
        if (is_active && dc) dc->changed = true;
        break;
    }
    case EGUI_WORKER_EV_APPROVAL_REQ: {
        int32_t tool_id = (ev->code != 0) ? ev->code : 2;
        AgentToolCall *tc =
            agent_turn_find_or_add_tool(t, tool_id, ev->text[0] ? ev->text : "Approval required");
        if (tc) {
            tc->awaiting_approval = true;
            tc->approval_req_id = ev->code;
            tc->status = EGUI_DOC_STATUS_RUNNING;
            tc->collapsed = false;
        }
        sess->run_state = AGENT_RUN_APPROVAL;
        if (is_active) set_status("等待审批 · Approve / Reject tool action");
        if (dc) {
            dc->refresh_sidebar = true;
            if (is_active) dc->changed = true;
        }
        break;
    }
    case EGUI_WORKER_EV_DIFF:
        if (ev->len > 0u) (void)agent_buf_append(&t->diff_text, ev->text, ev->len);
        if (is_active && dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_TEXT_DELTA:
        if (ev->len > 0u) (void)agent_buf_append(&t->reply_md, ev->text, ev->len);
        if (is_active && dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_USAGE:
        t->tokens = (uint32_t)(ev->code > 0 ? ev->code : 0);
        t->context_pct = ev->flags;
        snprintf(t->usage_label, sizeof(t->usage_label), "%.*s", (int)ev->len, ev->text);
        if (is_active && dc) dc->changed = true;
        break;
    case EGUI_WORKER_EV_STATUS:
        if (is_active && ev->len > 0u) set_status(ev->text);
        break;
    case EGUI_WORKER_EV_DONE: {
        for (uint32_t k = 0u; k < t->tool_count; k++) {
            if (t->tools[k].status == EGUI_DOC_STATUS_RUNNING) {
                t->tools[k].status = EGUI_DOC_STATUS_OK;
            }
            t->tools[k].awaiting_approval = false;
        }
        sess->run_state = AGENT_RUN_DONE;
        sess->active_job_id = 0u;
        if (is_active) {
            set_streaming_ui(false);
            set_status("Ready · 流式回复完成 · 可拖拽选择并 Ctrl+C 复制");
            if (g_inspector_visible) refresh_git_inspector(true);
        }
        (void)agent_store_save(&g_store);
        if (g_prompt_queue_count > 0u) {
            char q_prompt[512];
            char q_att[512];
            snprintf(q_prompt, sizeof(q_prompt), "%s", g_prompt_queue[0]);
            snprintf(q_att, sizeof(q_att), "%s", g_queue_attach[0]);
            if (g_prompt_queue_count > 1u) {
                memmove(&g_prompt_queue[0], &g_prompt_queue[1],
                        (g_prompt_queue_count - 1u) * sizeof(g_prompt_queue[0]));
                memmove(&g_queue_attach[0], &g_queue_attach[1],
                        (g_prompt_queue_count - 1u) * sizeof(g_queue_attach[0]));
            }
            g_prompt_queue_count--;
            dispatch_prompt_now(sess, q_prompt, q_att);
        }
        if (dc) {
            dc->refresh_sidebar = true;
            if (is_active) dc->changed = true;
        }
        break;
    }
    case EGUI_WORKER_EV_CANCELLED:
        for (uint32_t k = 0u; k < t->tool_count; k++) {
            if (t->tools[k].status == EGUI_DOC_STATUS_RUNNING) {
                t->tools[k].status = EGUI_DOC_STATUS_OK;
            }
            t->tools[k].awaiting_approval = false;
        }
        sess->run_state = AGENT_RUN_IDLE;
        sess->active_job_id = 0u;
        if (is_active) {
            set_streaming_ui(false);
            set_status("已中止 · 点击发送继续新的请求");
        }
        if (dc) {
            dc->refresh_sidebar = true;
            if (is_active) dc->changed = true;
        }
        break;
    case EGUI_WORKER_EV_ERROR:
        if (t->tool_count > 0u) {
            AgentToolCall *lt = &t->tools[t->tool_count - 1u];
            lt->status = EGUI_DOC_STATUS_ERR;
            lt->awaiting_approval = false;
            if (ev->len > 0u) (void)agent_buf_append(&lt->output, ev->text, ev->len);
        }
        sess->run_state = AGENT_RUN_ERROR;
        sess->active_job_id = 0u;
        if (is_active) {
            set_streaming_ui(false);
            set_status("Worker error · 后台任务出错");
        }
        (void)agent_store_save(&g_store);
        if (dc) {
            dc->refresh_sidebar = true;
            if (is_active) dc->changed = true;
        }
        break;
    default:
        break;
    }
}

static bool drain_worker_events(void)
{
    DrainCtx dc = {false, false};
    uint32_t n = egui_worker_queue_poll(&g_worker.queue, 32u, on_worker_event, &dc);
    if (dc.refresh_sidebar) refresh_sessions_ui();
    if (dc.changed) {
        rebuild_blocks(true);
        return true;
    }
    return n > 0u || dc.refresh_sidebar;
}

/* ============================ slash commands + submit ============================ */

static void refresh_sessions_ui(void)
{
    uint32_t total = g_store.count;
    uint32_t start = (total > AGENT_SESS_SLOTS) ? (total - AGENT_SESS_SLOTS) : 0u;
    uint32_t vis_cnt = total - start;
    for (uint32_t i = 0u; i < AGENT_SESS_SLOTS; i++) {
        if (g_sess_slots[i].row == EGUI_NULL_IDX) continue;
        bool vis = (i < vis_cnt);
        egui_set_visible(&g_ctx, g_sess_slots[i].row, vis);
        if (vis) {
            /* Show most recent sessions first */
            uint32_t sidx = total - 1u - i;
            const AgentSession *s = &g_store.sessions[sidx];
            g_sess_slots[i].store_idx = sidx;
            const char *pfx = "";
            if (s->run_state == AGENT_RUN_STREAMING)
                pfx = "* ";
            else if (s->run_state == AGENT_RUN_APPROVAL)
                pfx = "! ";
            else if (s->run_state == AGENT_RUN_ERROR)
                pfx = "x ";
            snprintf(g_sess_slots[i].label, sizeof(g_sess_slots[i].label), "%s%.44s", pfx,
                     s->title);
            egui_set_text(&g_ctx, g_sess_slots[i].row, g_sess_slots[i].label);
            egui_set_state(&g_ctx, g_sess_slots[i].row, ST_CHECKED, sidx == g_store.active);
        }
    }
}

static void switch_to_session(uint32_t sidx)
{
    if (sidx >= g_store.count) return;
    AgentSession *prev = agent_store_active(&g_store);
    if (prev && g_prompt != EGUI_NULL_IDX) {
        const char *cur_txt = egui_textarea_get_text(&g_ctx, g_prompt);
        snprintf(prev->draft, sizeof(prev->draft), "%s", cur_txt ? cur_txt : "");
    }
    g_store.active = sidx;
    g_prompt_queue_count = 0u;
    AgentSession *cur = agent_store_active(&g_store);
    if (cur && g_prompt != EGUI_NULL_IDX) {
        g_ac_suppress = true;
        egui_textarea_set_text(&g_ctx, g_prompt, cur->draft);
        egui_textarea_clear_history(&g_ctx, g_prompt);
        g_ac_suppress = false;
    }
    g_blocks_bound = false;
    sync_streaming_from_active();
    refresh_sessions_ui();
    rebuild_blocks(false);
    if (g_docview != EGUI_NULL_IDX) egui_docview_scroll_to_bottom(&g_ctx, g_docview);
    if (cur) {
        char msg[80];
        snprintf(msg, sizeof(msg), "Session: %.44s", cur->title);
        set_status(msg);
    }
    (void)agent_store_save(&g_store);
}

static void on_session_click(GuiIdx node, void *user)
{
    (void)user;
    for (uint32_t i = 0u; i < AGENT_SESS_SLOTS; i++) {
        if (g_sess_slots[i].row == node) {
            switch_to_session(g_sess_slots[i].store_idx);
            break;
        }
    }
}

static void record_prompt_history(const char *trimmed)
{
    if (!trimmed || !trimmed[0]) return;
    if (g_prompt_hist_count > 0u && strcmp(g_prompt_hist[g_prompt_hist_count - 1u], trimmed) == 0) {
        g_prompt_hist_pos = -1;
        return;
    }
    if (g_prompt_hist_count >= AGENT_HIST_MAX) {
        memmove(&g_prompt_hist[0], &g_prompt_hist[1],
                (AGENT_HIST_MAX - 1u) * sizeof(g_prompt_hist[0]));
        g_prompt_hist_count = AGENT_HIST_MAX - 1u;
    }
    snprintf(g_prompt_hist[g_prompt_hist_count++], sizeof(g_prompt_hist[0]), "%s", trimmed);
    g_prompt_hist_pos = -1;
}

static void dispatch_prompt_now(AgentSession *sess, const char *trimmed, const char *attach_path)
{
    if (!sess || !trimmed) return;
    char prompt_full[896];
    if (attach_path && attach_path[0]) {
        char att_summary[256];
        att_summary[0] = '\0';
        size_t off = 0u;
        const char *p = attach_path;
        while (*p && off + 16u < sizeof(att_summary)) {
            const char *nl = strchr(p, '\n');
            size_t seg = nl ? (size_t)(nl - p) : strlen(p);
            char one[256];
            if (seg >= sizeof(one)) seg = sizeof(one) - 1u;
            if (seg > 0u) {
                memcpy(one, p, seg);
                one[seg] = '\0';
                const char *bn = agent_basename(one);
                int n = snprintf(att_summary + off, sizeof(att_summary) - off, "%s%.48s",
                                 off > 0u ? ", " : "", bn);
                if (n > 0) off += (size_t)n;
            }
            if (!nl) break;
            p = nl + 1;
        }
        snprintf(prompt_full, sizeof(prompt_full), "%.500s\n[Attached: %.250s]", trimmed,
                 att_summary);
    } else {
        snprintf(prompt_full, sizeof(prompt_full), "%s", trimmed);
    }
    if (sess->turn_count == 0u || strcmp(sess->title, "eGUI zero-malloc session") == 0 ||
        strcmp(sess->title, "New Task") == 0) {
        snprintf(sess->title, sizeof(sess->title), "%.48s", trimmed);
    }
    AgentTurn *nt = agent_session_add_turn(sess, prompt_full);
    if (!nt) return;
    (void)agent_turn_find_or_add_tool(nt, 0, "dispatch_agent()");

    bool is_diff = (strncmp(trimmed, "/diff", 5) == 0);
    bool is_table = (strncmp(trimmed, "/table", 6) == 0 || strncmp(trimmed, "/verify", 7) == 0);
    uint32_t variant = is_diff ? 0u : (is_table ? 1u : (g_demo_seq % 3u));
    g_demo_seq++;

    bool mono_loaded = (g_ft && egui_ft_has_mono(g_ft));
    bool is_active = (sess == agent_store_active(&g_store));
    if (is_active && g_docview != EGUI_NULL_IDX) {
        egui_docview_set_flags(&g_ctx, g_docview,
                               (uint8_t)(EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_FOLLOW_BOTTOM |
                                         EGUI_DOCVIEW_SMOOTH_SCROLL));
    }

    PcWorkerSubmitOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.prompt = trimmed;
    opts.attach_paths = attach_path;
    opts.model = g_store.model;
    opts.effort = g_store.effort;
    opts.sandbox = g_store.sandbox;
    opts.cwd = sess->cwd;
    opts.variant = variant;
    opts.mono_loaded = mono_loaded;
    opts.structured_demo = !is_table; /* /table uses single-tool Markdown table showcase */

    sess->run_state = AGENT_RUN_STREAMING;
    sess->active_job_id = pc_worker_submit_ex(&g_worker, &opts);

    if (is_active) {
        set_streaming_ui(true);
        set_status("Streaming... 后台 agent 运行中 (pc_wake 驱动)");
        rebuild_blocks(true);
        if (g_docview != EGUI_NULL_IDX) egui_docview_scroll_to_bottom(&g_ctx, g_docview);
    }
    refresh_sessions_ui();
}

static void submit_prompt(const char *raw)
{
    char trimmed[512];
    size_t len = raw ? strlen(raw) : 0u;
    size_t start = 0u;
    while (start < len && isspace((unsigned char)raw[start]))
        start++;
    while (len > start && isspace((unsigned char)raw[len - 1u]))
        len--;
    size_t tlen = len - start;
    if (tlen >= sizeof(trimmed)) tlen = sizeof(trimmed) - 1u;
    if (tlen > 0u) memcpy(trimmed, raw + start, tlen);
    trimmed[tlen] = '\0';

    if (strcmp(trimmed, "/clear") == 0) {
        clear_attachments();
        if (g_prompt != EGUI_NULL_IDX) {
            egui_textarea_set_text(&g_ctx, g_prompt, "");
            egui_textarea_clear_history(&g_ctx, g_prompt);
        }
        reset_to_welcome_session();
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
    if (strncmp(trimmed, "/cd ", 4) == 0) {
        const char *np = trimmed + 4;
        while (*np == ' ')
            np++;
        struct stat st;
        if (np[0] && stat(np, &st) == 0 && S_ISDIR(st.st_mode)) {
            AgentSession *as = agent_store_active(&g_store);
            if (as) snprintf(as->cwd, sizeof(as->cwd), "%.255s", np);
            reload_workspace_tree();
            refresh_git_inspector(true);
            char msg[128];
            snprintf(msg, sizeof(msg), "Workspace -> %.96s", np);
            set_status(msg);
        } else {
            set_status("Directory not found · 目录不存在");
        }
        if (g_prompt != EGUI_NULL_IDX) {
            egui_textarea_set_text(&g_ctx, g_prompt, "");
            egui_textarea_clear_history(&g_ctx, g_prompt);
        }
        return;
    }

    if (trimmed[0] == '\0' && g_attach_count == 0u) {
        set_status("请输入指令或拖入文件 · Enter a prompt or drop a file");
        return;
    }
    if (trimmed[0] == '\0') {
        snprintf(trimmed, sizeof(trimmed), "Inspect attached file(s) and summarize key points.");
    }

    record_prompt_history(trimmed);
    char att_copy[512];
    join_attachments(att_copy, sizeof(att_copy));
    clear_attachments();

    if (g_prompt != EGUI_NULL_IDX) {
        egui_textarea_set_text(&g_ctx, g_prompt, "");
        egui_textarea_clear_history(&g_ctx, g_prompt);
    }

    if (g_streaming && !g_headless_mode) {
        if (g_prompt_queue_count < AGENT_QUEUE_MAX) {
            snprintf(g_prompt_queue[g_prompt_queue_count], sizeof(g_prompt_queue[0]), "%s",
                     trimmed);
            snprintf(g_queue_attach[g_prompt_queue_count], sizeof(g_queue_attach[0]), "%s",
                     att_copy);
            g_prompt_queue_count++;
            char qmsg[96];
            snprintf(qmsg, sizeof(qmsg), "Queued (%u) · 当前任务完成后自动发送",
                     (unsigned)g_prompt_queue_count);
            set_status(qmsg);
            return;
        }
    }

    if (g_streaming) {
        pc_worker_cancel(&g_worker);
        AgentSession *prev = agent_store_active(&g_store);
        if (prev) {
            prev->run_state = AGENT_RUN_DONE;
            prev->active_job_id = 0u;
        }
    }

    AgentSession *sess = agent_store_active(&g_store);
    if (!sess) sess = agent_store_new_session(&g_store, trimmed, active_cwd(), "master");
    if (sess) dispatch_prompt_now(sess, trimmed, att_copy);
}

static void on_prompt_submit(GuiIdx node, const char *text, void *user)
{
    (void)user;
    submit_prompt(text ? text : egui_textarea_get_text(&g_ctx, node));
}

static void on_action_btn_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_streaming)
        on_stop_click(EGUI_NULL_IDX, NULL);
    else
        submit_prompt(egui_textarea_get_text(&g_ctx, g_prompt));
}

static void on_queue_btn_click(GuiIdx node, void *user)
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
    g_prompt_queue_count = 0u;
    AgentSession *sess = agent_store_active(&g_store);
    if (sess) {
        sess->run_state = AGENT_RUN_IDLE;
        sess->active_job_id = 0u;
        if (sess->turn_count > 0u) {
            AgentTurn *lt = &sess->turns[sess->turn_count - 1u];
            for (uint32_t k = 0u; k < lt->tool_count; k++) {
                if (lt->tools[k].status == EGUI_DOC_STATUS_RUNNING) {
                    lt->tools[k].status = EGUI_DOC_STATUS_OK;
                }
                lt->tools[k].awaiting_approval = false;
            }
        }
    }
    refresh_sessions_ui();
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
    sync_jump_bar();
}

static void on_model_select(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    static const char *names[3] = {"Nova-Pro", "Nova-Fast", "Nova-Mini"};
    const char *m = names[idx < 3u ? idx : 0u];
    snprintf(g_store.model, sizeof(g_store.model), "%s", m);
    char msg[64];
    snprintf(msg, sizeof(msg), "Model: %s", m);
    set_status(msg);
    (void)agent_store_save(&g_store);
}

static void on_effort_select(GuiIdx node, uint16_t idx, void *user)
{
    (void)node;
    (void)user;
    static const char *effs[3] = {"low", "medium", "high"};
    const char *e = effs[idx < 3u ? idx : 1u];
    snprintf(g_store.effort, sizeof(g_store.effort), "%s", e);
    char msg[64];
    snprintf(msg, sizeof(msg), "Reasoning effort: %s", e);
    set_status(msg);
    (void)agent_store_save(&g_store);
}

static void on_newtask_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    AgentSession *prev = agent_store_active(&g_store);
    if (prev && g_prompt != EGUI_NULL_IDX) {
        const char *cur_txt = egui_textarea_get_text(&g_ctx, g_prompt);
        snprintf(prev->draft, sizeof(prev->draft), "%s", cur_txt ? cur_txt : "");
    }
    pc_worker_reset_session_approval(&g_worker);
    (void)agent_store_new_session(&g_store, "New Task", active_cwd(), "master");
    if (g_prompt != EGUI_NULL_IDX) {
        g_ac_suppress = true;
        egui_textarea_set_text(&g_ctx, g_prompt, "");
        egui_textarea_clear_history(&g_ctx, g_prompt);
        g_ac_suppress = false;
    }
    g_blocks_bound = false;
    sync_streaming_from_active();
    refresh_sessions_ui();
    rebuild_blocks(false);
    set_status("New task · 输入你的指令开始新会话");
    (void)agent_store_save(&g_store);
}

static void on_sandbox_toggle(GuiIdx node, void *user)
{
    (void)user;
    if (strcmp(g_store.sandbox, "workspace-write") == 0) {
        snprintf(g_store.sandbox, sizeof(g_store.sandbox), "read-only");
        snprintf(g_sandbox_btn_label, sizeof(g_sandbox_btn_label), "Sandbox: Read-only");
        egui_set_state(&g_ctx, node, ST_CHECKED, true);
        set_status("Sandbox: read-only · 只读沙箱");
    } else if (strcmp(g_store.sandbox, "read-only") == 0) {
        snprintf(g_store.sandbox, sizeof(g_store.sandbox), "full-access");
        snprintf(g_sandbox_btn_label, sizeof(g_sandbox_btn_label), "Sandbox: Full");
        egui_set_state(&g_ctx, node, ST_CHECKED, false);
        set_status("Sandbox: full-access · 完全权限");
    } else {
        snprintf(g_store.sandbox, sizeof(g_store.sandbox), "workspace-write");
        snprintf(g_sandbox_btn_label, sizeof(g_sandbox_btn_label), "Sandbox: Workspace");
        egui_set_state(&g_ctx, node, ST_CHECKED, false);
        set_status("Sandbox: workspace-write · 可写工作区");
    }
    egui_set_text(&g_ctx, node, g_sandbox_btn_label);
    (void)agent_store_save(&g_store);
}

/* ============================ autocomplete (/ @) ============================ */

static const GuiAutoItem g_slash_items[] = {{"/help", "Show slash commands", "/help ", 1u},
                                            {"/diff", "Preview unified diff", "/diff ", 2u},
                                            {"/table", "Render Markdown table", "/table ", 3u},
                                            {"/verify", "Run ASan/UBSan plan", "/verify ", 4u},
                                            {"/theme", "Toggle light / dark", "/theme", 5u},
                                            {"/clear", "New agent session", "/clear", 6u}};

static GuiAutoItem g_mention_items[5u + AGENT_MAX_ATTACH] = {
    {"@src/core/egui_core.c", "Node pool & tree", "@src/core/egui_core.c ", 10u},
    {"@src/core/egui_layout.c", "Integer flexbox", "@src/core/egui_layout.c ", 11u},
    {"@src/async/egui_async.c", "SPSC worker ring", "@src/async/egui_async.c ", 12u},
    {"@include/egui/egui.h", "Public API & types", "@include/egui/egui.h ", 13u},
    {"@CMakeLists.txt", "Build & ctest", "@CMakeLists.txt ", 14u},
    {NULL, NULL, NULL, 0u},
    {NULL, NULL, NULL, 0u},
    {NULL, NULL, NULL, 0u},
    {NULL, NULL, NULL, 0u}};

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
            for (uint32_t i = 0u; i < g_attach_count && i < AGENT_MAX_ATTACH; i++) {
                const char *base = agent_basename(g_attach_paths[i]);
                snprintf(g_mention_label[i], sizeof(g_mention_label[i]), "@%.60s", base);
                snprintf(g_mention_insert[i], sizeof(g_mention_insert[i]), "@%.60s ", base);
                g_mention_items[mcnt].label = g_mention_label[i];
                g_mention_items[mcnt].detail = "Attached file";
                g_mention_items[mcnt].insert = g_mention_insert[i];
                g_mention_items[mcnt].id = (uint32_t)(15u + i);
                mcnt++;
            }
            egui_autocomplete_open(&g_ctx, node, anchor, "Context files (@)", g_mention_items, mcnt,
                                   filter, on_ac_select, on_ac_close);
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
    AgentSession *sess = agent_store_active(&g_store);
    if (sess && block_idx < g_block_count) {
        AgentBlockMeta m = g_block_meta[block_idx];
        if (m.turn_idx < sess->turn_count) {
            AgentTurn *turn = &sess->turns[m.turn_idx];
            if (m.role == 2u) {
                turn->thinking_collapsed = collapsed;
            } else if (m.role == 1u && m.tool_idx < turn->tool_count) {
                turn->tools[m.tool_idx].collapsed = collapsed;
            }
        }
    }
    char msg[96];
    snprintf(msg, sizeof(msg), "Tool #%u %s", (unsigned)block_idx,
             collapsed ? "collapsed" : "expanded");
    set_status(msg);
}

static bool agent_has_parent_traversal(const char *rel)
{
    if (!rel) return true;
    const char *p = rel;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\\' || p[2] == '\0')) {
            return true;
        }
        while (*p && *p != '/' && *p != '\\')
            p++;
        while (*p == '/' || *p == '\\')
            p++;
    }
    return false;
}

static bool file_exists_in_cwd(const char *rel_or_abs, char *out_rel, size_t cap)
{
    if (!rel_or_abs || !rel_or_abs[0] || !out_rel || cap == 0u) return false;
    const char *p = rel_or_abs;
    if (strncmp(p, "egui://", 7) == 0) p += 7;
    if (!p[0] || p[0] == '/' || p[0] == '\\' || agent_has_parent_traversal(p)) return false;

#if defined(__linux__) || defined(__APPLE__)
    const char *cwd = active_cwd();
    char base_real[PATH_MAX];
    if (!realpath((cwd && cwd[0]) ? cwd : ".", base_real)) return false;
    char full[PATH_MAX];
    int fn = snprintf(full, sizeof(full), "%s/%s", base_real, p);
    if (fn < 0 || (size_t)fn >= sizeof(full)) return false;
    char file_real[PATH_MAX];
    if (!realpath(full, file_real)) return false;
    size_t rlen = strlen(base_real);
    if (strncmp(file_real, base_real, rlen) != 0 ||
        (rlen > 1u && file_real[rlen] != '/' && file_real[rlen] != '\0')) {
        return false;
    }
    struct stat st;
    if (lstat(full, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(out_rel, cap, "%s", p);
        return true;
    }
    return false;
#else
    char full[512];
    if (strcmp(active_cwd(), ".") == 0) {
        snprintf(full, sizeof(full), "%.500s", p);
    } else {
        snprintf(full, sizeof(full), "%.240s/%.240s", active_cwd(), p);
    }
    struct stat st;
    if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(out_rel, cap, "%s", p);
        return true;
    }
    return false;
#endif
}

static void launch_url_external(const char *url)
{
#if defined(__linux__) || defined(__APPLE__)
    if (g_headless_mode || !url || !url[0]) return;
    pid_t pid = fork();
    if (pid == 0) {
        pid_t grand = fork();
        if (grand == 0) {
#if defined(__APPLE__)
            execlp("open", "open", url, (char *)NULL);
#else
            execlp("xdg-open", "xdg-open", url, (char *)NULL);
#endif
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
        }
    }
#else
    (void)url;
#endif
}

static void on_link_click(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                          const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    char ubuf[320];
    uint32_t ucopy =
        !url ? 0u : ((url_len < sizeof(ubuf)) ? url_len : (uint32_t)(sizeof(ubuf) - 1u));
    if (url && ucopy > 0u) memcpy(ubuf, url, ucopy);
    ubuf[ucopy] = '\0';

    char local_rel[320];
    if (file_exists_in_cwd(ubuf, local_rel, sizeof(local_rel))) {
        open_file_in_inspector(local_rel);
        char msg[128];
        snprintf(msg, sizeof(msg), "Opened %.96s in Files inspector", local_rel);
        set_status(msg);
        return;
    }
    if ((strncmp(ubuf, "http://", 7) == 0 || strncmp(ubuf, "https://", 8) == 0) &&
        !g_headless_mode) {
        launch_url_external(ubuf);
    }
    int ln = (label && label_len > 0u) ? (int)(label_len > 24u ? 24u : label_len) : 0;
    int un = (url && url_len > 0u) ? (int)(url_len > 64u ? 64u : url_len) : 0;
    char msg[128];
    snprintf(msg, sizeof(msg), "Link [%.*s] -> %.*s", ln, label ? label : "", un, url ? url : "");
    set_status(msg);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1800u);
}

static void on_block_action(GuiIdx node, uint32_t block_idx, uint32_t block_id, uint32_t action_id,
                            void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    AgentSession *sess = agent_store_active(&g_store);
    if (!sess) return;
    uint32_t ti = block_id >> 16;
    uint32_t ki = block_id & 0xFFFFu;
    if (ti >= sess->turn_count) return;
    AgentTurn *turn = &sess->turns[ti];
    if (ki >= turn->tool_count) return;
    AgentToolCall *tc = &turn->tools[ki];

    int decision = (action_id == 1u) ? 1 : ((action_id == 3u) ? 2 : 0);
    int32_t req_id = tc->approval_req_id;
    uint32_t jid = sess->active_job_id;
    tc->awaiting_approval = false;
    if (decision > 0) {
        tc->status = EGUI_DOC_STATUS_OK;
        sess->run_state = AGENT_RUN_STREAMING;
        set_status(decision == 2 ? "Approved for session · 本会话自动批准"
                                 : "Approved · 已批准执行并应用更改");
        egui_toast_show(&g_ctx, decision == 2 ? "Session approved" : "Action approved",
                        EGUI_TOAST_SUCCESS, 1500u);
    } else {
        tc->status = EGUI_DOC_STATUS_ERR;
        sess->run_state = AGENT_RUN_STREAMING;
        set_status("Rejected · 已拒绝操作");
        egui_toast_show(&g_ctx, "Action rejected", EGUI_TOAST_WARN, 1500u);
    }
    pc_worker_respond_approval(&g_worker, jid, req_id, decision,
                               decision > 0 ? "" : "Rejected in UI");
    refresh_sessions_ui();
    rebuild_blocks(false);
    (void)agent_store_save(&g_store);
}

static void sync_attach_ui(void)
{
    if (g_attach_row != EGUI_NULL_IDX) {
        egui_set_visible(&g_ctx, g_attach_row, g_attach_count > 0u);
    }
    for (uint32_t i = 0u; i < AGENT_MAX_ATTACH; i++) {
        if (g_attach_chips[i] == EGUI_NULL_IDX) continue;
        bool vis = (i < g_attach_count);
        egui_set_visible(&g_ctx, g_attach_chips[i], vis);
        if (vis) {
            snprintf(g_attach_labels[i], sizeof(g_attach_labels[i]), "%.54s",
                     agent_basename(g_attach_paths[i]));
            egui_set_text(&g_ctx, g_attach_chips[i], g_attach_labels[i]);
        }
    }
}

static void clear_attachments(void)
{
    g_attach_count = 0u;
    for (uint32_t i = 0u; i < AGENT_MAX_ATTACH; i++)
        g_attach_paths[i][0] = '\0';
    sync_attach_ui();
}

static void join_attachments(char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    out[0] = '\0';
    size_t off = 0u;
    for (uint32_t i = 0u; i < g_attach_count; i++) {
        if (!g_attach_paths[i][0]) continue;
        int n = snprintf(out + off, cap - off, "%s%s", (off > 0u) ? "\n" : "", g_attach_paths[i]);
        if (n <= 0 || off + (size_t)n >= cap) {
            off = cap - 1u;
            break;
        }
        off += (size_t)n;
    }
    out[off] = '\0';
}

static void on_attach_close(GuiIdx node, void *user)
{
    (void)user;
    for (uint32_t i = 0u; i < g_attach_count; i++) {
        if (g_attach_chips[i] == node) {
            if (i + 1u < g_attach_count) {
                memmove(&g_attach_paths[i], &g_attach_paths[i + 1u],
                        (g_attach_count - i - 1u) * sizeof(g_attach_paths[0]));
            }
            g_attach_count--;
            g_attach_paths[g_attach_count][0] = '\0';
            sync_attach_ui();
            set_status("附件已移除 · Attachment removed");
            break;
        }
    }
}

static void on_drop_file(const char *path, void *user)
{
    (void)user;
    if (!path || !path[0]) return;
    for (uint32_t i = 0u; i < g_attach_count; i++) {
        if (strcmp(g_attach_paths[i], path) == 0) {
            set_status("该文件已在附件列表");
            return;
        }
    }
    if (g_attach_count >= AGENT_MAX_ATTACH) {
        set_status("最多附加 4 个文件 · Attachment limit reached");
        egui_toast_show(&g_ctx, "Max 4 attachments", EGUI_TOAST_WARN, 1500u);
        return;
    }
    snprintf(g_attach_paths[g_attach_count], sizeof(g_attach_paths[0]), "%s", path);
    g_attach_count++;
    sync_attach_ui();
    char msg[128];
    snprintf(msg, sizeof(msg), "已附加 %s (%u/%u) · 按 Enter 发送", agent_basename(path),
             (unsigned)g_attach_count, (unsigned)AGENT_MAX_ATTACH);
    set_status(msg);
    egui_toast_show(&g_ctx, "File attached to agent", EGUI_TOAST_INFO, 1600u);
    pc_wake();
}

/* ============================ find, jump, topbar, menu ============================ */

static void sync_topbar_and_usage(void)
{
    const AgentSession *as = agent_store_active(&g_store);
    if (g_thread_title_lbl != EGUI_NULL_IDX) {
        snprintf(g_thread_title_buf, sizeof(g_thread_title_buf), "%.42s",
                 (as && as->title[0]) ? as->title : "Nova Agent");
        egui_set_text(&g_ctx, g_thread_title_lbl, g_thread_title_buf);
    }
    if (g_usage_lbl != EGUI_NULL_IDX) {
        const char *u = "";
        if (as && as->turn_count > 0u) {
            const AgentTurn *lt = &as->turns[as->turn_count - 1u];
            if (lt->usage_label[0]) u = lt->usage_label;
        }
        snprintf(g_usage_text, sizeof(g_usage_text), "%s", u);
        egui_set_text(&g_ctx, g_usage_lbl, g_usage_text);
    }
}

static void sync_jump_bar(void)
{
    if (g_jump_bar == EGUI_NULL_IDX || g_docview == EGUI_NULL_IDX) return;
    GuiRect vp;
    int32_t ch = 0, sy = 0;
    bool show = false;
    if (egui_docview_viewport(&g_ctx, g_docview, &vp, &ch, &sy)) {
        int32_t vh = (int32_t)vp.y2 - (int32_t)vp.y1 + 1;
        if (ch > vh + 8 && !egui_docview_is_at_bottom(&g_ctx, g_docview)) show = true;
    }
    if (egui_is_visible(&g_ctx, g_jump_bar) != show) {
        egui_set_visible(&g_ctx, g_jump_bar, show);
    }
}

static bool ci_contains(const char *hay, uint32_t hlen, const char *needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    if (hlen < nlen) return false;
    for (uint32_t i = 0u; i <= hlen - (uint32_t)nlen; i++) {
        size_t j = 0u;
        while (j < nlen &&
               tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) {
            j++;
        }
        if (j == nlen) return true;
    }
    return false;
}

static void scroll_to_find_hit(uint32_t hit_idx)
{
    if (hit_idx >= g_find_hit_count || g_docview == EGUI_NULL_IDX) return;
    g_find_hit_cur = hit_idx;
    uint32_t bidx = g_find_hits[hit_idx];
    GuiRect br, vp;
    int32_t ch = 0, sy = 0;
    if (egui_docview_block_rect(&g_ctx, g_docview, bidx, &br) &&
        egui_docview_viewport(&g_ctx, g_docview, &vp, &ch, &sy)) {
        int32_t target = sy + ((int32_t)br.y1 - (int32_t)vp.y1) - 12;
        if (target < 0) target = 0;
        egui_docview_scroll_to(&g_ctx, g_docview, target);
    }
    snprintf(g_find_cnt_text, sizeof(g_find_cnt_text), "%u / %u", (unsigned)(g_find_hit_cur + 1u),
             (unsigned)g_find_hit_count);
    if (g_find_cnt_lbl != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_find_cnt_lbl, g_find_cnt_text);
    sync_jump_bar();
}

static void run_find_query(bool jump_first)
{
    g_find_hit_count = 0u;
    g_find_hit_cur = 0u;
    if (g_find_buf[0]) {
        for (uint32_t i = 0u; i < g_block_count && g_find_hit_count < 64u; i++) {
            const GuiDocBlock *b = &g_blocks[i];
            bool hit = (b->text && ci_contains(b->text, b->text_len, g_find_buf)) ||
                       (b->title && ci_contains(b->title, b->title_len, g_find_buf));
            if (hit) g_find_hits[g_find_hit_count++] = i;
        }
    }
    if (g_find_hit_count == 0u) {
        snprintf(g_find_cnt_text, sizeof(g_find_cnt_text), "0 / 0");
        if (g_find_cnt_lbl != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_find_cnt_lbl, g_find_cnt_text);
    } else if (jump_first) {
        scroll_to_find_hit(0u);
    } else {
        if (g_find_hit_cur >= g_find_hit_count) g_find_hit_cur = 0u;
        snprintf(g_find_cnt_text, sizeof(g_find_cnt_text), "%u / %u",
                 (unsigned)(g_find_hit_cur + 1u), (unsigned)g_find_hit_count);
        if (g_find_cnt_lbl != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_find_cnt_lbl, g_find_cnt_text);
    }
}

static void open_find_bar(void)
{
    g_find_visible = true;
    if (g_find_bar != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_find_bar, true);
    if (g_find_in != EGUI_NULL_IDX) focus_widget(g_find_in);
    run_find_query(true);
}

static void close_find_bar(void)
{
    g_find_visible = false;
    if (g_find_bar != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_find_bar, false);
    if (g_prompt != EGUI_NULL_IDX) focus_widget(g_prompt);
}

static void on_find_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    run_find_query(true);
}

static void on_find_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    if (g_find_hit_count > 0u) {
        scroll_to_find_hit((g_find_hit_cur + 1u) % g_find_hit_count);
    }
}

static void on_find_prev_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_find_hit_count > 0u) {
        uint32_t prev = (g_find_hit_cur == 0u) ? (g_find_hit_count - 1u) : (g_find_hit_cur - 1u);
        scroll_to_find_hit(prev);
    }
}

static void on_find_next_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_find_hit_count > 0u) {
        scroll_to_find_hit((g_find_hit_cur + 1u) % g_find_hit_count);
    }
}

static void on_find_close_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    close_find_bar();
}

static void on_more_menu_select(uint16_t index, void *user)
{
    (void)user;
    AgentSession *as = agent_store_active(&g_store);
    if (!as) return;
    if (index == 0u) {
        if (as->turn_count > 0u && as->turns[as->turn_count - 1u].reply_md.len > 0u) {
            pc_set_clipboard_text(as->turns[as->turn_count - 1u].reply_md.data);
            set_status("Copied last reply to clipboard");
            egui_toast_show(&g_ctx, "Copied last reply", EGUI_TOAST_SUCCESS, 1500u);
        }
    } else if (index == 1u) {
        if (as->turn_count > 0u && as->turns[as->turn_count - 1u].user_prompt.data) {
            char rp[512];
            snprintf(rp, sizeof(rp), "%s", as->turns[as->turn_count - 1u].user_prompt.data);
            char *nl = strstr(rp, "\n[Attached:");
            if (nl) *nl = '\0';
            submit_prompt(rp);
        }
    } else if (index == 2u) {
        if (agent_store_fork_session(&g_store, g_store.active)) {
            g_blocks_bound = false;
            sync_streaming_from_active();
            refresh_sessions_ui();
            rebuild_blocks(false);
            set_status("Forked current session");
            egui_toast_show(&g_ctx, "Session forked", EGUI_TOAST_INFO, 1500u);
            (void)agent_store_save(&g_store);
        }
    } else if (index == 3u) {
        char path[96];
#if defined(__linux__) || defined(__APPLE__)
        snprintf(path, sizeof(path), "/tmp/nova_session_%u_XXXXXX", (unsigned)as->id);
        int fd = mkstemp(path);
        FILE *fp = (fd >= 0) ? fdopen(fd, "w") : NULL;
        if (!fp && fd >= 0) {
            close(fd);
            (void)unlink(path);
        }
#else
        snprintf(path, sizeof(path), "/tmp/nova_session_%u.md", (unsigned)as->id);
        FILE *fp = fopen(path, "wx");
#endif
        if (fp) {
            for (uint32_t i = 0u; i < as->turn_count; i++) {
                const AgentTurn *t = &as->turns[i];
                (void)fprintf(fp, "## User\n%s\n\n## Nova\n%s\n\n---\n\n",
                              t->user_prompt.data ? t->user_prompt.data : "",
                              t->reply_md.data ? t->reply_md.data : "");
            }
            (void)fclose(fp);
            char msg[128];
            snprintf(msg, sizeof(msg), "Exported -> %s", path);
            set_status(msg);
            egui_toast_show(&g_ctx, "Exported Markdown", EGUI_TOAST_SUCCESS, 1600u);
        }
    } else if (index == 4u) {
        if (g_streaming) on_stop_click(EGUI_NULL_IDX, NULL);
        (void)agent_store_delete_session(&g_store, g_store.active);
        if (g_store.count == 0u)
            reset_to_welcome_session();
        else {
            g_blocks_bound = false;
            sync_streaming_from_active();
            refresh_sessions_ui();
            rebuild_blocks(false);
        }
        set_status("Session deleted");
        (void)agent_store_save(&g_store);
    }
}

static void on_more_btn_click(GuiIdx node, void *user)
{
    (void)user;
    static const GuiMenuItem k_more_items[5] = {{"Copy Last Reply", 0u, NULL, NULL, 0u},
                                                {"Retry Last Turn", 0u, NULL, NULL, 0u},
                                                {"Fork Session", 0u, NULL, NULL, 0u},
                                                {"Export Markdown", 0u, NULL, NULL, 0u},
                                                {"Delete Session", 0u, NULL, NULL, 0u}};
    int16_t mx = 700, my = 46;
    if (node != EGUI_NULL_IDX) {
        mx = (int16_t)(g_ctx.nodes[node].x - 110);
        if (mx < 8) mx = 8;
        my = (int16_t)(g_ctx.nodes[node].y + g_ctx.nodes[node].h + 4);
    }
    egui_menu_open(&g_ctx, mx, my, k_more_items, 5u, on_more_menu_select);
}

/* ============================ command palette ============================ */

enum {
    CMD_THEME = 1,
    CMD_SUBMIT = 2,
    CMD_STOP = 3,
    CMD_BOTTOM = 4,
    CMD_CLEAR = 5,
    CMD_HELP = 6,
    CMD_DIFF = 7,
    CMD_TABLE = 8,
    CMD_NEWTASK = 9,
    CMD_INSPECTOR = 10,
    CMD_FIND = 11,
    CMD_FORK = 12
};

static const GuiCmdItem g_cmd_items[] = {{"Toggle Light / Dark", "Theme", "Ctrl+D", CMD_THEME},
                                         {"Toggle Inspector", "Workspace", "Ctrl+I", CMD_INSPECTOR},
                                         {"Find in Conversation", "Agent", "Ctrl+F", CMD_FIND},
                                         {"New Task", "Agent", "Ctrl+N", CMD_NEWTASK},
                                         {"Fork Session", "Agent", NULL, CMD_FORK},
                                         {"Submit Prompt", "Agent", "Enter", CMD_SUBMIT},
                                         {"Stop Generation", "Agent", "Esc", CMD_STOP},
                                         {"Scroll to Bottom", "Agent", NULL, CMD_BOTTOM},
                                         {"Show /help", "Help", NULL, CMD_HELP},
                                         {"Preview /diff", "Help", NULL, CMD_DIFF},
                                         {"Preview /table", "Help", NULL, CMD_TABLE}};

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
    case CMD_THEME:
        toggle_theme();
        break;
    case CMD_INSPECTOR:
        set_inspector_visible(!g_inspector_visible);
        break;
    case CMD_FIND:
        open_find_bar();
        break;
    case CMD_NEWTASK:
        on_newtask_click(EGUI_NULL_IDX, NULL);
        break;
    case CMD_FORK:
        on_more_menu_select(2u, NULL);
        break;
    case CMD_SUBMIT:
        submit_prompt(egui_textarea_get_text(&g_ctx, g_prompt));
        break;
    case CMD_STOP:
        on_stop_click(EGUI_NULL_IDX, NULL);
        break;
    case CMD_BOTTOM:
        on_bottom_click(EGUI_NULL_IDX, NULL);
        break;
    case CMD_HELP:
        submit_prompt("/help");
        break;
    case CMD_DIFF:
        submit_prompt("/diff");
        break;
    case CMD_TABLE:
        submit_prompt("/table");
        break;
    default:
        break;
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
        if ((int)key == 'i') {
            set_inspector_visible(!g_inspector_visible);
            return true;
        }
        if ((key == EGUI_KEY_UP || key == EGUI_KEY_DOWN) && g_prompt != EGUI_NULL_IDX &&
            g_prompt_hist_count > 0u) {
            if (key == EGUI_KEY_UP) {
                if (g_prompt_hist_pos < 0)
                    g_prompt_hist_pos = (int32_t)g_prompt_hist_count - 1;
                else if (g_prompt_hist_pos > 0)
                    g_prompt_hist_pos--;
            } else {
                if (g_prompt_hist_pos >= 0 &&
                    (uint32_t)(g_prompt_hist_pos + 1) < g_prompt_hist_count) {
                    g_prompt_hist_pos++;
                } else {
                    g_prompt_hist_pos = -1;
                }
            }
            const char *htxt = (g_prompt_hist_pos >= 0) ? g_prompt_hist[g_prompt_hist_pos] : "";
            g_ac_suppress = true;
            egui_textarea_set_text(&g_ctx, g_prompt, htxt);
            egui_textarea_set_caret(&g_ctx, g_prompt, (uint16_t)strlen(htxt));
            g_ac_suppress = false;
            return true;
        }
        if ((int)key == 'f') {
            open_find_bar();
            return true;
        }
        if ((int)key == '/') {
            egui_toast_show(&g_ctx, "Ctrl+K 面板 · Ctrl+B 侧栏 · Ctrl+I 检查器 · Ctrl+F 搜索",
                            EGUI_TOAST_INFO, 2600u);
            return true;
        }
    }
    if (key == EGUI_KEY_ESCAPE && g_find_visible) {
        close_find_bar();
        return true;
    }
    return false;
}

static void on_attach_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    char path[256];
    if (pc_open_file_dialog("Attach file to Nova", path, sizeof(path))) {
        on_drop_file(path, NULL);
    }
}

static void on_win_min_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    pc_window_minimize();
}

static void on_win_max_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    pc_window_toggle_max();
}

static void on_win_close_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_quit_requested = true;
}

/* ============================ theme + build ============================ */

static void toggle_theme(void)
{
    g_dark = !g_dark;
    g_store.dark_theme = g_dark;
    egui_set_theme(&g_ctx, g_dark ? &g_agent_dark_sheet : &g_agent_light_sheet);
    if (g_theme_btn != EGUI_NULL_IDX) {
        egui_set_icon(&g_ctx, g_theme_btn, g_dark ? EGUI_ICON_SUN : EGUI_ICON_MOON);
    }
    egui_toast_show(&g_ctx, g_dark ? "Dark theme" : "Light theme", EGUI_TOAST_INFO, 1600u);
}

static void agent_toggle_theme_cb(void *user)
{
    (void)user;
    toggle_theme();
}

static void on_theme_btn(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    toggle_theme();
}

static int16_t sidebar_target_h(const GuiCtx *ctx, GuiIdx node)
{
    if (!ctx || node == EGUI_NULL_IDX) return 0;
    GuiIdx parent = ctx->nodes[node].parent;
    if (parent != EGUI_NULL_IDX && ctx->nodes[parent].h > 0) {
        return ctx->nodes[parent].h;
    }
    if (ctx->nodes[node].h > 0) return ctx->nodes[node].h;
    return (int16_t)(ctx->hal.screen_h - 46);
}

static void on_sidebar_anim_step(GuiCtx *ctx, GuiIdx node, int32_t val, void *user)
{
    (void)user;
    egui_set_size(ctx, node, (int16_t)val, sidebar_target_h(ctx, node));
}

static void on_sidebar_anim_done(GuiCtx *ctx, GuiIdx node, void *user)
{
    (void)user;
    egui_clear_size(ctx, node);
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
        egui_clear_size(&g_ctx, g_sidebar);
        egui_set_visible(&g_ctx, g_sidebar, g_sidebar_visible);
        if (g_sidebar_div != EGUI_NULL_IDX)
            egui_set_visible(&g_ctx, g_sidebar_div, g_sidebar_visible);
        return;
    }
    if (g_sidebar_visible) {
        int16_t cur_w = g_ctx.nodes[g_sidebar].w;
        if (cur_w < 0 || cur_w > 244) cur_w = 0;
        egui_set_size(&g_ctx, g_sidebar, cur_w, sidebar_target_h(&g_ctx, g_sidebar));
        egui_set_visible(&g_ctx, g_sidebar, true);
        if (g_sidebar_div != EGUI_NULL_IDX) egui_set_visible(&g_ctx, g_sidebar_div, true);
        (void)egui_anim_start(&g_ctx, g_sidebar, 0x5B01u, cur_w, 244, 180u, EGUI_EASE_OUT_QUAD,
                              on_sidebar_anim_step, on_sidebar_anim_done);
    } else {
        int16_t cur_w = g_ctx.nodes[g_sidebar].w > 0 ? g_ctx.nodes[g_sidebar].w : 244;
        (void)egui_anim_start(&g_ctx, g_sidebar, 0x5B01u, cur_w, 0, 180u, EGUI_EASE_OUT_QUAD,
                              on_sidebar_anim_step, on_sidebar_anim_done);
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
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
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
            snprintf(g_tree_paths[idx], sizeof(g_tree_paths[idx]), "%.100s/%.47s", rel_prefix,
                     ents[i].name);
        } else {
            snprintf(g_tree_paths[idx], sizeof(g_tree_paths[idx]), "%.47s", ents[i].name);
        }
        g_tree_items[idx].label = g_tree_labels[idx];
        g_tree_items[idx].depth = depth;
        g_tree_items[idx].flags =
            ents[i].is_dir ? (uint8_t)(EGUI_TREE_HAS_CHILDREN |
                                       ((depth == 0u && (strcmp(ents[i].name, "src") == 0 ||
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

static const char *active_cwd(void)
{
    const AgentSession *as = agent_store_active(&g_store);
    if (as && as->cwd[0]) return as->cwd;
    if (g_cwd_arg[0]) return g_cwd_arg;
    return ".";
}

static void refresh_diff_viewer(void)
{
    if (g_diff_doc == EGUI_NULL_IDX) return;
    if (g_selected_diff_row >= 0 && (uint32_t)g_selected_diff_row < g_git_info.file_count) {
        const char *rp = g_git_files[g_selected_diff_row].path;
        (void)agent_git_file_diff(active_cwd(), rp, &g_diff_buf);
        g_diff_blk[0].title = g_git_files[g_selected_diff_row].path;
    } else {
        (void)agent_buf_set(&g_diff_buf,
                            g_git_info.is_repo ? "(Working tree clean)" : "(Not a Git repository)",
                            g_git_info.is_repo ? 20u : 22u);
        g_diff_blk[0].title = "Working Tree";
    }
    g_diff_blk[0].kind = EGUI_DOC_DIFF;
    g_diff_blk[0].title_len = (uint16_t)strlen(g_diff_blk[0].title);
    g_diff_blk[0].text = g_diff_buf.data ? g_diff_buf.data : "";
    g_diff_blk[0].text_len = g_diff_buf.len;
    egui_docview_set_blocks(&g_ctx, g_diff_doc, g_diff_blk, 1u);
}

static void refresh_git_inspector(bool reload_diff)
{
    agent_git_refresh(active_cwd(), &g_git_info, g_git_files, AGENT_GIT_MAX_FILES);
    AgentSession *as = agent_store_active(&g_store);
    if (as) {
        snprintf(as->branch, sizeof(as->branch), "%s", g_git_info.branch);
        as->added_lines = g_git_info.total_added;
        as->removed_lines = g_git_info.total_removed;
    }
    if (g_dir_lbl != EGUI_NULL_IDX) {
        snprintf(g_cwd_label, sizeof(g_cwd_label), "%.36s · %.32s", g_git_info.repo_name,
                 g_git_info.branch);
        egui_set_text(&g_ctx, g_dir_lbl, g_cwd_label);
    }
    if (g_diff_toggle_btn != EGUI_NULL_IDX) {
        if (g_git_info.file_count > 0u) {
            snprintf(g_diff_btn_label, sizeof(g_diff_btn_label), "Diff (%u)",
                     (unsigned)g_git_info.file_count);
        } else {
            snprintf(g_diff_btn_label, sizeof(g_diff_btn_label), "Diff");
        }
        egui_set_text(&g_ctx, g_diff_toggle_btn, g_diff_btn_label);
    }
    if (g_diff_list != EGUI_NULL_IDX) {
        egui_list_set_row_count(&g_ctx, g_diff_list, g_git_info.file_count);
        if (g_git_info.file_count == 0u) {
            g_selected_diff_row = -1;
        } else if (g_selected_diff_row < 0 ||
                   (uint32_t)g_selected_diff_row >= g_git_info.file_count) {
            g_selected_diff_row = 0;
        }
        egui_list_set_selected(&g_ctx, g_diff_list, g_selected_diff_row);
    }
    if (reload_diff) refresh_diff_viewer();
}

static void refresh_term_doc(void);

static void set_inspector_visible(bool vis)
{
    g_inspector_visible = vis;
    if (g_inspector == EGUI_NULL_IDX || g_main_split == EGUI_NULL_IDX) return;
    if (vis) {
        egui_set_visible(&g_ctx, g_inspector, true);
        egui_set_state(&g_ctx, g_main_split, ST_DISABLED, false);
        egui_splitter_set_min_sizes(&g_ctx, g_main_split, 400, 260);
        egui_splitter_set_sash_size(&g_ctx, g_main_split, 4);
        egui_splitter_set_ratio(&g_ctx, g_main_split, g_insp_ratio);
        refresh_git_inspector(true);
        if (g_insp_tabs != EGUI_NULL_IDX && egui_tabs_get_active(&g_ctx, g_insp_tabs) == 2u) {
            refresh_term_doc();
        }
    } else {
        g_insp_ratio = egui_splitter_get_ratio(&g_ctx, g_main_split);
        if (g_insp_ratio < 350 || g_insp_ratio > 800) g_insp_ratio = 620;
        egui_set_visible(&g_ctx, g_inspector, false);
        egui_set_state(&g_ctx, g_main_split, ST_DISABLED, true);
        egui_splitter_set_min_sizes(&g_ctx, g_main_split, 400, 0);
        egui_splitter_set_sash_size(&g_ctx, g_main_split, 2);
        egui_splitter_set_ratio(&g_ctx, g_main_split, 1000);
    }
}

static void on_diff_toggle_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    set_inspector_visible(!g_inspector_visible);
}

static void on_insp_refresh_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    refresh_git_inspector(true);
    set_status("Git inspector refreshed");
}

static void on_insp_close_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    set_inspector_visible(false);
}

static void on_split_change(GuiIdx node, int16_t ratio, void *user)
{
    (void)node;
    (void)user;
    if (g_inspector_visible && ratio >= 350 && ratio <= 820) g_insp_ratio = ratio;
}

static void get_diff_cell(GuiIdx node, uint32_t row, uint8_t col, char *out, uint16_t cap,
                          void *user)
{
    (void)node;
    (void)user;
    if (!out || cap == 0u || row >= g_git_info.file_count) return;
    const AgentGitFile *gf = &g_git_files[row];
    if (col == 0u)
        snprintf(out, cap, "%s", gf->status);
    else if (col == 1u)
        snprintf(out, cap, "%s", gf->path);
    else
        snprintf(out, cap, "+%d -%d", (int)gf->added, (int)gf->removed);
}

static void on_diff_select(GuiIdx node, uint32_t row, void *user)
{
    (void)node;
    (void)user;
    g_selected_diff_row = (int32_t)row;
    refresh_diff_viewer();
}

static void on_stage_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_selected_diff_row < 0 || (uint32_t)g_selected_diff_row >= g_git_info.file_count) return;
    const char *rp = g_git_files[g_selected_diff_row].path;
    if (agent_git_stage_file(active_cwd(), rp)) {
        refresh_git_inspector(true);
        set_status("Staged file via git add");
        egui_toast_show(&g_ctx, "Staged file", EGUI_TOAST_SUCCESS, 1400u);
    } else {
        set_status("git add failed");
    }
}

static void on_revert_confirm(uint8_t button, void *user)
{
    (void)user;
    if (button != EGUI_MSGBOX_YES) return;
    if (g_selected_diff_row < 0 || (uint32_t)g_selected_diff_row >= g_git_info.file_count) return;
    const char *rp = g_git_files[g_selected_diff_row].path;
    if (agent_git_revert_file(active_cwd(), rp)) {
        refresh_git_inspector(true);
        set_status("Reverted file changes");
        egui_toast_show(&g_ctx, "File reverted", EGUI_TOAST_WARN, 1400u);
    } else {
        set_status("git checkout failed");
    }
}

static void on_revert_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_selected_diff_row < 0 || (uint32_t)g_selected_diff_row >= g_git_info.file_count) return;
    static char msg[320];
    snprintf(msg, sizeof(msg), "Discard uncommitted changes in %.220s?",
             g_git_files[g_selected_diff_row].path);
    egui_msgbox_open(&g_ctx, "Revert File", msg, EGUI_MSGBOX_YES | EGUI_MSGBOX_NO,
                     on_revert_confirm);
}

static void focus_widget(GuiIdx target)
{
    if (target == EGUI_NULL_IDX) return;
    if (g_ctx.focused_node != EGUI_NULL_IDX && g_ctx.focused_node != target) {
        egui_set_state(&g_ctx, g_ctx.focused_node, ST_FOCUSED, false);
    }
    g_ctx.focused_node = target;
    egui_set_state(&g_ctx, target, ST_FOCUSED, true);
}

static void insert_into_composer(const char *snippet)
{
    if (!snippet || g_prompt == EGUI_NULL_IDX) return;
    uint16_t cur = egui_textarea_get_caret(&g_ctx, g_prompt);
    g_ac_suppress = true;
    (void)egui_textarea_replace_range(&g_ctx, g_prompt, cur, cur, snippet);
    g_ac_suppress = false;
    focus_widget(g_prompt);
}

static void on_comment_diff_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (g_selected_diff_row < 0 || (uint32_t)g_selected_diff_row >= g_git_info.file_count) return;
    char ins[300];
    snprintf(ins, sizeof(ins), "@%.240s Review diff: ", g_git_files[g_selected_diff_row].path);
    insert_into_composer(ins);
    set_status("Inserted diff comment prompt");
}

static void open_file_in_inspector(const char *rel_path)
{
    if (!rel_path || !rel_path[0]) return;
    snprintf(g_insp_file_path, sizeof(g_insp_file_path), "%s", rel_path);
    if (!agent_git_read_preview(active_cwd(), rel_path, &g_file_buf, 32768u)) {
        (void)agent_buf_set(&g_file_buf, "(Unable to read file)", 21u);
    }
    if (g_file_lbl != EGUI_NULL_IDX) egui_set_text(&g_ctx, g_file_lbl, g_insp_file_path);
    if (g_file_doc != EGUI_NULL_IDX) {
        g_file_blk[0].kind = EGUI_DOC_CODE;
        g_file_blk[0].title = agent_basename(g_insp_file_path);
        g_file_blk[0].title_len = (uint16_t)strlen(g_file_blk[0].title);
        g_file_blk[0].text = g_file_buf.data ? g_file_buf.data : "";
        g_file_blk[0].text_len = g_file_buf.len;
        egui_docview_set_blocks(&g_ctx, g_file_doc, g_file_blk, 1u);
    }
    if (g_insp_tabs != EGUI_NULL_IDX) egui_tabs_set_active(&g_ctx, g_insp_tabs, 1u);
    if (!g_inspector_visible) set_inspector_visible(true);
}

static void on_mention_file_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    if (!g_insp_file_path[0]) return;
    char ins[280];
    snprintf(ins, sizeof(ins), "@%.250s ", g_insp_file_path);
    insert_into_composer(ins);
    set_status("Mentioned file in composer");
}

static void refresh_term_doc(void)
{
    if (g_term_doc == EGUI_NULL_IDX) return;
    g_term_blk[0].kind = EGUI_DOC_TOOL_CALL;
    g_term_blk[0].flags = (uint16_t)(EGUI_DOC_STATUS_OK | EGUI_DOC_ANSI);
    g_term_blk[0].title = "Workspace Terminal & Tool Log";
    g_term_blk[0].title_len = (uint16_t)strlen(g_term_blk[0].title);
    g_term_blk[0].text = g_term_buf.data ? g_term_buf.data : "(No command output yet)";
    g_term_blk[0].text_len = g_term_buf.data ? g_term_buf.len : 24u;
    egui_docview_set_blocks(&g_ctx, g_term_doc, g_term_blk, 1u);
    egui_docview_scroll_to_bottom(&g_ctx, g_term_doc);
}

static void append_term_log(const char *chunk, uint32_t len)
{
    if (!chunk || len == 0u) return;
    if (g_term_buf.len > 65536u) agent_buf_clear(&g_term_buf);
    (void)agent_buf_append(&g_term_buf, chunk, len);
    g_term_blk[0].text = g_term_buf.data ? g_term_buf.data : "(No command output yet)";
    g_term_blk[0].text_len = g_term_buf.data ? g_term_buf.len : 24u;
    if (g_inspector_visible && g_insp_tabs != EGUI_NULL_IDX &&
        egui_tabs_get_active(&g_ctx, g_insp_tabs) == 2u) {
        refresh_term_doc();
    }
}

static void run_terminal_input(void)
{
    if (g_term_in == EGUI_NULL_IDX || g_term_cmd_buf[0] == '\0') return;
    char cmd_copy[256];
    snprintf(cmd_copy, sizeof(cmd_copy), "%s", g_term_cmd_buf);
    g_term_cmd_buf[0] = '\0';
    (void)egui_input_bind(&g_ctx, g_term_in, g_term_cmd_buf, (uint16_t)sizeof(g_term_cmd_buf),
                          "Run shell command in workspace...");

    append_term_log("$ ", 2u);
    append_term_log(cmd_copy, (uint32_t)strlen(cmd_copy));
    append_term_log("\n", 1u);

    if (strcmp(g_store.sandbox, "read-only") == 0) {
        static const char k_ro_msg[] = "[blocked] Command execution disabled in read-only "
                                       "sandbox\n";
        append_term_log(k_ro_msg, (uint32_t)(sizeof(k_ro_msg) - 1u));
        set_status("Terminal blocked in read-only sandbox");
        refresh_term_doc();
        return;
    }

    AgentBuf out;
    agent_buf_init(&out);
    int ec = -1;
    (void)agent_git_run_cmd(active_cwd(), cmd_copy, &out, &ec);
    if (out.len > 0u) append_term_log(out.data, out.len);
    char foot[48];
    int fn = snprintf(foot, sizeof(foot), "\n[exit %d]\n", ec);
    if (fn > 0) append_term_log(foot, (uint32_t)fn);
    agent_buf_free(&out);
    refresh_term_doc();
}

static void on_term_run_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    run_terminal_input();
}

static void on_term_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    run_terminal_input();
}

static void on_insp_tab_change(GuiIdx node, uint16_t index, void *user)
{
    (void)node;
    (void)user;
    if (index == 0u)
        refresh_git_inspector(true);
    else if (index == 2u)
        refresh_term_doc();
}

static void init_workspace_tree(void)
{
    g_tree_count = 0u;
    scan_dir_rec(active_cwd(), "", 0u);
    if (g_tree_count == 0u) {
        static const char *const fb_lbl[4] = {"include", "egui.h", "src", "CMakeLists.txt"};
        static const char *const fb_pth[4] = {"include", "include/egui/egui.h", "src",
                                              "CMakeLists.txt"};
        static const uint8_t fb_dep[4] = {0u, 1u, 0u, 0u};
        static const uint8_t fb_flg[4] = {EGUI_TREE_HAS_CHILDREN | EGUI_TREE_EXPANDED, 0u,
                                          EGUI_TREE_HAS_CHILDREN, 0u};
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

static void reload_workspace_tree(void)
{
    init_workspace_tree();
    if (g_tree != EGUI_NULL_IDX) {
        egui_tree_set_items(&g_ctx, g_tree, g_tree_items, g_tree_count);
    }
}

static void on_tree_activate(GuiIdx node, uint16_t item_index, void *user)
{
    (void)node;
    (void)user;
    if (item_index >= g_tree_count) return;
    if ((g_tree_items[item_index].flags & EGUI_TREE_HAS_CHILDREN) != 0u) return;
    open_file_in_inspector(g_tree_paths[item_index]);
    char msg[120];
    snprintf(msg, sizeof(msg), "Previewing %.96s", g_tree_paths[item_index]);
    set_status(msg);
}

static void init_preview_image(void)
{
    for (uint32_t y = 0u; y < 24u; y++) {
        for (uint32_t x = 0u; x < 48u; x++) {
            uint32_t c = 0xFF1E293Bu;
            if (x == 0u || x == 47u || y == 0u || y == 23u)
                c = 0xFF334155u;
            else if (x < 12u && y > 2u && y < 21u)
                c = 0xFF0F172Au;
            else if (y >= 4u && y <= 8u && x >= 15u && x <= 42u)
                c = 0xFF38BDF8u;
            else if (y >= 11u && y <= 15u && x >= 15u && x <= 34u)
                c = 0xFF4ADE80u;
            else if (y >= 18u && y <= 20u && x >= 15u && x <= 44u)
                c = 0xFF2563EBu;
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
    const char *ui_font = g_font_arg[0] ? g_font_arg : getenv("EGUI_FONT");
    const char *cjk_font = g_cjk_font_arg[0] ? g_cjk_font_arg : getenv("EGUI_CJK_FONT");
    const char *mono_font = g_mono_font_arg[0] ? g_mono_font_arg : getenv("EGUI_MONO_FONT");
    if (ui_font && !ui_font[0]) ui_font = NULL;
    if (cjk_font && !cjk_font[0]) cjk_font = NULL;
    if (mono_font && !mono_font[0]) mono_font = NULL;
    g_ft = egui_ft_create_ex(ui_font, cjk_font, mono_font);
    if (g_ft) egui_set_font_backend(&g_ctx, egui_ft_backend(g_ft));
#endif
    pc_sync_dpi(&g_ctx, g_ft);
    egui_set_user_data(&g_ctx, NULL);
    egui_set_on_shortcut(&g_ctx, on_shortcut);
    pc_set_drop_file_cb(on_drop_file, NULL);

    GuiIdx root = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* ---- streamlined Nova top bar ---- */
    GuiIdx top = egui_add_node(&g_ctx, root, TAG_BOX, CLS_TOPBAR);

    g_sidebar_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
    egui_set_icon(&g_ctx, g_sidebar_btn, EGUI_ICON_SIDEBAR);
    egui_set_on_click(&g_ctx, g_sidebar_btn, on_sidebar_toggle);
    egui_set_tooltip(&g_ctx, g_sidebar_btn, "Toggle sidebar (Ctrl+B)");

    GuiIdx brand = egui_add_node(&g_ctx, top, TAG_LABEL, CLS_BRAND);
    egui_set_text(&g_ctx, brand, "Nova");

    g_thread_title_lbl = egui_add_node(&g_ctx, top, TAG_LABEL, CLS_HEADING);
    egui_set_text(&g_ctx, g_thread_title_lbl, g_thread_title_buf);

    g_dir_lbl = egui_add_node(&g_ctx, top, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_dir_lbl, AGENT_WORKDIR);

    (void)egui_add_node(&g_ctx, top, TAG_BOX, CLS_GROW);

    g_stream_spinner = egui_add_node(&g_ctx, top, TAG_SPINNER, 0);
    egui_set_visible(&g_ctx, g_stream_spinner, false);

    g_diff_toggle_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_diff_toggle_btn, g_diff_btn_label);
    egui_set_icon(&g_ctx, g_diff_toggle_btn, EGUI_ICON_FILE);
    egui_set_on_click(&g_ctx, g_diff_toggle_btn, on_diff_toggle_click);
    egui_set_tooltip(&g_ctx, g_diff_toggle_btn, "Toggle Git & File Inspector (Ctrl+I)");

    g_more_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, g_more_btn, "...");
    egui_set_on_click(&g_ctx, g_more_btn, on_more_btn_click);
    egui_set_tooltip(&g_ctx, g_more_btn, "Session actions");

    g_cmd_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
    egui_set_icon(&g_ctx, g_cmd_btn, EGUI_ICON_COMMAND);
    egui_set_on_click(&g_ctx, g_cmd_btn, on_open_cmd_btn);
    egui_set_tooltip(&g_ctx, g_cmd_btn, "Command palette (Ctrl+K)");

    g_theme_btn = egui_add_node(&g_ctx, top, TAG_BTN, CLS_GHOST);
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
    egui_set_text(&g_ctx, sb_title, "Nova · Sessions");
    (void)egui_add_node(&g_ctx, sb_hdr, TAG_BOX, CLS_GROW);
    g_newtask_btn = egui_add_node(&g_ctx, sb_hdr, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, g_newtask_btn, "New");
    egui_set_icon(&g_ctx, g_newtask_btn, EGUI_ICON_PLUS);
    egui_set_on_click(&g_ctx, g_newtask_btn, on_newtask_click);
    egui_set_tooltip(&g_ctx, g_newtask_btn, "Start a new agent task (Ctrl+N)");

    GuiIdx sb_hist = egui_add_node(&g_ctx, g_sidebar, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, sb_hist, "RECENT");
    for (uint32_t i = 0u; i < AGENT_SESS_SLOTS; i++) {
        g_sess_slots[i].row = egui_add_node(&g_ctx, g_sidebar, TAG_BTN, CLS_LIST_ITEM);
        egui_set_visible(&g_ctx, g_sess_slots[i].row, false);
        egui_set_on_click(&g_ctx, g_sess_slots[i].row, on_session_click);
        g_sess_slots[i].store_idx = 0u;
        g_sess_slots[i].label[0] = '\0';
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

    /* ---- center conversation + right draggable inspector inside TAG_SPLITTER ---- */
    g_main_split = egui_add_node(&g_ctx, workspace, TAG_SPLITTER, 0);
    egui_splitter_configure(&g_ctx, g_main_split, EGUI_SPLIT_HORIZONTAL, 1000);
    egui_splitter_set_min_sizes(&g_ctx, g_main_split, 400, 0);
    egui_splitter_set_sash_size(&g_ctx, g_main_split, 2);
    egui_splitter_set_on_change(&g_ctx, g_main_split, on_split_change);
    egui_set_state(&g_ctx, g_main_split, ST_DISABLED, true);

    GuiIdx main_pane = egui_add_node(&g_ctx, g_main_split, TAG_BOX, CLS_MAIN_PANE);

    /* centered single-column conversation */
    GuiIdx conv = egui_add_node(&g_ctx, main_pane, TAG_BOX, CLS_CONV);

    /* inline conversation find bar (Ctrl+F, hidden by default) */
    g_find_bar = egui_add_node(&g_ctx, conv, TAG_BOX, CLS_FIND_BAR);
    egui_set_visible(&g_ctx, g_find_bar, false);
    g_find_in = egui_add_node(&g_ctx, g_find_bar, TAG_INPUT, CLS_GROW);
    egui_input_bind(&g_ctx, g_find_in, g_find_buf, (uint16_t)sizeof(g_find_buf),
                    "Find in conversation...");
    egui_input_set_callbacks(&g_ctx, g_find_in, on_find_change, on_find_submit);
    g_find_cnt_lbl = egui_add_node(&g_ctx, g_find_bar, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_find_cnt_lbl, g_find_cnt_text);
    GuiIdx f_prev = egui_add_node(&g_ctx, g_find_bar, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, f_prev, "Prev");
    egui_set_on_click(&g_ctx, f_prev, on_find_prev_click);
    GuiIdx f_next = egui_add_node(&g_ctx, g_find_bar, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, f_next, "Next");
    egui_set_on_click(&g_ctx, f_next, on_find_next_click);
    GuiIdx f_cls = egui_add_node(&g_ctx, g_find_bar, TAG_BTN, CLS_GHOST);
    egui_set_icon(&g_ctx, f_cls, EGUI_ICON_CLOSE);
    egui_set_on_click(&g_ctx, f_cls, on_find_close_click);

    /* agent session stream (virtualized DocView) */
    g_docview = egui_add_node(&g_ctx, conv, TAG_DOCVIEW, CLS_GROW);
    egui_docview_set_flags(&g_ctx, g_docview,
                           (uint8_t)(EGUI_DOCVIEW_SELECTABLE | EGUI_DOCVIEW_SMOOTH_SCROLL));
    egui_docview_set_on_copy_code(&g_ctx, g_docview, on_copy_code);
    egui_docview_set_on_toggle_block(&g_ctx, g_docview, on_toggle_block);
    egui_docview_set_on_link_click(&g_ctx, g_docview, on_link_click);
    egui_docview_set_on_block_action(&g_ctx, g_docview, on_block_action);

    /* smart jump-to-latest pill (only visible when scrolled up) */
    g_jump_bar = egui_add_node(&g_ctx, conv, TAG_BOX, CLS_JUMP_BAR);
    egui_set_visible(&g_ctx, g_jump_bar, false);
    g_jump_btn = egui_add_node(&g_ctx, g_jump_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_jump_btn, "Jump to latest");
    egui_set_icon(&g_ctx, g_jump_btn, EGUI_ICON_ARROW_DOWN);
    egui_set_on_click(&g_ctx, g_jump_btn, on_bottom_click);

    /* Nova composer card */
    GuiIdx comp = egui_add_node(&g_ctx, conv, TAG_BOX, CLS_COMPOSER);

    g_attach_row = egui_add_node(&g_ctx, comp, TAG_BOX, CLS_ROW);
    egui_set_visible(&g_ctx, g_attach_row, false);
    for (uint32_t i = 0u; i < AGENT_MAX_ATTACH; i++) {
        g_attach_chips[i] = egui_add_node(&g_ctx, g_attach_row, TAG_CHIP, 0);
        egui_chip_set_flags(&g_ctx, g_attach_chips[i], EGUI_CHIP_CLOSABLE);
        egui_chip_set_on_close(&g_ctx, g_attach_chips[i], on_attach_close);
        egui_set_visible(&g_ctx, g_attach_chips[i], false);
    }

    g_prompt = egui_add_node(&g_ctx, comp, TAG_TEXTAREA, 0);
    egui_textarea_bind(&g_ctx, g_prompt, g_prompt_buf, (uint16_t)sizeof(g_prompt_buf),
                       "Ask Nova to build, inspect, or edit... (/ commands, @ files, Ctrl+F find)");
    egui_textarea_set_flags(&g_ctx, g_prompt,
                            (uint8_t)(EGUI_TEXTAREA_ENTER_SUBMIT | EGUI_TEXTAREA_MONO));
    egui_textarea_set_auto_grow(&g_ctx, g_prompt, true, 2u, 6u);
    egui_textarea_set_on_change(&g_ctx, g_prompt, on_prompt_change);
    egui_textarea_set_on_submit(&g_ctx, g_prompt, on_prompt_submit);

    GuiIdx btn_row = egui_add_node(&g_ctx, comp, TAG_BOX, CLS_ROW);
    g_attach_btn = egui_add_node(&g_ctx, btn_row, TAG_BTN, CLS_GHOST);
    egui_set_icon(&g_ctx, g_attach_btn, EGUI_ICON_PAPERCLIP);
    egui_set_on_click(&g_ctx, g_attach_btn, on_attach_btn);
    egui_set_tooltip(&g_ctx, g_attach_btn, "Attach local file");

    g_model_sel = egui_add_node(&g_ctx, btn_row, TAG_SELECT, 0);
    static const char *const model_opts[3] = {"Nova-Pro", "Nova-Fast", "Nova-Mini"};
    egui_select_set_options(&g_ctx, g_model_sel, model_opts, 3u, 0);
    egui_select_set_on_change(&g_ctx, g_model_sel, on_model_select);

    g_effort_sel = egui_add_node(&g_ctx, btn_row, TAG_SELECT, 0);
    static const char *const effort_opts[3] = {"Low", "Medium", "High"};
    egui_select_set_options(&g_ctx, g_effort_sel, effort_opts, 3u, 1);
    egui_select_set_on_change(&g_ctx, g_effort_sel, on_effort_select);

    g_sandbox_chip = egui_add_node(&g_ctx, btn_row, TAG_CHIP, 0);
    egui_set_text(&g_ctx, g_sandbox_chip, g_sandbox_btn_label);
    egui_chip_set_flags(&g_ctx, g_sandbox_chip, EGUI_CHIP_CHECKABLE);
    egui_set_on_click(&g_ctx, g_sandbox_chip, on_sandbox_toggle);

    (void)egui_add_node(&g_ctx, btn_row, TAG_BOX, CLS_GROW);

    g_usage_lbl = egui_add_node(&g_ctx, btn_row, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_usage_lbl, g_usage_text);

    g_queue_btn = egui_add_node(&g_ctx, btn_row, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, g_queue_btn, "Queue");
    egui_set_on_click(&g_ctx, g_queue_btn, on_queue_btn_click);
    egui_set_visible(&g_ctx, g_queue_btn, false);
    egui_set_tooltip(&g_ctx, g_queue_btn, "Queue follow-up prompt");

    g_action_btn = egui_add_node(&g_ctx, btn_row, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, g_action_btn, "Send");
    egui_set_icon(&g_ctx, g_action_btn, EGUI_ICON_SEND);
    egui_set_on_click(&g_ctx, g_action_btn, on_action_btn_click);
    egui_set_tooltip(&g_ctx, g_action_btn, "Send prompt (Enter)");

    g_status_label = egui_add_node(&g_ctx, conv, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_status_label, g_status_buf);

    /* ---- right inspector pane (Changes / Files / Terminal) ---- */
    g_inspector = egui_add_node(&g_ctx, g_main_split, TAG_BOX, CLS_INSPECTOR);
    egui_set_visible(&g_ctx, g_inspector, false);

    GuiIdx insp_hdr = egui_add_node(&g_ctx, g_inspector, TAG_BOX, CLS_ROW);
    GuiIdx insp_title = egui_add_node(&g_ctx, insp_hdr, TAG_LABEL, CLS_SECTION);
    egui_set_text(&g_ctx, insp_title, "INSPECTOR");
    (void)egui_add_node(&g_ctx, insp_hdr, TAG_BOX, CLS_GROW);
    GuiIdx insp_ref = egui_add_node(&g_ctx, insp_hdr, TAG_BTN, CLS_GHOST);
    egui_set_text(&g_ctx, insp_ref, "Sync");
    egui_set_on_click(&g_ctx, insp_ref, on_insp_refresh_click);
    egui_set_tooltip(&g_ctx, insp_ref, "Refresh git changes");
    GuiIdx insp_cls = egui_add_node(&g_ctx, insp_hdr, TAG_BTN, CLS_GHOST);
    egui_set_icon(&g_ctx, insp_cls, EGUI_ICON_CLOSE);
    egui_set_on_click(&g_ctx, insp_cls, on_insp_close_click);
    egui_set_tooltip(&g_ctx, insp_cls, "Close inspector (Ctrl+I)");

    g_insp_tabs = egui_add_node(&g_ctx, g_inspector, TAG_TABS, 0);
    static const char *const k_insp_tab_names[3] = {"Changes", "Files", "Terminal"};
    egui_tabs_set_items(&g_ctx, g_insp_tabs, k_insp_tab_names, 3u, 0u);
    egui_tabs_set_on_change(&g_ctx, g_insp_tabs, on_insp_tab_change);

    /* Tab 0: Changes */
    GuiIdx p_chg = egui_add_node(&g_ctx, g_inspector, TAG_BOX, CLS_INSP_PANE);
    g_diff_list = egui_add_node(&g_ctx, p_chg, TAG_LIST, 0);
    egui_list_configure(&g_ctx, g_diff_list, 0u, 24, get_diff_cell);
    static const char *const k_chg_hdrs[3] = {"St", "Path", "Stats"};
    static const uint16_t k_chg_w[3] = {28u, 170u, 68u};
    egui_list_set_columns(&g_ctx, g_diff_list, 3u, k_chg_hdrs, k_chg_w, 24);
    egui_list_set_callbacks(&g_ctx, g_diff_list, on_diff_select, NULL);

    GuiIdx chg_acts = egui_add_node(&g_ctx, p_chg, TAG_BOX, CLS_ROW);
    GuiIdx stage_b = egui_add_node(&g_ctx, chg_acts, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, stage_b, "Stage");
    egui_set_on_click(&g_ctx, stage_b, on_stage_click);
    GuiIdx rev_b = egui_add_node(&g_ctx, chg_acts, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, rev_b, "Revert");
    egui_set_on_click(&g_ctx, rev_b, on_revert_click);
    GuiIdx cmt_b = egui_add_node(&g_ctx, chg_acts, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, cmt_b, "Comment");
    egui_set_on_click(&g_ctx, cmt_b, on_comment_diff_click);

    g_diff_doc = egui_add_node(&g_ctx, p_chg, TAG_DOCVIEW, CLS_INSP_DOC);
    egui_docview_set_flags(&g_ctx, g_diff_doc, EGUI_DOCVIEW_SELECTABLE);
    egui_docview_set_on_copy_code(&g_ctx, g_diff_doc, on_copy_code);

    /* Tab 1: Files */
    GuiIdx p_file = egui_add_node(&g_ctx, g_inspector, TAG_BOX, CLS_INSP_PANE);
    GuiIdx file_bar = egui_add_node(&g_ctx, p_file, TAG_BOX, CLS_ROW);
    g_file_lbl = egui_add_node(&g_ctx, file_bar, TAG_LABEL, CLS_MUTED);
    egui_set_text(&g_ctx, g_file_lbl, "Select a file from WORKSPACE");
    (void)egui_add_node(&g_ctx, file_bar, TAG_BOX, CLS_GROW);
    GuiIdx mention_b = egui_add_node(&g_ctx, file_bar, TAG_BTN, CLS_ACTION);
    egui_set_text(&g_ctx, mention_b, "Mention @");
    egui_set_on_click(&g_ctx, mention_b, on_mention_file_click);
    g_file_doc = egui_add_node(&g_ctx, p_file, TAG_DOCVIEW, CLS_INSP_DOC);
    egui_docview_set_flags(&g_ctx, g_file_doc, EGUI_DOCVIEW_SELECTABLE);
    egui_docview_set_on_copy_code(&g_ctx, g_file_doc, on_copy_code);

    /* Tab 2: Terminal */
    GuiIdx p_term = egui_add_node(&g_ctx, g_inspector, TAG_BOX, CLS_INSP_PANE);
    GuiIdx term_bar = egui_add_node(&g_ctx, p_term, TAG_BOX, CLS_ROW);
    g_term_in = egui_add_node(&g_ctx, term_bar, TAG_INPUT, CLS_GROW);
    egui_input_bind(&g_ctx, g_term_in, g_term_cmd_buf, (uint16_t)sizeof(g_term_cmd_buf),
                    "Run shell command in workspace...");
    egui_input_set_callbacks(&g_ctx, g_term_in, NULL, on_term_submit);
    GuiIdx term_run_b = egui_add_node(&g_ctx, term_bar, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, term_run_b, "Run");
    egui_set_on_click(&g_ctx, term_run_b, on_term_run_click);
    g_term_doc = egui_add_node(&g_ctx, p_term, TAG_DOCVIEW, CLS_INSP_DOC);
    egui_docview_set_flags(&g_ctx, g_term_doc, EGUI_DOCVIEW_SELECTABLE);
    egui_docview_set_on_copy_code(&g_ctx, g_term_doc, on_copy_code);

    static GuiIdx insp_panels[3];
    insp_panels[0] = p_chg;
    insp_panels[1] = p_file;
    insp_panels[2] = p_term;
    egui_tabs_set_panels(&g_ctx, g_insp_tabs, insp_panels, 3u);

    bool persist = (!g_headless_mode || g_state_file_arg[0] != '\0');
    agent_store_init(&g_store, g_state_file_arg[0] ? g_state_file_arg : NULL, persist);
    if (agent_store_load(&g_store) && g_store.count > 0u) {
        if (g_store.dark_theme != g_dark) {
            g_dark = g_store.dark_theme;
            egui_set_theme(&g_ctx, g_dark ? &g_agent_dark_sheet : &g_agent_light_sheet);
            if (g_theme_btn != EGUI_NULL_IDX) {
                egui_set_icon(&g_ctx, g_theme_btn, g_dark ? EGUI_ICON_SUN : EGUI_ICON_MOON);
            }
        }
        if (g_model_sel != EGUI_NULL_IDX) {
            uint16_t model_idx = 0u;
            if (strcmp(g_store.model, "Nova-Fast") == 0) {
                model_idx = 1u;
            } else if (strcmp(g_store.model, "Nova-Mini") == 0) {
                model_idx = 2u;
            }
            egui_select_set_index(&g_ctx, g_model_sel, model_idx);
        }
        if (g_effort_sel != EGUI_NULL_IDX) {
            uint16_t effort_idx = 1u;
            if (strcmp(g_store.effort, "low") == 0) {
                effort_idx = 0u;
            } else if (strcmp(g_store.effort, "high") == 0) {
                effort_idx = 2u;
            }
            egui_select_set_index(&g_ctx, g_effort_sel, effort_idx);
        }
        if (g_sandbox_chip != EGUI_NULL_IDX) {
            bool checked = false;
            if (strcmp(g_store.sandbox, "read-only") == 0) {
                snprintf(g_sandbox_btn_label, sizeof(g_sandbox_btn_label), "Sandbox: Read-only");
                checked = true;
            } else if (strcmp(g_store.sandbox, "full-access") == 0) {
                snprintf(g_sandbox_btn_label, sizeof(g_sandbox_btn_label), "Sandbox: Full");
            } else {
                snprintf(g_sandbox_btn_label, sizeof(g_sandbox_btn_label), "Sandbox: Workspace");
            }
            egui_set_state(&g_ctx, g_sandbox_chip, ST_CHECKED, checked);
            egui_set_text(&g_ctx, g_sandbox_chip, g_sandbox_btn_label);
        }
        reload_workspace_tree();
        refresh_sessions_ui();
        rebuild_blocks(false);
        if (g_docview != EGUI_NULL_IDX) egui_docview_scroll_to_bottom(&g_ctx, g_docview);
    } else {
        reset_to_welcome_session();
    }
    if (!g_headless_mode) refresh_git_inspector(false);
}

/* ============================ main loop ============================ */

int main(int argc, char **argv)
{
    PcPortConfig cfg = {
        .title = "Nova Agent · eGUI",
        .width = 980,
        .height = 720,
        .min_width = 560,
        .min_height = 420,
        .headless = 0,
        .on_toggle_theme = agent_toggle_theme_cb,
    };
    const char *dump = NULL;
    const char *ai_prompt = NULL;
    const char *drop = NULL;
    const char *backend_cmd = NULL;
    int w = 0, h = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless"))
            cfg.headless = 1;
        else if (!strcmp(argv[i], "--borderless"))
            cfg.borderless = 1;
        else if (!strcmp(argv[i], "--gpu"))
            cfg.use_gpu = 1;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc &&
                 sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
            if (w < 1) w = 1;
            if (w > INT16_MAX) w = INT16_MAX;
            if (h < 1) h = 1;
            if (h > INT16_MAX) h = INT16_MAX;
            cfg.width = w;
            cfg.height = h;
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = argv[++i];
        else if (!strcmp(argv[i], "--ai-prompt") && i + 1 < argc)
            ai_prompt = argv[++i];
        else if (!strcmp(argv[i], "--drop") && i + 1 < argc)
            drop = argv[++i];
        else if (!strcmp(argv[i], "--backend-cmd") && i + 1 < argc)
            backend_cmd = argv[++i];
        else if (!strcmp(argv[i], "--state-file") && i + 1 < argc) {
            snprintf(g_state_file_arg, sizeof(g_state_file_arg), "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--cwd") && i + 1 < argc) {
            snprintf(g_cwd_arg, sizeof(g_cwd_arg), "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--font") && i + 1 < argc) {
            snprintf(g_font_arg, sizeof(g_font_arg), "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--cjk-font") && i + 1 < argc) {
            snprintf(g_cjk_font_arg, sizeof(g_cjk_font_arg), "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--mono-font") && i + 1 < argc) {
            snprintf(g_mono_font_arg, sizeof(g_mono_font_arg), "%s", argv[++i]);
        }
    }
    agent_buf_init(&g_diff_buf);
    agent_buf_init(&g_file_buf);
    agent_buf_init(&g_term_buf);
    g_headless_mode = (cfg.headless != 0);
    g_borderless_mode = (cfg.borderless != 0);
    if (cfg.headless && !dump) dump = "nova_agent.ppm";

    if (pc_init(&cfg) != 0) return 1;
    if (!pc_worker_init(&g_worker, on_worker_wake, NULL, cfg.headless ? 0u : 20u)) {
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
                for (int k = 0; k < 1500; k++) {
                    while (drain_worker_events()) {
                    }
                    if (!g_streaming && !pc_worker_is_busy(&g_worker)) {
                        while (drain_worker_events()) {
                        }
                        break;
                    }
                    SDL_Delay(2u);
                }
                if (g_docview != EGUI_NULL_IDX) {
                    egui_docview_scroll_to_bottom(&g_ctx, g_docview);
                }
            } else if (!strcmp(argv[i], "--stop-ai")) {
                on_stop_click(EGUI_NULL_IDX, NULL);
            } else if (!strcmp(argv[i], "--cmd-palette")) {
                open_cmd_palette();
            } else if (!strcmp(argv[i], "--toggle-sidebar")) {
                on_sidebar_toggle(EGUI_NULL_IDX, NULL);
            } else if (!strcmp(argv[i], "--toggle-inspector")) {
                set_inspector_visible(!g_inspector_visible);
            } else if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
                const char *th = argv[++i];
                g_dark = (strcmp(th, "dark") == 0);
                egui_set_theme(&g_ctx, g_dark ? &g_agent_dark_sheet : &g_agent_light_sheet);
            } else if ((!strcmp(argv[i], "--size") || !strcmp(argv[i], "--dump") ||
                        !strcmp(argv[i], "--ai-prompt") || !strcmp(argv[i], "--drop") ||
                        !strcmp(argv[i], "--backend-cmd") || !strcmp(argv[i], "--state-file") ||
                        !strcmp(argv[i], "--cwd") || !strcmp(argv[i], "--font") ||
                        !strcmp(argv[i], "--cjk-font") || !strcmp(argv[i], "--mono-font")) &&
                       i + 1 < argc) {
                i++;
                continue;
            }
            egui_render_frame(&g_ctx, pc_tile_bufs());
        }
        pc_dump_ppm(dump);
    } else {
        if (g_prompt != EGUI_NULL_IDX) focus_widget(g_prompt);
        int redraw = 1;
        for (;;) {
            if (g_quit_requested || !pc_poll(&g_ctx, &redraw, 100) || g_quit_requested) break;
            if (drain_worker_events()) redraw = 1;
            sync_jump_bar();
            if (redraw || g_ctx.has_dirty) {
                egui_render_frame(&g_ctx, pc_tile_bufs());
                pc_present();
                redraw = 0;
            }
        }
    }

    pc_worker_shutdown(&g_worker);
    (void)agent_store_save(&g_store);
    agent_buf_free(&g_diff_buf);
    agent_buf_free(&g_file_buf);
    agent_buf_free(&g_term_buf);
    free(g_blocks);
    free(g_block_meta);
    g_blocks = NULL;
    g_block_meta = NULL;
    agent_store_free(&g_store);
    if (g_ft) egui_ft_destroy(g_ft);
    pc_shutdown();
    return 0;
}
