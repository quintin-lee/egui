/* tests/desktop/test_agent_store.c - unit tests for examples/agent store & git helpers. */
#if defined(__linux__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include "agent_git.h"
#include "agent_store.h"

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

static void test_agent_buf(void)
{
    AgentBuf b;
    agent_buf_init(&b);
    CHECK(b.data == NULL && b.len == 0u && b.cap == 0u);

    CHECK(agent_buf_set(&b, "hello", 5u));
    CHECK(b.len == 5u && strcmp(b.data, "hello") == 0);

    for (int i = 0; i < 64; i++) {
        CHECK(agent_buf_append(&b, "0123456789abcdef", 16u));
    }
    CHECK(b.len == 5u + 64u * 16u);
    CHECK(strlen(b.data) == b.len);

    agent_buf_clear(&b);
    CHECK(b.len == 0u && b.data != NULL && b.data[0] == '\0');
    CHECK(agent_buf_set(&b, NULL, 0u));
    CHECK(b.len == 0u);

    agent_buf_free(&b);
    agent_buf_free(&b); /* double free must be safe */
    CHECK(b.data == NULL && b.cap == 0u);
}

static void test_agent_store_lifecycle_and_persist(void)
{
    char tmp_dir[] = "/tmp/egui_agent_test_XXXXXX";
    char *dir = NULL;
#if defined(__linux__) || defined(__APPLE__)
    dir = mkdtemp(tmp_dir);
#endif
    CHECK(dir != NULL);
    if (!dir) return;

    char state_path[512];
    snprintf(state_path, sizeof(state_path), "%s/nested/sessions.jsonl", dir);

    AgentStore st;
    agent_store_init(&st, state_path, true);
    snprintf(st.model, sizeof(st.model), "Nova-Max");
    snprintf(st.effort, sizeof(st.effort), "high");
    snprintf(st.sandbox, sizeof(st.sandbox), "read-only");
    st.dark_theme = true;

    AgentSession *s1 = agent_store_new_session(&st, "Session One", dir, "main");
    CHECK(s1 != NULL && st.count == 1u && st.active == 0u);
    s1->active_job_id = 101u;
    snprintf(s1->draft, sizeof(s1->draft), "draft \"text\"\nline2");

    AgentTurn *t1 = agent_session_add_turn(s1, "Explain \"quotes\" \\ slashes\tand "
                                               "newlines\nplease");
    CHECK(t1 != NULL);
    CHECK(agent_buf_set(&t1->thinking, "step 1\nstep 2", 13u));
    CHECK(agent_buf_set(&t1->plan, "1. read\n2. edit", 15u));
    CHECK(agent_buf_set(&t1->diff_text, "--- a\n+++ b\n+ok\n", 15u));
    CHECK(agent_buf_set(&t1->reply_md, "## Done\n`code`", 14u));
    t1->tokens = 420u;
    t1->context_pct = 37u;
    t1->thinking_collapsed = true;
    snprintf(t1->usage_label, sizeof(t1->usage_label), "420 tok");

    AgentToolCall *tc = agent_turn_find_or_add_tool(t1, 7, "read_file");
    CHECK(tc != NULL && t1->tool_count == 1u);
    CHECK(agent_buf_append(&tc->output, "line1\nline2", 11u));
    tc->status = 2u;
    tc->collapsed = true;
    AgentToolCall *tc_same = agent_turn_find_or_add_tool(t1, 7, "read_file_updated");
    CHECK(tc_same == tc && t1->tool_count == 1u);

    CHECK(agent_store_find_by_job(&st, 101u) == s1);
    CHECK(agent_store_find_by_job(&st, 0u) == NULL);
    CHECK(agent_store_active(&st) == s1);

    AgentSession *s2 = agent_store_new_session(&st, "Session Two", dir, "feat/x");
    CHECK(s2 != NULL && st.count == 2u && st.active == 1u);
    AgentSession *s_fork = agent_store_fork_session(&st, 0u);
    CHECK(s_fork != NULL && st.count == 3u && s_fork->turn_count == 1u);
    /* Re-fetch s1 after realloc and verify fork independence */
    CHECK(agent_buf_set(&s_fork->turns[0].reply_md, "forked-only", 11u));
    CHECK(strcmp(st.sessions[0].turns[0].reply_md.data, "## Done\n`code`") == 0);

    CHECK(agent_store_save(&st));
    agent_store_free(&st);

    /* Reload from disk and verify exact round-trip */
    AgentStore loaded;
    agent_store_init(&loaded, state_path, true);
    CHECK(agent_store_load(&loaded));
    CHECK(loaded.count == 3u);
    CHECK(loaded.active == 2u);
    CHECK(loaded.dark_theme == true);
    CHECK(strcmp(loaded.model, "Nova-Max") == 0);
    CHECK(strcmp(loaded.effort, "high") == 0);
    CHECK(strcmp(loaded.sandbox, "read-only") == 0);
    CHECK(loaded.sessions[0].turn_count == 1u);
    CHECK(strcmp(loaded.sessions[0].title, "Session One") == 0);
    CHECK(strcmp(loaded.sessions[0].branch, "main") == 0);
    CHECK(strcmp(loaded.sessions[0].turns[0].user_prompt.data, "Explain \"quotes\" \\ slashes\tand "
                                                               "newlines\nplease") == 0);
    CHECK(strcmp(loaded.sessions[0].turns[0].thinking.data, "step 1\nstep 2") == 0);
    CHECK(strcmp(loaded.sessions[0].turns[0].reply_md.data, "## Done\n`code`") == 0);
    CHECK(loaded.sessions[0].turns[0].tool_count == 1u);
    CHECK(strcmp(loaded.sessions[0].turns[0].tools[0].output.data, "line1\nline2") == 0);
    CHECK(loaded.sessions[0].turns[0].tokens == 420u &&
          loaded.sessions[0].turns[0].context_pct == 37u);
    CHECK(strcmp(loaded.sessions[2].turns[0].reply_md.data, "forked-only") == 0);

    /* Delete middle, active, and last sessions */
    CHECK(agent_store_delete_session(&loaded, 1u));
    CHECK(loaded.count == 2u);
    CHECK(agent_store_delete_session(&loaded, 1u));
    CHECK(loaded.count == 1u && loaded.active == 0u);
    CHECK(agent_store_delete_session(&loaded, 0u));
    CHECK(loaded.count == 0u && agent_store_active(&loaded) == NULL);
    CHECK(!agent_store_delete_session(&loaded, 0u));
    agent_store_free(&loaded);

    /* Resilience to corrupt/truncated JSONL lines & persist_enabled=false */
    FILE *fp = fopen(state_path, "wb");
    CHECK(fp != NULL);
    if (fp) {
        fputs("{invalid json\n", fp);
        fputs("{\"type\":\"unknown\",\"x\":1}\n", fp);
        fputs("{\"type\":\"turn\",\"user_prompt\":\"orphan\"}\n", fp);
        fputs("{\"type\":\"session\",\"id\":4,\"title\":\"NoTurns\"}\n", fp);
        fputs("{\"type\":\"meta\",\"active\":99,\"model\":\"M\"}\n", fp);
        fputs("{\"type\":\"session\",\"id\":5,\"title\":\"Recovered\",\"turns\":[]}\n", fp);
        fputs("{\"type\":\"session\",\"id\":6,\"title\":\"BadTurns\",\"turns\":\"oops\"}\n", fp);
        fputs("{\"turns\":[{\"prompt\":\"hi\\u0000bad\"}],\"type\":\"session\",\"id\":7,\"title\":"
              "\"NullEsc\"}\n",
              fp);
        fputs("{\"turns\":[{\"prompt\":\"ok\\u4e2d\"}],\"type\":\"session\",\"id\":8,\"title\":"
              "\"LateType\"}\n",
              fp);
        fputs("{\"type\":\"session\",\"id\":9,\"title\":\"Broken\",bad:1}\n", fp);
        fclose(fp);
    }
    AgentStore corrupt;
    agent_store_init(&corrupt, state_path, true);
    CHECK(agent_store_load(&corrupt));
    CHECK(corrupt.count >= 2u && corrupt.active < corrupt.count);
    if (corrupt.count >= 1u) {
        CHECK(strcmp(corrupt.sessions[0].title, "Recovered") == 0);
    }
    bool found_late = false;
    for (uint32_t i = 0u; i < corrupt.count; i++) {
        if (strcmp(corrupt.sessions[i].title, "LateType") == 0) {
            found_late =
                (corrupt.sessions[i].turn_count == 1u &&
                 corrupt.sessions[i].turns[0].user_prompt.data != NULL &&
                 strcmp(corrupt.sessions[i].turns[0].user_prompt.data, "ok\xE4\xB8\xAD") == 0);
        }
    }
    CHECK(found_late);
    agent_store_free(&corrupt);

    AgentStore disabled;
    agent_store_init(&disabled, "", false);
    CHECK(!agent_store_save(&disabled));
    agent_store_free(&disabled);

#if defined(__linux__) || defined(__APPLE__)
    AgentBuf rm_out;
    agent_buf_init(&rm_out);
    char cmd[600];
    int ec = 0;
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    (void)agent_git_run_cmd("/tmp", cmd, &rm_out, &ec);
    agent_buf_free(&rm_out);
#endif
}

