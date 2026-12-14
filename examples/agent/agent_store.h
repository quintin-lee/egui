/*
 * agent_store.h - Multi-session, unbounded buffer & JSONL persistence store
 *                 for the Codex desktop workbench example (PC desktop only).
 */
#ifndef EGUI_AGENT_STORE_H
#define EGUI_AGENT_STORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char    *data;
    uint32_t len;
    uint32_t cap;
} AgentBuf;

typedef struct {
    int32_t  id;
    char     title[128];
    AgentBuf output;
    uint16_t status;
    bool     collapsed;
    bool     awaiting_approval;
    int32_t  approval_req_id;
} AgentToolCall;

typedef struct {
    AgentBuf       user_prompt;
    AgentBuf       thinking;
    AgentBuf       plan;
    AgentToolCall *tools;
    uint32_t       tool_count;
    uint32_t       tool_cap;
    AgentBuf       diff_text;
    AgentBuf       reply_md;
    uint32_t       tokens;
    uint8_t        context_pct;
    char           usage_label[64];
    bool           thinking_collapsed;
} AgentTurn;

typedef enum {
    AGENT_RUN_IDLE     = 0,
    AGENT_RUN_STREAMING = 1,
    AGENT_RUN_APPROVAL = 2,
    AGENT_RUN_DONE     = 3,
    AGENT_RUN_ERROR    = 4
} AgentRunState;

typedef struct {
    uint32_t   id;
    char       title[96];
    char       cwd[256];
    char       branch[64];
    char       draft[1024];
    AgentTurn *turns;
    uint32_t   turn_count;
    uint32_t   turn_cap;
    uint8_t    run_state;
    uint32_t   active_job_id;
    int32_t    added_lines;
    int32_t    removed_lines;
} AgentSession;

typedef struct {
    AgentSession *sessions;
    uint32_t      count;
    uint32_t      cap;
    uint32_t      active;
    uint32_t      next_id;
    char          state_path[512];
    bool          persist_enabled;
    char          model[64];
    char          effort[24];
    char          sandbox[32];
    bool          dark_theme;
} AgentStore;

void agent_buf_init(AgentBuf *b);
void agent_buf_free(AgentBuf *b);
void agent_buf_clear(AgentBuf *b);
bool agent_buf_set(AgentBuf *b, const char *s, uint32_t len);
bool agent_buf_append(AgentBuf *b, const char *s, uint32_t len);

void agent_store_init(AgentStore *st, const char *state_path, bool persist_enabled);
void agent_store_free(AgentStore *st);

AgentSession *agent_store_new_session(AgentStore *st, const char *title, const char *cwd,
                                      const char *branch);
bool agent_store_delete_session(AgentStore *st, uint32_t idx);
AgentSession *agent_store_fork_session(AgentStore *st, uint32_t src_idx);
AgentSession *agent_store_find_by_job(AgentStore *st, uint32_t job_id);
AgentSession *agent_store_active(AgentStore *st);

AgentTurn *agent_session_add_turn(AgentSession *sess, const char *user_prompt);
AgentToolCall *agent_turn_find_or_add_tool(AgentTurn *turn, int32_t tool_id, const char *title);

bool agent_store_save(const AgentStore *st);
bool agent_store_load(AgentStore *st);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_AGENT_STORE_H */
