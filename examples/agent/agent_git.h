/*
 * agent_git.h - Real Git status, diff, stage/revert, file preview, and shell
 *               command capture helpers for the Codex workbench inspector.
 */
#ifndef EGUI_AGENT_GIT_H
#define EGUI_AGENT_GIT_H

#include "agent_store.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char    status[4];
    char    path[256];
    int32_t added;
    int32_t removed;
} AgentGitFile;

typedef struct {
    bool     is_repo;
    char     cwd[256];
    char     repo_name[64];
    char     branch[64];
    uint32_t file_count;
    int32_t  total_added;
    int32_t  total_removed;
} AgentGitInfo;

/* Refreshes git repository metadata, branch, and changed file list. */
void agent_git_refresh(const char *cwd, AgentGitInfo *info, AgentGitFile *files,
                       uint32_t max_files);

/* Captures unified diff for `rel_path` (unstaged, staged, or synthetic untracked). */
bool agent_git_file_diff(const char *cwd, const char *rel_path, AgentBuf *out);

/* Stages or reverts `rel_path` in `cwd`. */
bool agent_git_stage_file(const char *cwd, const char *rel_path);
bool agent_git_revert_file(const char *cwd, const char *rel_path);

/* Reads UTF-8 text preview of `rel_path` up to `max_bytes`. */
bool agent_git_read_preview(const char *cwd, const char *rel_path, AgentBuf *out,
                            uint32_t max_bytes);

/* Runs `/bin/sh -c <cmd>` inside `cwd`, capturing combined stdout/stderr. */
bool agent_git_run_cmd(const char *cwd, const char *cmd, AgentBuf *out, int *out_exit_code);

#ifdef __cplusplus
}
#endif

#endif /* EGUI_AGENT_GIT_H */