static void test_agent_git_helpers(void)
{
#if defined(__linux__) || defined(__APPLE__)
    char tmp_dir[] = "/tmp/egui_git_test_XXXXXX";
    char *dir = mkdtemp(tmp_dir);
    CHECK(dir != NULL);
    if (!dir) return;

    AgentBuf out;
    agent_buf_init(&out);
    int ec = -1;
    CHECK(agent_git_run_cmd(dir, "printf hello", &out, &ec));
    CHECK(ec == 0 && out.data && strcmp(out.data, "hello") == 0);

    CHECK(!agent_git_run_cmd(dir, "exit 7", &out, &ec));
    CHECK(ec == 7);

    AgentGitInfo info;
    AgentGitFile files[8];
    agent_git_refresh(dir, &info, files, 8u);
    CHECK(!info.is_repo);

    /* Preview truncation & binary guard */
    char txt_path[512];
    snprintf(txt_path, sizeof(txt_path), "%s/sample.txt", dir);
    FILE *fp = fopen(txt_path, "wb");
    CHECK(fp != NULL);
    if (fp) {
        fputs("line1\nline2\nline3\n", fp);
        fclose(fp);
    }
    CHECK(agent_git_read_preview(dir, "sample.txt", &out, 5u));
    CHECK(out.data && strncmp(out.data, "line1", 5u) == 0);
    CHECK(strstr(out.data, "truncated") != NULL);

    char bin_path[512];
    snprintf(bin_path, sizeof(bin_path), "%s/bin.dat", dir);
    fp = fopen(bin_path, "wb");
    if (fp) {
        static const unsigned char raw[4] = {0x01u, 0x00u, 0x02u, 0x03u};
        fwrite(raw, 1u, sizeof(raw), fp);
        fclose(fp);
    }
    CHECK(agent_git_read_preview(dir, "bin.dat", &out, 64u));
    CHECK(out.data && strstr(out.data, "Binary") != NULL);

    /* Reject absolute paths, parent traversal, and symlinks escaping repo root */
    CHECK(!agent_git_read_preview(dir, "/etc/passwd", &out, 64u));
    CHECK(!agent_git_read_preview(dir, "../etc/passwd", &out, 64u));
    CHECK(!agent_git_read_preview(dir, "sub/../../etc/passwd", &out, 64u));
    char sym_path[512];
    snprintf(sym_path, sizeof(sym_path), "%s/escape_link", dir);
    if (symlink("/etc/hosts", sym_path) == 0) {
        CHECK(!agent_git_read_preview(dir, "escape_link", &out, 64u));
        (void)unlink(sym_path);
    }

    /* Run real git integration only when git binary is available */
    if (agent_git_run_cmd(dir, "git --version", &out, &ec) && ec == 0) {
        CHECK(agent_git_run_cmd(dir,
                                "git init -q && git config user.name Test && "
                                "git config user.email test@example.com && "
                                "git add sample.txt && git commit -q -m init",
                                &out, &ec));
        fp = fopen(txt_path, "wb");
        if (fp) {
            fputs("line1\nchanged\nline3\n", fp);
            fclose(fp);
        }
        char untracked_path[512];
        snprintf(untracked_path, sizeof(untracked_path), "%s/new.txt", dir);
        fp = fopen(untracked_path, "wb");
        if (fp) {
            fputs("brand new\n", fp);
            fclose(fp);
        }

        agent_git_refresh(dir, &info, files, 8u);
        CHECK(info.is_repo && info.file_count >= 2u);

        CHECK(agent_git_file_diff(dir, "sample.txt", &out));
        CHECK(out.data && strstr(out.data, "+changed") != NULL);

        CHECK(agent_git_file_diff(dir, "new.txt", &out));
        CHECK(out.data && strstr(out.data, "+brand new") != NULL);

        CHECK(agent_git_stage_file(dir, "sample.txt"));
        CHECK(agent_git_file_diff(dir, "sample.txt", &out));
        CHECK(out.data && strstr(out.data, "+changed") != NULL);

        /* Unstage then revert working tree modification */
        (void)agent_git_run_cmd(dir, "git reset -q HEAD -- sample.txt", &out, &ec);
        CHECK(agent_git_revert_file(dir, "sample.txt"));
        CHECK(agent_git_read_preview(dir, "sample.txt", &out, 64u));
        CHECK(out.data && strcmp(out.data, "line1\nline2\nline3\n") == 0);

        /* In-repo symlink to in-repo file must succeed; symlink escaping workspace must fail. */
        char link_in[600], target_in[600], link_out[600];
        snprintf(link_in, sizeof(link_in), "%s/in_link.txt", dir);
        snprintf(target_in, sizeof(target_in), "%s/sample.txt", dir);
        snprintf(link_out, sizeof(link_out), "%s/out_link.txt", dir);
        if (symlink(target_in, link_in) == 0) {
            CHECK(agent_git_read_preview(dir, "in_link.txt", &out, 64u));
            CHECK(out.data && strcmp(out.data, "line1\nline2\nline3\n") == 0);
        }
        if (symlink("/etc/hosts", link_out) == 0) {
            CHECK(!agent_git_read_preview(dir, "out_link.txt", &out, 64u));
        }
    }

    char rm_cmd[600];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", dir);
    (void)agent_git_run_cmd("/tmp", rm_cmd, &out, &ec);
    agent_buf_free(&out);
#endif
}

int main(void)
{
    test_agent_buf();
    test_agent_store_lifecycle_and_persist();
    test_agent_git_helpers();

    /* Edge persistence checks: empty state_path & filename without directory separator */
    AgentStore edge_st;
    agent_store_init(&edge_st, "", false);
    edge_st.persist_enabled = true;
    CHECK(!agent_store_save(&edge_st));
    CHECK(!agent_store_load(&edge_st));
    snprintf(edge_st.state_path, sizeof(edge_st.state_path), "egui_agent_rel_tmp.jsonl");
    CHECK(agent_store_new_session(&edge_st, "Rel", ".", "main") != NULL);
    if (agent_store_save(&edge_st)) {
        AgentStore reloaded;
        agent_store_init(&reloaded, "egui_agent_rel_tmp.jsonl", true);
        CHECK(agent_store_load(&reloaded) && reloaded.count == 1u);
        agent_store_free(&reloaded);
        remove("egui_agent_rel_tmp.jsonl");
    }
    agent_store_free(&edge_st);

    if (g_fail == 0) {
        printf("PASSED: %d agent store/git checks, 0 failures\n", g_checks);
        return 0;
    }
    printf("FAILED: %d of %d agent store/git checks\n", g_fail, g_checks);
    return 1;
}
