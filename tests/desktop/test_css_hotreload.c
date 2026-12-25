/*
 * test_css_hotreload.c - Desktop dev runtime CSS parser & file-mtime hot-reload tests.
 */
#include "egui_css_hotreload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <sys/utime.h>
#define test_stat_t struct _stat
#define test_stat_fn _stat
#define test_utimbuf_t struct _utimbuf
#define test_utime_fn _utime
#else
#include <utime.h>
#define test_stat_t struct stat
#define test_stat_fn stat
#define test_utimbuf_t struct utimbuf
#define test_utime_fn utime
#endif

static int g_fail = 0;
static int g_checks = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static void noop_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}

static GuiHal dummy_hal(void)
{
    GuiHal h;
    memset(&h, 0, sizeof(h));
    h.screen_w = 640;
    h.screen_h = 480;
    h.flush_cb = noop_flush;
    return h;
}

static char *read_whole_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static void write_file_str(const char *path, const char *txt)
{
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        fwrite(txt, 1u, strlen(txt), f);
        fclose(f);
    }
}

static void test_parse_real_stylesheets(void)
{
    const char *paths[2] = {
        EGUI_TEST_SRC_DIR "/examples/pc_workbench/pc_light.css",
        EGUI_TEST_SRC_DIR "/examples/agent/agent_light.css",
    };
    for (int i = 0; i < 2; i++) {
        char *css = read_whole_file(paths[i]);
        CHECK(css != NULL);
        if (!css) continue;
        EguiCssHotReload *hr = egui_css_hotreload_create(NULL, NULL, 0u);
        char err[256] = {0};
        bool ok = egui_css_hotreload_load_string(hr, css, err, sizeof(err));
        if (!ok) fprintf(stderr, "CSS error on %s: %s\n", paths[i], err);
        CHECK(ok);
        const GuiStylesheet *sh = egui_css_hotreload_sheet(hr);
        CHECK(sh != NULL && sh->rule_count > 10u && sh->props != NULL);
        CHECK(egui_css_hotreload_class_mask(hr, "screen") != 0u);
        egui_css_hotreload_destroy(hr);
        free(css);
    }
}

static void test_hotreload_poll_and_rollback(void)
{
    char tmp_css[512];
#ifdef _WIN32
    const char *tmp_dir = getenv("TEMP");
    if (!tmp_dir || !tmp_dir[0]) tmp_dir = getenv("TMP");
    if (!tmp_dir || !tmp_dir[0]) tmp_dir = ".";
#else
    const char *tmp_dir = getenv("TMPDIR");
    if (!tmp_dir || !tmp_dir[0]) tmp_dir = "/tmp";
#endif
    (void)snprintf(tmp_css, sizeof(tmp_css), "%s/egui_test_hotreload.css", tmp_dir);
    const char *v1 = ":root { --bg: #112233; --pad-x: 12px; }\n"
                     "box.card { width: 200px; height: 80px; background-color: var(--bg);\n"
                     "           padding: 6px var(--pad-x); transition: background-color 150ms "
                     "ease-out; }\n"
                     "box.card:hover { background-color: rgba(255, 128, 0, 0.5); }\n";
    write_file_str(tmp_css, v1);

    const char *seeds[] = {"screen", "card"};
    EguiCssHotReload *hr = egui_css_hotreload_create(tmp_css, seeds, 2u);
    CHECK(hr != NULL);

    GuiCtx ctx;
    egui_init(&ctx, dummy_hal(), NULL);
    GuiIdx node = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, (GuiClassMask)(1u << 1));
    CHECK(node != EGUI_NULL_IDX);

    /* Initial poll loads stylesheet and sets theme on ctx */
    CHECK(egui_css_hotreload_poll(hr, &ctx));
    CHECK(egui_css_hotreload_class_mask(hr, "card") == (1u << 1));

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[node], &st);
    CHECK(st.bg_color == 0xFF112233u);
    CHECK(st.pad == 6u && st.pad_x == 12u);
    CHECK((st.transition_mask & EGUI_TRANS_BG) != 0u && st.transition_cs == 15u);

    /* Unchanged poll returns false */
    CHECK(!egui_css_hotreload_poll(hr, &ctx));

    /* Update file size + bump mtime -> reloads cleanly */
    const char *v2 = ":root { --bg: #445566; }\n"
                     "box.card { width: 220px; height: 90px; background-color: var(--bg); padding: "
                     "10px 20px; }\n";
    write_file_str(tmp_css, v2);
    test_stat_t stbuf;
    if (test_stat_fn(tmp_css, &stbuf) == 0) {
        test_utimbuf_t tb;
        tb.actime = stbuf.st_atime + 2;
        tb.modtime = stbuf.st_mtime + 2;
        (void)test_utime_fn(tmp_css, &tb);
    }

    CHECK(egui_css_hotreload_poll(hr, &ctx));
    CHECK(ctx.has_dirty);
    egui_resolve_style(&ctx, &ctx.nodes[node], &st);
    CHECK(st.bg_color == 0xFF445566u);
    CHECK(st.pad == 10u && st.pad_x == 20u);

    /* Malformed edit -> returns false, sets error, keeps previous v2 theme active */
    const char *bad = "box.card { background-color: not-a-color; }\n";
    write_file_str(tmp_css, bad);
    if (test_stat_fn(tmp_css, &stbuf) == 0) {
        test_utimbuf_t tb;
        tb.actime = stbuf.st_atime + 4;
        tb.modtime = stbuf.st_mtime + 4;
        (void)test_utime_fn(tmp_css, &tb);
    }
    CHECK(!egui_css_hotreload_poll(hr, &ctx));
    CHECK(egui_css_hotreload_last_error(hr)[0] != '\0');
    CHECK(egui_css_hotreload_sheet(hr) != NULL);
    egui_resolve_style(&ctx, &ctx.nodes[node], &st);
    CHECK(st.bg_color == 0xFF445566u);

    remove(tmp_css);
    egui_css_hotreload_destroy(hr);
}

