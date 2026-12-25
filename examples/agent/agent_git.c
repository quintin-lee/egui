/*
 * agent_git.c - Safe POSIX subprocess helpers for Git inspector & terminal pane.
 */
#if defined(__linux__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "agent_git.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif

static void git_copy_str(char *dst, size_t cap, const char *src)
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

static const char *git_basename(const char *path)
{
    if (!path || !path[0]) return "workspace";
    const char *b = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' && p[1] != '\0') b = p + 1;
    }
    return b[0] ? b : "workspace";
}

#if defined(__linux__) || defined(__APPLE__)
static bool run_argv_capture(const char *cwd, char *const argv[], AgentBuf *out, int *out_exit_code,
                             uint32_t max_bytes)
{
    if (out) agent_buf_clear(out);
    if (out_exit_code) *out_exit_code = -1;

    int pfd[2] = {-1, -1};
    if (pipe(pfd) != 0) return false;
    (void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return false;
    }
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            if (devnull != STDIN_FILENO) close(devnull);
        } else {
            close(STDIN_FILENO);
        }
        if (dup2(pfd[1], STDOUT_FILENO) < 0 || dup2(pfd[1], STDERR_FILENO) < 0) {
            _exit(126);
        }
        if (pfd[0] != STDOUT_FILENO && pfd[0] != STDERR_FILENO) close(pfd[0]);
        if (pfd[1] != STDOUT_FILENO && pfd[1] != STDERR_FILENO) close(pfd[1]);
        if (cwd && cwd[0]) {
            if (chdir(cwd) != 0) _exit(125);
        }
        execvp(argv[0], argv);
        _exit(127);
    }

    close(pfd[1]);
    char buf[1024];
    uint32_t total = 0u;
    for (;;) {
        ssize_t rn = read(pfd[0], buf, sizeof(buf));
        if (rn > 0) {
            if (out && total < max_bytes) {
                uint32_t take = (uint32_t)rn;
                if (total + take > max_bytes) take = max_bytes - total;
                (void)agent_buf_append(out, buf, take);
                total += take;
            }
        } else if (rn == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(pfd[0]);

    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    int ec = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    if (out_exit_code) *out_exit_code = ec;
    return ec == 0;
}

static void parse_numstat(const char *txt, AgentGitFile *files, uint32_t count)
{
    if (!txt || !files || count == 0u) return;
    const char *p = txt;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0u) {
            const char *t1 = (const char *)memchr(p, '\t', len);
            const char *t2 =
                t1 ? (const char *)memchr(t1 + 1, '\t', len - (size_t)(t1 - p) - 1u) : NULL;
            if (t1 && t2) {
                int32_t add = isdigit((unsigned char)p[0]) ? (int32_t)atoi(p) : 0;
                int32_t rem = isdigit((unsigned char)t1[1]) ? (int32_t)atoi(t1 + 1) : 0;
                const char *fp = t2 + 1;
                size_t flen = len - (size_t)(fp - p);
                for (uint32_t i = 0u; i < count; i++) {
                    if (strlen(files[i].path) == flen && strncmp(files[i].path, fp, flen) == 0) {
                        files[i].added += add;
                        files[i].removed += rem;
                        break;
                    }
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
}

void agent_git_refresh(const char *cwd, AgentGitInfo *info, AgentGitFile *files, uint32_t max_files)
{
    if (!info) return;
    memset(info, 0, sizeof(*info));
    char resolved[256];
    if (cwd && cwd[0]) {
        git_copy_str(resolved, sizeof(resolved), cwd);
    } else if (getcwd(resolved, sizeof(resolved)) == NULL) {
        git_copy_str(resolved, sizeof(resolved), ".");
    }
    git_copy_str(info->cwd, sizeof(info->cwd), resolved);
    if (strcmp(resolved, ".") == 0) {
        char real_cwd[256];
        if (getcwd(real_cwd, sizeof(real_cwd)) != NULL) {
            git_copy_str(info->repo_name, sizeof(info->repo_name), git_basename(real_cwd));
        } else {
            git_copy_str(info->repo_name, sizeof(info->repo_name), "egui");
        }
    } else {
        git_copy_str(info->repo_name, sizeof(info->repo_name), git_basename(resolved));
    }
    git_copy_str(info->branch, sizeof(info->branch), "no-git");

    AgentBuf out;
    agent_buf_init(&out);
    int ec = -1;
    char *const argv_br[] = {"git", "rev-parse", "--abbrev-ref", "HEAD", NULL};
    if (run_argv_capture(resolved, argv_br, &out, &ec, 256u) && out.len > 0u) {
        info->is_repo = true;
        while (out.len > 0u && (out.data[out.len - 1u] == '\n' || out.data[out.len - 1u] == '\r')) {
            out.data[--out.len] = '\0';
        }
        if (out.len > 0u) git_copy_str(info->branch, sizeof(info->branch), out.data);
    } else {
        agent_buf_free(&out);
        return;
    }

    char *const argv_st[] = {"git", "-c", "core.quotepath=false", "status", "--porcelain", NULL};
    if (run_argv_capture(resolved, argv_st, &out, &ec, 65536u) && out.len > 0u && files &&
        max_files > 0u) {
        const char *p = out.data;
        while (*p && info->file_count < max_files) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (len > 3u) {
                AgentGitFile *gf = &files[info->file_count];
                memset(gf, 0, sizeof(*gf));
                char c0 = p[0], c1 = p[1];
                if (c0 == '?' && c1 == '?') {
                    git_copy_str(gf->status, sizeof(gf->status), "?");
                } else if (c0 != ' ' && c1 != ' ') {
                    gf->status[0] = c0;
                    gf->status[1] = c1;
                } else {
                    gf->status[0] = (c1 != ' ') ? c1 : c0;
                }
                const char *fp = p + 3;
                size_t flen = len - 3u;
                const char *arrow = strstr(fp, " -> ");
                if (arrow && (size_t)(arrow - fp) < flen) {
                    size_t off = (size_t)(arrow - fp) + 4u;
                    fp += off;
                    flen -= off;
                }
                if (flen >= sizeof(gf->path)) flen = sizeof(gf->path) - 1u;
                memcpy(gf->path, fp, flen);
                gf->path[flen] = '\0';
                info->file_count++;
            }
            if (!nl) break;
            p = nl + 1;
        }
    }

    if (files && info->file_count > 0u) {
        char *const argv_ns1[] = {"git", "-c", "core.quotepath=false", "diff", "--numstat", NULL};
        if (run_argv_capture(resolved, argv_ns1, &out, &ec, 65536u) && out.len > 0u) {
            parse_numstat(out.data, files, info->file_count);
        }
        char *const argv_ns2[] = {"git",       "-c", "core.quotepath=false", "diff", "--cached",
                                  "--numstat", NULL};
        if (run_argv_capture(resolved, argv_ns2, &out, &ec, 65536u) && out.len > 0u) {
            parse_numstat(out.data, files, info->file_count);
        }
        for (uint32_t i = 0u; i < info->file_count; i++) {
            info->total_added += files[i].added;
            info->total_removed += files[i].removed;
        }
    }

    agent_buf_free(&out);
}

bool agent_git_file_diff(const char *cwd, const char *rel_path, AgentBuf *out)
{
    if (!rel_path || !rel_path[0] || !out) return false;
    int ec = -1;
    char *const argv_u[] = {"git", "diff", "--", (char *)rel_path, NULL};
    (void)run_argv_capture(cwd, argv_u, out, &ec, 131072u);
    if (out->len > 0u) return true;

    char *const argv_s[] = {"git", "diff", "--cached", "--", (char *)rel_path, NULL};
    (void)run_argv_capture(cwd, argv_s, out, &ec, 131072u);
    if (out->len > 0u) return true;

    /* Untracked or clean file: format a synthetic diff from file contents if small text. */
    AgentBuf content;
    agent_buf_init(&content);
    if (agent_git_read_preview(cwd, rel_path, &content, 16384u) && content.len > 0u) {
        (void)agent_buf_append(out, "--- /dev/null\n+++ b/", 20u);
        (void)agent_buf_append(out, rel_path, (uint32_t)strlen(rel_path));
        (void)agent_buf_append(out, "\n@@ -0,0 +1 @@\n", 15u);
        const char *p = content.data;
        while (*p) {
            const char *nl = strchr(p, '\n');
            uint32_t l = nl ? (uint32_t)(nl - p) : (uint32_t)strlen(p);
            (void)agent_buf_append(out, "+", 1u);
            if (l > 0u) (void)agent_buf_append(out, p, l);
            (void)agent_buf_append(out, "\n", 1u);
            if (!nl) break;
            p = nl + 1;
        }
        agent_buf_free(&content);
        return true;
    }
    agent_buf_free(&content);
    return agent_buf_set(out, "(No changes in working tree)", 28u);
}

bool agent_git_stage_file(const char *cwd, const char *rel_path)
{
    if (!rel_path || !rel_path[0]) return false;
    AgentBuf out;
    agent_buf_init(&out);
    int ec = -1;
    char *const argv[] = {"git", "add", "--", (char *)rel_path, NULL};
    bool ok = run_argv_capture(cwd, argv, &out, &ec, 4096u);
    agent_buf_free(&out);
    return ok;
}

bool agent_git_revert_file(const char *cwd, const char *rel_path)
{
    if (!rel_path || !rel_path[0]) return false;
    AgentBuf out;
    agent_buf_init(&out);
    int ec = -1;
    char *const argv[] = {"git", "checkout", "--", (char *)rel_path, NULL};
    bool ok = run_argv_capture(cwd, argv, &out, &ec, 4096u);
    agent_buf_free(&out);
    return ok;
}

static bool has_parent_traversal(const char *rel)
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

static bool path_is_within(const char *root, const char *candidate)
{
    size_t rlen = strlen(root);
    if (rlen == 0u) return false;
    if (strncmp(candidate, root, rlen) != 0) return false;
    if (rlen == 1u && root[0] == '/') return true;
    return candidate[rlen] == '/' || candidate[rlen] == '\0';
}

bool agent_git_read_preview(const char *cwd, const char *rel_path, AgentBuf *out,
                            uint32_t max_bytes)
{
    if (!rel_path || !rel_path[0] || !out) return false;
    agent_buf_clear(out);
    if (rel_path[0] == '/' || rel_path[0] == '\\' || has_parent_traversal(rel_path)) {
        return false;
    }
    const char *base = (cwd && cwd[0]) ? cwd : ".";
    char base_real[PATH_MAX];
    if (!realpath(base, base_real)) return false;

    char full[PATH_MAX];
    int fn = snprintf(full, sizeof(full), "%s/%s", base_real, rel_path);
    if (fn < 0 || (size_t)fn >= sizeof(full)) return false;

    char file_real[PATH_MAX];
    if (!realpath(full, file_real)) return false;
    if (!path_is_within(base_real, file_real)) return false;

    size_t blen = strlen(base_real);
    const char *rel_canon = file_real + blen;
    if (blen == 1u && base_real[0] == '/')
        rel_canon = file_real + 1;
    else if (*rel_canon == '/')
        rel_canon++;
    if (!rel_canon[0]) return false;

    int dir_fd = open(base_real, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd < 0) return false;
    char comp[PATH_MAX];
    const char *seg = rel_canon;
    int fd = -1;
    for (;;) {
        const char *slash = strchr(seg, '/');
        if (!slash) {
            fd = openat(dir_fd, seg, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
            close(dir_fd);
            dir_fd = -1;
            break;
        }
        size_t clen = (size_t)(slash - seg);
        if (clen == 0u) {
            seg = slash + 1;
            continue;
        }
        if (clen >= sizeof(comp)) {
            close(dir_fd);
            return false;
        }
        memcpy(comp, seg, clen);
        comp[clen] = '\0';
        int next_fd = openat(dir_fd, comp, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(dir_fd);
        if (next_fd < 0) return false;
        dir_fd = next_fd;
        seg = slash + 1;
    }
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return false;
    }
    FILE *fp = fdopen(fd, "rb");
    if (!fp) {
        close(fd);
        return false;
    }
    char buf[2048];
    uint32_t total = 0u;
    bool truncated = false;
    while (total < max_bytes) {
        size_t want = sizeof(buf);
        if (total + want > max_bytes) want = (size_t)(max_bytes - total);
        size_t n = fread(buf, 1u, want, fp);
        if (n == 0u) break;
        if (memchr(buf, '\0', n) != NULL) {
            (void)agent_buf_set(out, "[Binary file omitted from text preview]", 39u);
            (void)fclose(fp);
            return true;
        }
        (void)agent_buf_append(out, buf, (uint32_t)n);
        total += (uint32_t)n;
        if (n < want) break;
    }
    if (total >= max_bytes && fgetc(fp) != EOF) truncated = true;
    (void)fclose(fp);
    if (truncated) (void)agent_buf_append(out, "\n... (preview truncated)", 24u);
    return true;
}

bool agent_git_run_cmd(const char *cwd, const char *cmd, AgentBuf *out, int *out_exit_code)
{
    if (!cmd || !cmd[0] || !out) return false;
    char *const argv[] = {"sh", "-c", (char *)cmd, NULL};
    return run_argv_capture(cwd, argv, out, out_exit_code, 65536u);
}

#else

void agent_git_refresh(const char *cwd, AgentGitInfo *info, AgentGitFile *files, uint32_t max_files)
{
    (void)files;
    (void)max_files;
    if (!info) return;
    memset(info, 0, sizeof(*info));
    git_copy_str(info->cwd, sizeof(info->cwd), cwd ? cwd : ".");
    git_copy_str(info->repo_name, sizeof(info->repo_name), git_basename(info->cwd));
    git_copy_str(info->branch, sizeof(info->branch), "local");
}

bool agent_git_file_diff(const char *cwd, const char *rel_path, AgentBuf *out)
{
    (void)cwd;
    (void)rel_path;
    return out ? agent_buf_set(out, "(Git diff unavailable on this platform)", 38u) : false;
}

bool agent_git_stage_file(const char *cwd, const char *rel_path)
{
    (void)cwd;
    (void)rel_path;
    return false;
}

bool agent_git_revert_file(const char *cwd, const char *rel_path)
{
    (void)cwd;
    (void)rel_path;
    return false;
}

bool agent_git_read_preview(const char *cwd, const char *rel_path, AgentBuf *out,
                            uint32_t max_bytes)
{
    (void)cwd;
    (void)rel_path;
    (void)max_bytes;
    return out ? agent_buf_set(out, "(Preview unavailable)", 21u) : false;
}

bool agent_git_run_cmd(const char *cwd, const char *cmd, AgentBuf *out, int *out_exit_code)
{
    (void)cwd;
    (void)cmd;
    if (out_exit_code) *out_exit_code = -1;
    return out ? agent_buf_set(out, "(Shell execution unavailable)", 29u) : false;
}

#endif