static void test_var_expansion_bomb(void)
{
    /* Exponential var() expansion must fail cleanly without OOM or hanging. */
    const char *bomb = ":root {\n"
                       "  --v0: #112233;\n"
                       "  --v1: var(--v0) var(--v0);\n"
                       "  --v2: var(--v1) var(--v1);\n"
                       "  --v3: var(--v2) var(--v2);\n"
                       "  --v4: var(--v3) var(--v3);\n"
                       "  --v5: var(--v4) var(--v4);\n"
                       "  --v6: var(--v5) var(--v5);\n"
                       "  --v7: var(--v6) var(--v6);\n"
                       "  --v8: var(--v7) var(--v7);\n"
                       "  --v9: var(--v8) var(--v8);\n"
                       "  --v10: var(--v9) var(--v9);\n"
                       "  --v11: var(--v10) var(--v10);\n"
                       "  --v12: var(--v11) var(--v11);\n"
                       "}\n"
                       "box.x { padding: var(--v12); }\n";
    EguiCssHotReload *hr = egui_css_hotreload_create(NULL, NULL, 0u);
    CHECK(hr != NULL);
    char err[256] = {0};
    CHECK(!egui_css_hotreload_load_string(hr, bomb, err, sizeof(err)));
    CHECK(err[0] != '\0');
    egui_css_hotreload_destroy(hr);
}

static void test_duplicate_selector_specificity(void)
{
    const char *css = "box.btn.btn { color: #ff0000; }\n"
                      "box.btn.primary { color: #00ff00; }\n";
    EguiCssHotReload *hr = egui_css_hotreload_create(NULL, NULL, 0u);
    CHECK(hr != NULL);
    char err[256] = {0};
    CHECK(egui_css_hotreload_load_string(hr, css, err, sizeof(err)));
    const GuiStylesheet *sh = egui_css_hotreload_sheet(hr);
    CHECK(sh != NULL && sh->rule_count == 2u);
    GuiClassMask m_btn = egui_css_hotreload_class_mask(hr, "btn");
    GuiClassMask m_pri = egui_css_hotreload_class_mask(hr, "primary");

    GuiCtx ctx;
    egui_init(&ctx, dummy_hal(), sh);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, m_btn);
    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[root], &st);
    CHECK(st.text_color == 0xFFFF0000u);

    egui_add_class(&ctx, root, m_pri);
    egui_resolve_style(&ctx, &ctx.nodes[root], &st);
    CHECK(st.text_color == 0xFF00FF00u);
    egui_css_hotreload_destroy(hr);
}

static void test_descendant_rejected_and_late_root_vars(void)
{
    EguiCssHotReload *hr = egui_css_hotreload_create(NULL, NULL, 0u);
    CHECK(hr != NULL);
    char err[256] = {0};
    CHECK(!egui_css_hotreload_load_string(hr, ".card .title { color: #ffffff; }\n", err,
                                          sizeof(err)));
    CHECK(err[0] != '\0');

    err[0] = '\0';
    const char *late_root = "box.x { background-color: var(--late); }\n"
                            ":root { --late: #123456; }\n";
    CHECK(egui_css_hotreload_load_string(hr, late_root, err, sizeof(err)));
    const GuiStylesheet *sh = egui_css_hotreload_sheet(hr);
    GuiClassMask mx = egui_css_hotreload_class_mask(hr, "x");
    GuiCtx ctx;
    egui_init(&ctx, dummy_hal(), sh);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, mx);
    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[root], &st);
    CHECK(st.bg_color == 0xFF123456u);
    egui_css_hotreload_destroy(hr);
}

int main(void)
{
    test_parse_real_stylesheets();
    test_hotreload_poll_and_rollback();
    test_var_expansion_bomb();
    test_duplicate_selector_specificity();
    test_descendant_rejected_and_late_root_vars();
    if (g_fail) {
        printf("test_css_hotreload: FAILED %d/%d checks\n", g_fail, g_checks);
        return 1;
    }
    printf("test_css_hotreload: ALL %d CHECKS PASSED\n", g_checks);
    return 0;
}
