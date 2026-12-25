#include "test_desktop_common.h"
#include "font_ui.h"
#include "pc_style_light.h"
#include "pc_style_dark.h"

static void test_richtext_code_selection_desktop(void)
{
    static const GuiRichSpan k_spans[4] = {{"Run ", 0u, 0u, 0u},
                                           {"echo ok", 0u, EGUI_RICH_CODE, 0u},
                                           {" now", 0u, EGUI_RICH_STRIKE, 0u},
                                           {"Docs", 0u, EGUI_RICH_LINK | EGUI_RICH_NEWLINE, 33u}};
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 280, 96);
    CHECK(egui_richtext_set_spans(&ctx, rt, k_spans, 4u));
    egui_richtext_set_flags(&ctx, rt, EGUI_RICHTEXT_SELECTABLE);
    g_desk_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_desk_rt_link);
    egui_layout(&ctx);

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[rt], &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t sx = (int16_t)(ctx.nodes[rt].x + inset);
    int16_t sy = (int16_t)(ctx.nodes[rt].y + inset);

    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 33) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);

    /* Cursor transitions: EGUI_CURSOR_TEXT on plain/code, EGUI_CURSOR_POINTER on link */
    egui_input_pointer_move(&ctx, (int16_t)(sx + 4), (int16_t)(sy + 4));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, lx, ly);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    /* Render unselected code pill and capture card bg vs pill area */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor card_bg = px_at(ctx.nodes[rt].x + 2, ctx.nodes[rt].y + 2);
    GuiIdx tmp_run = egui_add_node(&ctx, root, TAG_RICHTEXT, 0);
    static const GuiRichSpan run_sp[1] = {{"Run ", 0u, 0u, 0u}};
    CHECK(egui_richtext_set_spans(&ctx, tmp_run, run_sp, 1u));
    int16_t run_w = 0, run_h = 0;
    egui_measure(&ctx, tmp_run, &run_w, &run_h);
    egui_remove_node(&ctx, tmp_run);
    /* Left pill cap at sx + run_w + 1 must have code pill tint */
    CHECK(px_at(sx + run_w + 1, sy + 2) != card_bg);

    /* Mouse drag selects first line, Ctrl+A selects all, Escape clears */
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + 200), (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + 200), (int16_t)(sy + 4), false);
    uint32_t sa = 0u, sb = 0u;
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(sa == 0u && sb == 15u);
    char out[64];
    CHECK(egui_richtext_copy_selection(&ctx, rt, out, (uint16_t)sizeof(out)) == 15u);
    CHECK(strcmp(out, "Run echo ok now") == 0);

    egui_input_key_mod(&ctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(egui_richtext_copy_selection(&ctx, rt, out, (uint16_t)sizeof(out)) == 20u);
    CHECK(strcmp(out, "Run echo ok now\nDocs") == 0);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(px_at(sx + 2, sy + 2) != card_bg);

    egui_input_key_mod(&ctx, EGUI_KEY_ESCAPE, EGUI_MOD_NONE, true);
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    CHECK(fb != NULL);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx frt_i = egui_add_node(&fctx, froot, TAG_RICHTEXT, 0);
    GuiIdx frt_w = egui_add_node(&fctx, froot, TAG_RICHTEXT, 0);
    static const GuiRichSpan code_i[1] = {{"iii", 0u, EGUI_RICH_CODE, 0u}};
    static const GuiRichSpan code_w[1] = {{"WWW", 0u, EGUI_RICH_CODE, 0u}};
    CHECK(egui_richtext_set_spans(&fctx, frt_i, code_i, 1u));
    CHECK(egui_richtext_set_spans(&fctx, frt_w, code_w, 1u));
    if (egui_ft_has_mono(ft)) {
        int16_t w1 = 0, h1 = 0, w2 = 0, h2 = 0;
        egui_measure(&fctx, frt_i, &w1, &h1);
        egui_measure(&fctx, frt_w, &w2, &h2);
        CHECK(w1 > 6 && w1 == w2);
    }
    GuiIdx frt = egui_add_node(&fctx, froot, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&fctx, frt, 280, 72);
    CHECK(egui_richtext_set_spans(&fctx, frt, k_spans, 4u));
    egui_richtext_set_flags(&fctx, frt, EGUI_RICHTEXT_SELECTABLE);
    egui_richtext_set_selection(&fctx, frt, 4u, 11u);
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fctx.nodes[frt].x + 2, fctx.nodes[frt].y + 2);
    bool f_painted = false;
    for (int y = fctx.nodes[frt].y + 4; y < fctx.nodes[frt].y + 24 && !f_painted; y++) {
        for (int x = fctx.nodes[frt].x + 4; x < fctx.nodes[frt].x + 180; x++) {
            if (px_at(x, y) != fbg) {
                f_painted = true;
                break;
            }
        }
    }
    CHECK(f_painted);
    egui_ft_destroy(ft);
#endif
}

static int g_desk_dv_copy_cnt = 0;
static char g_desk_dv_copy[64];

static void on_desk_dv_copy(GuiIdx node, uint32_t block_idx, const char *code, uint32_t len,
                            void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    g_desk_dv_copy_cnt++;
    uint32_t n = (len < (uint32_t)(sizeof(g_desk_dv_copy) - 1u))
                     ? len
                     : (uint32_t)(sizeof(g_desk_dv_copy) - 1u);
    if (code && n > 0u) memcpy(g_desk_dv_copy, code, n);
    g_desk_dv_copy[n] = '\0';
}

static int g_desk_dv_link_cnt = 0;
static char g_desk_dv_link_url[128];
static char g_desk_dv_link_lbl[64];

static void on_desk_dv_link(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                            const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)block_idx;
    (void)user;
    g_desk_dv_link_cnt++;
    uint32_t un = (url_len < (uint32_t)(sizeof(g_desk_dv_link_url) - 1u))
                      ? url_len
                      : (uint32_t)(sizeof(g_desk_dv_link_url) - 1u);
    uint32_t ln = (label_len < (uint32_t)(sizeof(g_desk_dv_link_lbl) - 1u))
                      ? label_len
                      : (uint32_t)(sizeof(g_desk_dv_link_lbl) - 1u);
    if (url && un > 0u) memcpy(g_desk_dv_link_url, url, un);
    g_desk_dv_link_url[un] = '\0';
    if (label && ln > 0u) memcpy(g_desk_dv_link_lbl, label, ln);
    g_desk_dv_link_lbl[ln] = '\0';
}

static void test_docview_desktop(void)
{
    static const GuiDocBlock k_blocks[5] = {
        {EGUI_DOC_HEADING, 0u, 1u, (const char *)0, 0u, 0u, "AI Worker Stream", 16u, 1u, NULL,
         NULL},
        {EGUI_DOC_PARAGRAPH, 0u, EGUI_DOC_ROLE_USER, "User", 4u, 0u, "Inspect build logs", 18u, 2u,
         NULL, NULL},
        {EGUI_DOC_TOOL_CALL, 0u, EGUI_DOC_COLLAPSED | EGUI_DOC_STATUS_RUNNING, "run_checks", 10u,
         0u, "5/5 checks passing", 18u, 3u, NULL, NULL},
        {EGUI_DOC_CODE, 0u, 0u, "bash", 4u, 0u, "ctest --test-dir build-sim", 26u, 4u, NULL, NULL},
        {EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
         "Line 1\nLine 2\nLine 3\nLine 4\nLine 5\nLine 6\nLine 7\nLine 8\nLine 9\nLine 10\n"
         "Line 11\nLine 12\nLine 13\nLine 14\nLine 15\nLine 16\nLine 17\nLine 18",
         132u, 5u, NULL, NULL}};

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 420, 220);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 5u));
    g_desk_dv_copy_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_desk_dv_copy);
    egui_layout(&ctx);

    GuiRect body = {0, 0, 0, 0};
    int32_t max_s = 0, total_h = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_h));
    CHECK(max_s > 0 && egui_docview_is_at_bottom(&ctx, dv));

    /* Wheel scroll up pauses auto-follow, wheel down back resumes */
    egui_input_wheel(&ctx, (int16_t)(body.x1 + 30), (int16_t)(body.y1 + 30), 0, (int16_t)(-max_s));
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    CHECK(!egui_docview_is_at_bottom(&ctx, dv));

    /* Scrollbar rects visible & draggable */
    GuiRect tr = {0, 0, 0, 0}, th = {0, 0, 0, 0};
    int32_t sb_ms = 0;
    CHECK(egui_scrollbar_rects(&ctx, dv, &tr, &th, &sb_ms) && sb_ms == max_s);

    /* Hover cursor: TEXT on heading, POINTER on tool header and copy btn, DEFAULT on scrollbar */
    GuiRect r0 = {0, 0, 0, 0}, r1 = {0, 0, 0, 0}, r2 = {0, 0, 0, 0}, rcopy = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r0));
    CHECK(egui_docview_block_rect(&ctx, dv, 1u, &r1));
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &r2));
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 3u, &rcopy));
    /* User prompt bubble is shrink-wrapped & right-aligned compared to heading block */
    CHECK(r1.x1 > r0.x1 && r1.x2 >= r0.x2 - 1);

    egui_input_pointer_move(&ctx, (int16_t)(r0.x1 + 8), (int16_t)(r0.y1 + 6));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(r2.x1 + 12), (int16_t)(r2.y1 + 6));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_pointer_move(&ctx, (int16_t)((rcopy.x1 + rcopy.x2) / 2),
                            (int16_t)((rcopy.y1 + rcopy.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_pointer_move(&ctx, tr.x1, (int16_t)((tr.y1 + tr.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_DEFAULT);

    /* Click copy button fires callback */
    egui_input_touch(&ctx, (int16_t)((rcopy.x1 + rcopy.x2) / 2),
                     (int16_t)((rcopy.y1 + rcopy.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((rcopy.x1 + rcopy.x2) / 2),
                     (int16_t)((rcopy.y1 + rcopy.y2) / 2), false);
    CHECK(g_desk_dv_copy_cnt == 1 && strcmp(g_desk_dv_copy, "ctest --test-dir build-sim") == 0);

    /* Mouse drag selects inside heading + Ctrl+A selects all + Escape clears */
    egui_input_touch(&ctx, r0.x1, (int16_t)(r0.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(r0.x1 + 200), (int16_t)(r0.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(r0.x1 + 200), (int16_t)(r0.y1 + 6), false);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    char out[256];
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 0u);

    egui_input_key_mod(&ctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 30u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_input_key_mod(&ctx, EGUI_KEY_ESCAPE, EGUI_MOD_NONE, true);
    CHECK(!egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

    /* Drag-select inside right-aligned user bubble copies user text */
    int16_t uy = (int16_t)(r1.y2 - 10);
    egui_input_touch(&ctx, (int16_t)(r1.x1 + 6), uy, true);
    egui_input_touch(&ctx, (int16_t)(r1.x2 - 4), uy, true);
    egui_input_touch(&ctx, (int16_t)(r1.x2 - 4), uy, false);
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo) && sb == 1u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 0u);
    CHECK(strstr(out, "Inspect") != NULL);
    egui_input_key_mod(&ctx, EGUI_KEY_ESCAPE, EGUI_MOD_NONE, true);

    /* Scrollbar drag down to bottom */
    egui_input_touch(&ctx, th.x1, (int16_t)(th.y1 + 2), true);
    egui_input_touch(&ctx, th.x1, tr.y2, true);
    egui_input_touch(&ctx, th.x1, tr.y2, false);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));

#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx fdv = egui_add_node(&fctx, froot, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&fctx, fdv, 400, 200);
    CHECK(egui_docview_set_blocks(&fctx, fdv, k_blocks, 4u));
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fctx.nodes[fdv].x + 2, fctx.nodes[fdv].y + 2);
    bool dv_painted = false;
    for (int y = fctx.nodes[fdv].y + 8; y < fctx.nodes[fdv].y + 180 && !dv_painted; y += 2) {
        for (int x = fctx.nodes[fdv].x + 12; x < fctx.nodes[fdv].x + 360; x += 4) {
            if (px_at(x, y) != fbg) {
                dv_painted = true;
                break;
            }
        }
    }
    CHECK(dv_painted);
    egui_ft_destroy(ft);
#endif
}

static void test_docview_inline_md_desktop(void)
{
    static const GuiDocBlock k_md[2] = {{EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
                                         "Plain *italic* `fn()` ~~old~~ "
                                         "[Docs](https://example.com/ref)",
                                         0u, 1u, NULL, NULL},
                                        {EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
                                         "Second line **bold** item", 0u, 2u, NULL, NULL}};
    static const GuiDocBlock k_ital[1] = {
        {EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, "*italic*", 8u, 1u, NULL, NULL}};
    static const GuiDocBlock k_plain[1] = {
        {EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, "italic", 6u, 1u, NULL, NULL}};

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 520, 180);

    /* Confirm italic shear changes rendered pixels compared to upright text */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_plain, 1u));
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect rp = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &rp));
    uint32_t hash_plain = 2166136261u;
    for (int y = rp.y1; y <= rp.y2; y++) {
        for (int x = rp.x1; x <= rp.x1 + 120; x++) {
            hash_plain ^= (uint32_t)px_at(x, y);
            hash_plain *= 16777619u;
        }
    }

    CHECK(egui_docview_set_blocks(&ctx, dv, k_ital, 1u));
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    uint32_t hash_ital = 2166136261u;
    for (int y = rp.y1; y <= rp.y2; y++) {
        for (int x = rp.x1; x <= rp.x1 + 120; x++) {
            hash_ital ^= (uint32_t)px_at(x, y);
            hash_ital *= 16777619u;
        }
    }
    CHECK(hash_ital != hash_plain);

    /* Hover cursor -> POINTER over link, TEXT over plain prefix; click & drag semantics */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_md, 2u));
    g_desk_dv_link_cnt = 0;
    egui_docview_set_on_link_click(&ctx, dv, on_desk_dv_link);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect r0 = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r0));
    egui_input_pointer_move(&ctx, (int16_t)(r0.x1 + 4), (int16_t)(r0.y1 + 5));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);

    bool found_link = false;
    int16_t lx = 0, ly = (int16_t)(r0.y1 + 6);
    for (int16_t x = r0.x1; x <= r0.x2; x = (int16_t)(x + 4)) {
        egui_input_pointer_move(&ctx, x, ly);
        if (egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER) {
            found_link = true;
            lx = x;
            break;
        }
    }
    CHECK(found_link);

    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_desk_dv_link_cnt == 1);
    CHECK(strcmp(g_desk_dv_link_url, "https://example.com/ref") == 0);
    CHECK(strcmp(g_desk_dv_link_lbl, "Docs") == 0);

    g_desk_dv_link_cnt = 0;
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, false);
    CHECK(g_desk_dv_link_cnt == 0);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

#ifdef EGUI_USE_FREETYPE
    static const GuiDocBlock k_cjk[1] = {{EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
                                          "\xE4\xBD\xBF\xE7\x94\xA8 "
                                          "**\xE7\xB2\x97\xE4\xBD\x93**\xE3\x80\x81"
                                          "*\xE6\x96\x9C\xE4\xBD\x93*\xE3\x80\x81`egui_init()`"
                                          "\xE3\x80\x81"
                                          "~~\xE6\x97\xA7\xE6\x8E\xA5\xE5\x8F\xA3~~ \xE5\x92\x8C "
                                          "[\xE6\x96\x87\xE6\xA1\xA3](https://egui.dev)",
                                          0u, 1u, NULL, NULL}};
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx fdv = egui_add_node(&fctx, froot, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&fctx, fdv, 460, 140);
    CHECK(egui_docview_set_blocks(&fctx, fdv, k_cjk, 1u));
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fctx.nodes[fdv].x + 2, fctx.nodes[fdv].y + 2);
    bool cjk_painted = false;
    for (int y = fctx.nodes[fdv].y + 8; y < fctx.nodes[fdv].y + 80 && !cjk_painted; y += 2) {
        for (int x = fctx.nodes[fdv].x + 12; x < fctx.nodes[fdv].x + 420; x += 4) {
            if (px_at(x, y) != fbg) {
                cjk_painted = true;
                break;
            }
        }
    }
    CHECK(cjk_painted);
    egui_input_focus_next(&fctx);
    egui_input_key_mod(&fctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    char ft_out[256];
    CHECK(egui_docview_copy_selection(&fctx, fdv, ft_out, (uint32_t)sizeof(ft_out)) > 16u);
    CHECK(strstr(ft_out, "egui_init()") != NULL);
    egui_ft_destroy(ft);
#endif
}

static void test_docview_diff_and_table_desktop(void)
{
    static const GuiDocBlock k_blocks[2] = {{EGUI_DOC_TABLE, 0u, 0u, (const char *)0, 0u, 0u,
                                             "| Metric | Target | Result |\n"
                                             "| :--- | :---: | ---: |\n"
                                             "| Core | C11 | 0 malloc |\n"
                                             "| Theme | Dark | Ready |",
                                             0u, 1u, NULL, NULL},
                                            {EGUI_DOC_DIFF, 0u, 0u, "src/egui_docview.c", 18u, 0u,
                                             "@@ -10,2 +10,2 @@\n"
                                             "-int old_val = 1;\n"
                                             "+int new_val = 2;\n"
                                             " return new_val;",
                                             0u, 2u, NULL, NULL}};

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 520, 320);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 2u));
    g_desk_dv_copy_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_desk_dv_copy);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect r_tbl = {0, 0, 0, 0}, r_diff = {0, 0, 0, 0}, r_copy = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r_tbl));
    CHECK(egui_docview_block_rect(&ctx, dv, 1u, &r_diff));
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 1u, &r_copy));

    /* Check diff block has both green-dominant (+) and red-dominant (-) pixels */
    bool has_green = false;
    bool has_red = false;
    for (int y = r_diff.y1 + 20; y <= r_diff.y2 - 2; y++) {
        for (int x = r_diff.x1 + 2; x <= r_diff.x2 - 2; x += 4) {
            uint32_t c = (uint32_t)px_at(x, y);
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t g = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            if (g > r + 15u && g > b + 5u) has_green = true;
            if (r > g + 15u && r > b + 5u) has_red = true;
        }
    }
    CHECK(has_green);
    CHECK(has_red);

    /* Hover cursor over diff [Copy] -> POINTER; click copies raw patch */
    int16_t cx = (int16_t)((r_copy.x1 + r_copy.x2) / 2);
    int16_t cy = (int16_t)((r_copy.y1 + r_copy.y2) / 2);
    egui_input_pointer_move(&ctx, cx, cy);
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(g_desk_dv_copy_cnt == 1);
    CHECK(strstr(g_desk_dv_copy, "+int new_val = 2;") != NULL);

    /* Hover over table body -> TEXT cursor; drag-select copies substring */
    egui_input_pointer_move(&ctx, (int16_t)(r_tbl.x1 + 10), (int16_t)(r_tbl.y1 + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_touch(&ctx, (int16_t)(r_tbl.x1 + 8), (int16_t)(r_tbl.y1 + 8), true);
    egui_input_touch(&ctx, (int16_t)(r_tbl.x1 + 90), (int16_t)(r_tbl.y1 + 8), true);
    egui_input_touch(&ctx, (int16_t)(r_tbl.x1 + 90), (int16_t)(r_tbl.y1 + 8), false);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    char sel_out[128];
    CHECK(egui_docview_copy_selection(&ctx, dv, sel_out, (uint32_t)sizeof(sel_out)) > 0u);

    /* Dark theme table rendering check */
    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r_tbl));
    GuiColor tbl_hdr = px_at(r_tbl.x1 + 4, r_tbl.y1 + 4);
    GuiColor tbl_row = px_at(r_tbl.x1 + 4, r_tbl.y2 - 6);
    CHECK(tbl_hdr != tbl_row);

#ifdef EGUI_USE_FREETYPE
    static const GuiDocBlock k_ft[2] = {{EGUI_DOC_TABLE, 0u, 0u, (const char *)0, 0u, 0u,
                                         "| \xE6\xA8\xA1\xE5\x9D\x97 | \xE7\x8A\xB6\xE6\x80\x81 |\n"
                                         "| :--- | ---: |\n"
                                         "| \xE5\xB7\xAE\xE5\xBC\x82\xE5\x9D\x97 | "
                                         "\xE9\x80\x9A\xE8\xBF\x87 |",
                                         0u, 1u, NULL, NULL},
                                        {EGUI_DOC_DIFF, 0u, 0u, "ft.diff", 7u, 0u,
                                         "@@ -1 +1 "
                                         "@@\n-\xE6\x97\xA7\xE6\x96\x87\xE6\x9C\xAC\n+"
                                         "\xE6\x96\xB0\xE6\x96\x87\xE6\x9C\xAC",
                                         0u, 2u, NULL, NULL}};
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    const GuiFontBackend *fb = egui_ft_backend(ft);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, fb);
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    GuiIdx fdv = egui_add_node(&fctx, froot, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&fctx, fdv, 500, 260);
    CHECK(egui_docview_set_blocks(&fctx, fdv, k_ft, 2u));
    egui_layout(&fctx);
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiRect fr0 = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&fctx, fdv, 0u, &fr0));
    GuiColor tbg = px_at(fr0.x1 + 2, fr0.y1 + 2);
    bool ft_painted = false;
    for (int y = fr0.y1 + 4; y < fr0.y2 - 2 && !ft_painted; y += 2) {
        for (int x = fr0.x1 + 4; x < fr0.x2 - 4; x += 4) {
            if (px_at(x, y) != tbg) {
                ft_painted = true;
                break;
            }
        }
    }
    CHECK(ft_painted);
    egui_input_focus_next(&fctx);
    egui_input_key_mod(&fctx, EGUI_KEY_SELECT_ALL, EGUI_MOD_CTRL, true);
    char ft_out[256];
    CHECK(egui_docview_copy_selection(&fctx, fdv, ft_out, (uint32_t)sizeof(ft_out)) > 20u);
    CHECK(strstr(ft_out, "\xE6\xA8\xA1\xE5\x9D\x97") != NULL);
    CHECK(strstr(ft_out, "\xE6\x96\xB0\xE6\x96\x87\xE6\x9C\xAC") != NULL);
    egui_ft_destroy(ft);
#endif
}

typedef struct {
    GuiCtx *ctx;
    GuiIdx ta;
    uint16_t tok_start;
    uint16_t tok_end;
    int cmd_count;
    uint32_t cmd_id;
    int ta_submit_count;
    bool ac_suppress;
} DeskPalState;

static const GuiCmdItem g_desk_cmds[10] = {
    {"Toggle Theme", "Appearance", "Ctrl+D", 1u}, {"Switch to AI Tab", "Navigation", "Tab 8", 2u},
    {"Run Demo Prompt", "AI Worker", NULL, 3u},   {"Clear Session", "AI Worker", "/clear", 4u},
    {"Open Modal Dialog", "Overlays", NULL, 5u},  {"Open Drawer Panel", "Overlays", NULL, 6u},
    {"Inspect DocView", "Workspace", NULL, 7u},   {"Verify Build", "Build", NULL, 8u},
    {"Format Codebase", "Tools", NULL, 9u},       {"Export Logs", "Tools", NULL, 10u}};

static const GuiAutoItem g_desk_slash[4] = {{"/help", "Show commands", "/help ", 1u},
                                            {"/diff", "Preview diff card", "/diff ", 2u},
                                            {"/table", "Render table", "/table ", 3u},
                                            {"/clear", "Reset chat", "/clear", 4u}};

static const GuiAutoItem g_desk_mentions[3] = {
    {"@src/egui_docview.c", "Streaming DocView", "@src/egui_docview.c ", 10u},
    {"@src/egui_palette.c", "Command Palette", "@src/egui_palette.c ", 11u},
    {"@include/egui.h", "Public API", "@include/egui.h ", 12u}};

static void on_desk_cmd_select(uint16_t idx, uint32_t id, void *user)
{
    (void)idx;
    DeskPalState *st = (DeskPalState *)user;
    if (!st) return;
    st->cmd_count++;
    st->cmd_id = id;
}

static bool on_desk_shortcut(GuiKey key, uint8_t mods, void *user)
{
    (void)mods;
    DeskPalState *st = (DeskPalState *)user;
    if (key == EGUI_KEY_CMD_PALETTE && st && st->ctx) {
        egui_cmdpalette_open(st->ctx, g_desk_cmds, 10u, "Type command...", on_desk_cmd_select,
                             NULL);
        return true;
    }
    return false;
}

static void on_desk_ac_pick(uint16_t idx, const GuiAutoItem *item, void *user)
{
    (void)idx;
    DeskPalState *st = (DeskPalState *)user;
    if (!st || !st->ctx || !item) return;
    const char *ins = item->insert ? item->insert : item->label;
    st->ac_suppress = true;
    (void)egui_textarea_replace_range(st->ctx, st->ta, st->tok_start, st->tok_end, ins);
    st->ac_suppress = false;
}

static void on_desk_ta_change(GuiIdx node, const char *text, void *user)
{
    DeskPalState *st = (DeskPalState *)user;
    if (!st || !st->ctx || st->ac_suppress || !text || node != st->ta) return;
    uint16_t caret = egui_textarea_get_caret(st->ctx, node);
    uint16_t ts = caret;
    while (ts > 0u && text[ts - 1u] != ' ' && text[ts - 1u] != '\n')
        ts--;
    if (ts < caret && (text[ts] == '/' || text[ts] == '@')) {
        GuiRect anchor;
        if (!egui_textarea_caret_rect(st->ctx, node, &anchor)) return;
        st->tok_start = ts;
        st->tok_end = caret;
        const char *flt = text + ts + 1u;
        if (text[ts] == '/') {
            egui_autocomplete_open(st->ctx, node, anchor, "Slash Commands", g_desk_slash, 4u, flt,
                                   on_desk_ac_pick, NULL);
        } else {
            egui_autocomplete_open(st->ctx, node, anchor, "Context Files", g_desk_mentions, 3u, flt,
                                   on_desk_ac_pick, NULL);
        }
    } else {
        egui_autocomplete_close(st->ctx);
    }
}

static void on_desk_ta_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    DeskPalState *st = (DeskPalState *)user;
    if (st) st->ta_submit_count++;
}

static void test_palette_and_autocomplete_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    (void)egui_add_node(&ctx, root, TAG_BOX, CLS_GROW);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, CLS_GROW);
    egui_set_size(&ctx, ta, 600, 72);

    static char prompt_buf[256];
    prompt_buf[0] = '\0';
    CHECK(egui_textarea_bind(&ctx, ta, prompt_buf, (uint16_t)sizeof(prompt_buf), "Prompt"));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);

    DeskPalState ds;
    memset(&ds, 0, sizeof(ds));
    ds.ctx = &ctx;
    ds.ta = ta;
    egui_set_user_data(&ctx, &ds);
    egui_set_on_shortcut(&ctx, on_desk_shortcut);
    egui_textarea_set_on_change(&ctx, ta, on_desk_ta_change);
    egui_textarea_set_on_submit(&ctx, ta, on_desk_ta_submit);
    egui_layout(&ctx);

    /* Open Command Palette in Light theme: cursor, IME rect, wheel scroll, light vs dark pixel */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    GuiRect cp_r = {0, 0, 0, 0}, cp_ir = {0, 0, 0, 0}, ime_r = {0, 0, 0, 0};
    CHECK(egui_cmdpalette_rect(&ctx, &cp_r));
    CHECK(egui_cmdpalette_item_rect(&ctx, 1u, &cp_ir));
    CHECK(egui_input_get_ime_rect(&ctx, &ime_r));
    CHECK(ime_r.x1 > cp_r.x1 && ime_r.y1 >= cp_r.y1 && ime_r.y2 < cp_ir.y1);

    egui_input_pointer_move(&ctx, (int16_t)(cp_r.x1 + 30), (int16_t)(cp_r.y1 + 16));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_TEXT);
    egui_input_pointer_move(&ctx, (int16_t)(cp_ir.x1 + 20), (int16_t)(cp_ir.y1 + 10));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor light_hdr = px_at(cp_r.x1 + 14, cp_r.y1 + 14);

    /* Wheel scroll advances visible rows on 10-item list */
    egui_input_wheel(&ctx, (int16_t)(cp_ir.x1 + 10), (int16_t)(cp_ir.y1 + 10), 0, 36);
    CHECK(ctx.cmdpalette.scroll_row > 0u);

    /* Switch to Dark theme and verify palette pixels change */
    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor dark_hdr = px_at(cp_r.x1 + 14, cp_r.y1 + 14);
    CHECK(dark_hdr != light_hdr);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(ds.cmd_count == 1);

    /* Bottom-positioned textarea prompt '/' & '@' autocomplete -> ABOVE-caret placement */
    egui_set_theme(&ctx, &g_pc_light_sheet);
    egui_layout(&ctx);
    const GuiNode *tan = &ctx.nodes[ta];
    egui_input_touch(&ctx, (int16_t)(tan->x + 10), (int16_t)(tan->y + 10), true);
    egui_input_touch(&ctx, (int16_t)(tan->x + 10), (int16_t)(tan->y + 10), false);
    CHECK(ctx.focused_node == ta);

    egui_input_text(&ctx, "/di");
    CHECK(egui_autocomplete_is_open(&ctx));
    GuiRect caret_r = {0, 0, 0, 0}, ac_r = {0, 0, 0, 0}, ac_ir = {0, 0, 0, 0};
    CHECK(egui_textarea_caret_rect(&ctx, ta, &caret_r));
    CHECK(egui_autocomplete_rect(&ctx, &ac_r));
    CHECK(egui_autocomplete_item_rect(&ctx, 0u, &ac_ir));
    CHECK(ac_r.y2 < caret_r.y1);

    egui_input_pointer_move(&ctx, (int16_t)(ac_ir.x1 + 10), (int16_t)(ac_ir.y1 + 8));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);

    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(strcmp(prompt_buf, "/diff ") == 0);
    CHECK(ds.ta_submit_count == 0);

    /* Ctrl+Z undoes autocomplete replacement */
    egui_input_key_mod(&ctx, EGUI_KEY_UNDO, EGUI_MOD_CTRL, true);
    CHECK(strcmp(prompt_buf, "/di") == 0);

    /* Trigger @ mention completion and render in dark theme */
    egui_input_text(&ctx, " @doc");
    CHECK(egui_autocomplete_is_open(&ctx));
    CHECK(egui_autocomplete_match_count(&ctx) >= 1u);
    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(strcmp(prompt_buf, "/di @src/egui_docview.c ") == 0);

#ifdef EGUI_USE_FREETYPE
    static const GuiCmdItem k_ft_cmds[2] = {
        {"\xE5\x88\x87\xE6\x8D\xA2\xE4\xB8\xBB\xE9\xA2\x98", "\xE5\xA4\x96\xE8\xA7\x82", "Ctrl+D",
         1u},
        {"\xE6\xB8\x85\xE7\xA9\xBA\xE5\xAF\xB9\xE8\xAF\x9D", "AI", "/clear", 2u}};
    EguiFtEngine *ft = egui_ft_create_ex(NULL, NULL, NULL);
    CHECK(ft != NULL);
    GuiCtx fctx;
    egui_init(&fctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font_backend(&fctx, egui_ft_backend(ft));
    GuiIdx froot = egui_add_node(&fctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&fctx, froot, 640, 480);
    egui_layout(&fctx);
    egui_cmdpalette_open(&fctx, k_ft_cmds, 2u,
                         "\xE8\xBE\x93\xE5\x85\xA5\xE5\x91\xBD\xE4\xBB\xA4...", NULL, NULL);
    CHECK(egui_cmdpalette_match_count(&fctx) == 2u);
    egui_input_text(&fctx, "\xE6\xB8\x85\xE7\xA9\xBA");
    CHECK(egui_cmdpalette_match_count(&fctx) == 1u);
    GuiRect fr = {0, 0, 0, 0};
    CHECK(egui_cmdpalette_rect(&fctx, &fr));
    cap_clear(0u);
    egui_render_frame(&fctx, g_tile_ptrs);
    GuiColor fbg = px_at(fr.x1 + 12, fr.y1 + 12);
    bool ft_cp_drawn = false;
    for (int y = fr.y1 + 6; y < fr.y2 - 6 && !ft_cp_drawn; y += 2) {
        for (int x = fr.x1 + 6; x < fr.x2 - 6; x += 4) {
            if (px_at(x, y) != fbg) {
                ft_cp_drawn = true;
                break;
            }
        }
    }
    CHECK(ft_cp_drawn);
    egui_ft_destroy(ft);
#endif
}

static void dt_sleep_us(long usec)
{
    egui_test_sleep_us(usec);
}

typedef struct {
    GuiWorkerQueue *q;
    GuiCancelToken *cancel;
    const char *src_md;
    uint32_t src_len;
    uint32_t job_id;
    uint32_t pushed_events;
} DtStreamProdArgs;

static void dt_wake_inc_cb(void *user)
{
    egui_atomic_u32 *cnt = (egui_atomic_u32 *)user;
    if (cnt) atomic_fetch_add_explicit(cnt, 1u, memory_order_relaxed);
}

static void dt_push_wait(GuiWorkerQueue *q, const GuiWorkerEvent *ev, uint32_t *pushed)
{
    while (!egui_worker_queue_push(q, ev)) {
        dt_sleep_us(500L);
    }
    if (pushed) (*pushed)++;
}

static void *dt_stream_producer_thread(void *arg)
{
    DtStreamProdArgs *pa = (DtStreamProdArgs *)arg;
    GuiWorkerEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.job_id = pa->job_id;
    ev.kind = EGUI_WORKER_EV_TOOL_START;
    ev.flags = EGUI_DOC_STATUS_RUNNING;
    snprintf(ev.text, sizeof(ev.text), "inspect_worker(\"src/egui_async.c\")");
    ev.len = (uint16_t)strlen(ev.text);
    dt_push_wait(pa->q, &ev, &pa->pushed_events);
    dt_sleep_us(1000L);

    memset(&ev, 0, sizeof(ev));
    ev.job_id = pa->job_id;
    ev.kind = EGUI_WORKER_EV_TOOL_OUTPUT;
    ev.flags = EGUI_DOC_STATUS_OK;
    snprintf(ev.text, sizeof(ev.text), "Verified SPSC lock-free ring (0 malloc, UTF-8 safe).");
    ev.len = (uint16_t)strlen(ev.text);
    dt_push_wait(pa->q, &ev, &pa->pushed_events);

    /* Stream Markdown in 48-byte UTF-8-aligned slices so GUI thread interleaves cleanly */
    uint32_t off = 0u;
    while (off < pa->src_len) {
        uint32_t orig_end = off + 48u;
        if (orig_end > pa->src_len) orig_end = pa->src_len;
        uint32_t end = orig_end;
        if (end < pa->src_len) {
            uint32_t steps = 0u;
            while (end > off && (((uint8_t)pa->src_md[end] & 0xC0u) == 0x80u) && steps < 4u) {
                end--;
                steps++;
            }
            if (end == off || (((uint8_t)pa->src_md[end] & 0xC0u) == 0x80u)) end = orig_end;
        }
        uint16_t slice = (uint16_t)(end - off);
        memset(&ev, 0, sizeof(ev));
        ev.job_id = pa->job_id;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.len = slice;
        memcpy(ev.text, pa->src_md + off, slice);
        ev.text[slice] = '\0';
        dt_push_wait(pa->q, &ev, &pa->pushed_events);
        off = end;
        dt_sleep_us(500L);
    }

    memset(&ev, 0, sizeof(ev));
    ev.job_id = pa->job_id;
    ev.kind = EGUI_WORKER_EV_DONE;
    dt_push_wait(pa->q, &ev, &pa->pushed_events);
    return NULL;
}

typedef struct {
    uint32_t active_job_id;
    char tool_title[96];
    char tool_output[256];
    uint8_t tool_status;
    char md_buf[2048];
    uint32_t md_len;
    uint32_t ignored_stale;
    uint32_t delta_events;
    bool changed;
    bool done;
    bool cancelled;
} DtStreamConsState;

static void dt_stream_consume_cb(const GuiWorkerEvent *ev, void *user)
{
    DtStreamConsState *st = (DtStreamConsState *)user;
    if (!ev || !st) return;
    if (ev->job_id != st->active_job_id) {
        st->ignored_stale++;
        return;
    }
    switch (ev->kind) {
    case EGUI_WORKER_EV_TOOL_START:
        snprintf(st->tool_title, sizeof(st->tool_title), "%.*s", (int)ev->len, ev->text);
        st->tool_status = ev->flags;
        st->changed = true;
        break;
    case EGUI_WORKER_EV_TOOL_OUTPUT:
        snprintf(st->tool_output, sizeof(st->tool_output), "%.*s", (int)ev->len, ev->text);
        st->tool_status = ev->flags;
        st->changed = true;
        break;
    case EGUI_WORKER_EV_TEXT_DELTA: {
        st->delta_events++;
        uint32_t avail = (uint32_t)(sizeof(st->md_buf) - 1u - st->md_len);
        uint32_t copy = (ev->len < avail) ? (uint32_t)ev->len : avail;
        if (copy > 0u) {
            memcpy(st->md_buf + st->md_len, ev->text, copy);
            st->md_len += copy;
            st->md_buf[st->md_len] = '\0';
            st->changed = true;
        }
        break;
    }
    case EGUI_WORKER_EV_DONE:
        st->done = true;
        st->changed = true;
        break;
    case EGUI_WORKER_EV_CANCELLED:
        st->cancelled = true;
        break;
    default:
        break;
    }
}

typedef struct {
    GuiWorkerQueue *q;
    GuiCancelToken *cancel;
    uint32_t job_id;
    uint32_t sent_chunks;
} DtCancelProdArgs;

static void *dt_cancel_producer_thread(void *arg)
{
    DtCancelProdArgs *ca = (DtCancelProdArgs *)arg;
    GuiWorkerEvent ev;
    for (uint32_t i = 0u; i < 200u; i++) {
        if (egui_cancel_is_requested(ca->cancel)) {
            memset(&ev, 0, sizeof(ev));
            ev.job_id = ca->job_id;
            ev.kind = EGUI_WORKER_EV_CANCELLED;
            while (!egui_worker_queue_push(ca->q, &ev))
                dt_sleep_us(200L);
            return NULL;
        }
        memset(&ev, 0, sizeof(ev));
        ev.job_id = ca->job_id;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = (int32_t)i;
        snprintf(ev.text, sizeof(ev.text), "delta-%03u ", (unsigned)i);
        ev.len = (uint16_t)strlen(ev.text);
        while (!egui_worker_queue_push(ca->q, &ev)) {
            if (egui_cancel_is_requested(ca->cancel)) break;
            dt_sleep_us(200L);
        }
        ca->sent_chunks++;
        dt_sleep_us(1500L);
    }
    memset(&ev, 0, sizeof(ev));
    ev.job_id = ca->job_id;
    ev.kind = EGUI_WORKER_EV_DONE;
    (void)egui_worker_queue_push(ca->q, &ev);
    return NULL;
}

typedef struct {
    GuiWorkerQueue *q;
    uint32_t total;
} DtStressProdArgs;

static void *dt_stress_producer_thread(void *arg)
{
    DtStressProdArgs *sa = (DtStressProdArgs *)arg;
    for (uint32_t i = 0u; i < sa->total; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 42u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = (int32_t)i;
        while (egui_worker_queue_is_full(sa->q))
            dt_sleep_us(10L);
        while (!egui_worker_queue_push(sa->q, &ev))
            dt_sleep_us(10L);
    }
    return NULL;
}

static void test_async_worker_stream_desktop(void)
{
    static const char *const k_stream_md = "# Async Worker Report · 异步线程流式报告\n"
                                           "Lock-free SPSC stream with **bold**, *italic*, "
                                           "`code()`, and [docs](egui://async).\n\n"
                                           "| Layer | Sync Primitive | Allocation |\n"
                                           "| :--- | :---: | ---: |\n"
                                           "| Core Ring | C11 Acquire/Release | zero-malloc |\n"
                                           "| Desktop Port | SDL Thread + `pc_wake()` | static "
                                           "pool |\n\n"
                                           "```diff src/egui_async.c\n"
                                           "@@ -1,2 +1,3 @@\n"
                                           " egui_worker_queue_push(q, &ev);\n"
                                           "+if (q->wake_cb) q->wake_cb(q->wake_user);\n"
                                           "```";

    /* Subtest A: Real pthread producer -> GuiWorkerQueue -> DocView render */
    GuiWorkerEvent slots[32];
    GuiWorkerQueue q;
    egui_atomic_u32 wakes;
    atomic_init(&wakes, 0u);
    CHECK(egui_worker_queue_init(&q, slots, 32u, dt_wake_inc_cb, &wakes));

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 620, 460);

    GuiDocBlock blocks[32];
    uint32_t block_cap = 0u;
    bool bound = false;

    DtStreamConsState st;
    memset(&st, 0, sizeof(st));
    st.active_job_id = 1u;

    DtStreamProdArgs pa;
    pa.q = &q;
    pa.cancel = NULL;
    pa.src_md = k_stream_md;
    pa.src_len = (uint32_t)strlen(k_stream_md);
    pa.job_id = 1u;
    pa.pushed_events = 0u;

    egui_test_thread_t prod_thr;
    CHECK(egui_test_thread_create(&prod_thr, dt_stream_producer_thread, &pa) == 0);

    for (int iter = 0; iter < 4000 && !st.done; iter++) {
        st.changed = false;
        (void)egui_worker_queue_poll(&q, 8u, dt_stream_consume_cb, &st);
        if (st.changed) {
            uint32_t n = 0u;
            if (st.tool_title[0]) {
                memset(&blocks[n], 0, sizeof(blocks[n]));
                blocks[n].kind = EGUI_DOC_TOOL_CALL;
                blocks[n].flags = st.tool_status;
                blocks[n].title = st.tool_title;
                blocks[n].title_len = (uint16_t)strlen(st.tool_title);
                blocks[n].text = st.tool_output;
                blocks[n].text_len = (uint32_t)strlen(st.tool_output);
                n++;
            }
            if (st.md_len > 0u && n < 32u) {
                n += egui_md_parse_blocks(st.md_buf, st.md_len, &blocks[n], 32u - n);
            }
            if (!bound || n != block_cap) {
                block_cap = n;
                bound = true;
                egui_docview_set_blocks(&ctx, dv, blocks, block_cap);
            } else {
                egui_docview_notify_changed(&ctx, dv, true);
            }
            egui_render_frame(&ctx, g_tile_ptrs);
        } else {
            dt_sleep_us(500L);
        }
    }
    CHECK(egui_test_thread_join(&prod_thr) == 0);

    CHECK(st.done);
    CHECK(egui_worker_queue_dropped(&q) == 0u);
    CHECK(atomic_load_explicit(&wakes, memory_order_acquire) == pa.pushed_events);
    CHECK(st.md_len == pa.src_len);
    CHECK(memcmp(st.md_buf, k_stream_md, pa.src_len) == 0);
    CHECK(strcmp(st.tool_title, "inspect_worker(\"src/egui_async.c\")") == 0);
    CHECK(st.tool_status == EGUI_DOC_STATUS_OK);

    bool saw_heading = false, saw_table = false, saw_diff = false;
    for (uint32_t i = 0u; i < block_cap; i++) {
        if (blocks[i].kind == EGUI_DOC_HEADING) saw_heading = true;
        if (blocks[i].kind == EGUI_DOC_TABLE) saw_table = true;
        if (blocks[i].kind == EGUI_DOC_DIFF) saw_diff = true;
    }
    CHECK(saw_heading && saw_table && saw_diff);

    /* Render Light + Dark frames and verify visible pixels */
    cap_clear(0x00000000u);
    egui_invalidate(&ctx, (GuiRect){0, 0, 639, 479});
    egui_render_frame(&ctx, g_tile_ptrs);
    bool light_diff = false;
    GuiColor base_light = px_at(620, 10);
    for (int y = 20; y < 380 && !light_diff; y += 8) {
        for (int x = 20; x < 500; x += 8) {
            if (px_at(x, y) != base_light) {
                light_diff = true;
                break;
            }
        }
    }
    CHECK(light_diff);

    egui_set_theme(&ctx, &g_pc_dark_sheet);
    egui_render_frame(&ctx, g_tile_ptrs);
    bool dark_diff = false;
    GuiColor base_dark = px_at(620, 10);
    for (int y = 20; y < 380 && !dark_diff; y += 8) {
        for (int x = 20; x < 500; x += 8) {
            if (px_at(x, y) != base_dark) {
                dark_diff = true;
                break;
            }
        }
    }
    CHECK(dark_diff);
    CHECK(base_dark != base_light);

    /* Subtest B: Mid-stream cancellation + stale job_id filtering */
    egui_worker_queue_reset(&q);
    GuiCancelToken cancel;
    egui_cancel_init(&cancel);

    GuiWorkerEvent stale_ev;
    memset(&stale_ev, 0, sizeof(stale_ev));
    stale_ev.job_id = 1u;
    stale_ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
    snprintf(stale_ev.text, sizeof(stale_ev.text), "STALE");
    stale_ev.len = 5u;
    CHECK(egui_worker_queue_push(&q, &stale_ev));

    DtStreamConsState cst;
    memset(&cst, 0, sizeof(cst));
    cst.active_job_id = 2u;

    DtCancelProdArgs ca;
    ca.q = &q;
    ca.cancel = &cancel;
    ca.job_id = 2u;
    ca.sent_chunks = 0u;

    egui_test_thread_t cthr;
    CHECK(egui_test_thread_create(&cthr, dt_cancel_producer_thread, &ca) == 0);
    for (int iter = 0; iter < 4000 && !cst.cancelled && !cst.done; iter++) {
        (void)egui_worker_queue_poll(&q, 16u, dt_stream_consume_cb, &cst);
        if (cst.delta_events >= 3u && !egui_cancel_is_requested(&cancel)) {
            egui_cancel_request(&cancel);
        }
        dt_sleep_us(500L);
    }
    CHECK(egui_test_thread_join(&cthr) == 0);
    CHECK(cst.ignored_stale == 1u);
    CHECK(cst.cancelled);
    CHECK(!cst.done);
    CHECK(ca.sent_chunks >= 3u && ca.sent_chunks < 200u);
    CHECK(strncmp(cst.md_buf, "delta-000", 9) == 0);

    /* Subtest C: 10,000-event lock-free concurrent SPSC stress test */
    GuiWorkerEvent stress_slots[16];
    GuiWorkerQueue sq;
    CHECK(egui_worker_queue_init(&sq, stress_slots, 16u, NULL, NULL));

    DtStressProdArgs sa;
    sa.q = &sq;
    sa.total = 10000u;
    egui_test_thread_t sthr;
    CHECK(egui_test_thread_create(&sthr, dt_stress_producer_thread, &sa) == 0);

    uint32_t recvd = 0u;
    int32_t expected_code = 0;
    bool seq_ok = true;
    for (int spin = 0; spin < 2000000 && recvd < sa.total; spin++) {
        GuiWorkerEvent ev;
        if (egui_worker_queue_pop(&sq, &ev)) {
            if (ev.code != expected_code || ev.job_id != 42u) seq_ok = false;
            expected_code++;
            recvd++;
        } else {
            dt_sleep_us(5L);
        }
    }
    CHECK(egui_test_thread_join(&sthr) == 0);
    CHECK(recvd == 10000u);
    CHECK(seq_ok);
    CHECK(egui_worker_queue_dropped(&sq) == 0u);

    /* Subtest D: Structured agent event kinds (thinking/plan/approval/diff/usage) */
    GuiWorkerEvent a_slots[16];
    GuiWorkerQueue aq;
    CHECK(egui_worker_queue_init(&aq, a_slots, 16u, NULL, NULL));
    static const uint8_t k_kinds[5] = {EGUI_WORKER_EV_THINKING, EGUI_WORKER_EV_PLAN,
                                       EGUI_WORKER_EV_APPROVAL_REQ, EGUI_WORKER_EV_DIFF,
                                       EGUI_WORKER_EV_USAGE};
    static const char *const k_texts[5] = {"Inspecting core invariants", "[x] Check GuiNode <= 40B",
                                           "shell: cmake --build build", "@@ -1,1 +1,1 @@\n-a\n+b",
                                           "1.5k tok · 14% ctx"};
    for (uint32_t i = 0u; i < 5u; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 77u;
        ev.kind = k_kinds[i];
        ev.code = (int32_t)(i + 10u);
        ev.flags = (uint8_t)(i + 1u);
        ev.len = (uint16_t)strlen(k_texts[i]);
        memcpy(ev.text, k_texts[i], ev.len);
        CHECK(egui_worker_queue_push(&aq, &ev));
    }
    for (uint32_t i = 0u; i < 5u; i++) {
        GuiWorkerEvent out_ev;
        CHECK(egui_worker_queue_pop(&aq, &out_ev));
        CHECK(out_ev.job_id == 77u);
        CHECK(out_ev.kind == k_kinds[i]);
        CHECK(out_ev.code == (int32_t)(i + 10u));
        CHECK(strcmp(out_ev.text, k_texts[i]) == 0);
    }
}

static uint32_t g_dt_act_block = 0u;
static uint32_t g_dt_act_id = 0u;
static void on_dt_block_action(GuiIdx node, uint32_t block_idx, uint32_t block_id,
                               uint32_t action_id, void *user)
{
    (void)node;
    (void)block_id;
    (void)user;
    g_dt_act_block = block_idx;
    g_dt_act_id = action_id;
}

static void test_docview_codex_features_desktop(void)
{
    static const GuiDocAction k_acts[3] = {{"Reject", 1u, EGUI_DOC_ACT_DANGER, 0u},
                                           {"Skip", 2u, EGUI_DOC_ACT_DEFAULT, 1u}, /* disabled */
                                           {"Approve", 3u, EGUI_DOC_ACT_PRIMARY, 0u}};
    static uint32_t k_img_px[16 * 8];
    for (uint32_t y = 0u; y < 8u; y++) {
        for (uint32_t x = 0u; x < 16u; x++) {
            k_img_px[y * 16u + x] = ((x + y) & 1u) ? 0xFF38BDF8u : 0xFF1E293Bu;
        }
    }
    static const GuiImage k_img = {16u, 8u, EGUI_IMG_ARGB8888, 0u, k_img_px};
    static const GuiDocBlock k_blocks[3] = {
        {.kind = EGUI_DOC_CODE,
         .title = "c",
         .title_len = 1u,
         .text = "/* comment */\nint main(void) {\n    return 42;\n}",
         .id = 10u},
        {.kind = EGUI_DOC_TOOL_CALL,
         .action_count = 3u,
         .flags = EGUI_DOC_STATUS_RUNNING | EGUI_DOC_ANSI,
         .title = "ctest --output-on-failure",
         .text = "\x1b[32m100% passed\x1b[0m\n\x1b[1;31m0 failed\x1b[0m",
         .id = 11u,
         .actions = k_acts},
        {.kind = EGUI_DOC_IMAGE, .title = "screenshot.png", .id = 12u, .image = &k_img}};

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 480), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 480);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 520, 420);
    egui_docview_set_on_block_action(&ctx, dv, on_dt_block_action);
    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 3u));
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* 1. Syntax highlighting: verify multiple distinct foreground colors painted in code block */
    GuiRect cr;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &cr));
    GuiColor code_bg = px_at(cr.x1 + 2, cr.y2 - 2);
    GuiColor c_first = 0u;
    bool multi_col = false;
    for (int y = cr.y1 + 28; y < cr.y2 - 4 && !multi_col; y += 2) {
        for (int x = cr.x1 + 8; x < cr.x2 - 8; x += 2) {
            GuiColor p = px_at(x, y);
            if (p != code_bg) {
                if (c_first == 0u)
                    c_first = p;
                else if (p != c_first) {
                    multi_col = true;
                    break;
                }
            }
        }
    }
    CHECK(multi_col);

    /* 2. Inline action buttons: hover cursor, disabled ignored, primary fires callback */
    GuiRect r_dis, r_pri;
    CHECK(egui_docview_action_btn_rect(&ctx, dv, 1u, 1u, &r_dis));
    CHECK(egui_docview_action_btn_rect(&ctx, dv, 1u, 2u, &r_pri));
    g_dt_act_id = 0u;
    egui_input_touch(&ctx, (int16_t)((r_dis.x1 + r_dis.x2) / 2),
                     (int16_t)((r_dis.y1 + r_dis.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_dis.x1 + r_dis.x2) / 2),
                     (int16_t)((r_dis.y1 + r_dis.y2) / 2), false);
    CHECK(g_dt_act_id == 0u);
    egui_input_pointer_move(&ctx, (int16_t)((r_pri.x1 + r_pri.x2) / 2),
                            (int16_t)((r_pri.y1 + r_pri.y2) / 2));
    CHECK(egui_get_cursor(&ctx) == EGUI_CURSOR_POINTER);
    egui_input_touch(&ctx, (int16_t)((r_pri.x1 + r_pri.x2) / 2),
                     (int16_t)((r_pri.y1 + r_pri.y2) / 2), true);
    egui_input_touch(&ctx, (int16_t)((r_pri.x1 + r_pri.x2) / 2),
                     (int16_t)((r_pri.y1 + r_pri.y2) / 2), false);
    CHECK(g_dt_act_block == 1u && g_dt_act_id == 3u);

    /* 3. ANSI clean copy */
    egui_docview_set_selection(&ctx, dv, 1u, 0u, 1u, 40u);
    char ansi_out[64];
    CHECK(egui_docview_copy_selection(&ctx, dv, ansi_out, (uint32_t)sizeof(ansi_out)) > 0u);
    CHECK(strcmp(ansi_out, "100% passed\n0 failed") == 0);

    /* 4. Image block painted */
    GuiRect ir;
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &ir));
    CHECK(px_at((int16_t)(ir.x1 + 8), (int16_t)(ir.y1 + 8)) == 0xFF1E293Bu);
    CHECK(px_at((int16_t)(ir.x1 + 9), (int16_t)(ir.y1 + 8)) == 0xFF38BDF8u);

    /* 5. TextArea auto-grow */
    char tbuf[256] = "one";
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, CLS_CARD);
    CHECK(egui_textarea_bind(&ctx, ta, tbuf, (uint16_t)sizeof(tbuf), NULL));
    egui_textarea_set_auto_grow(&ctx, ta, true, 1u, 4u);
    egui_layout(&ctx);
    int16_t h1 = ctx.nodes[ta].h;
    egui_textarea_set_text(&ctx, ta, "1\n2\n3\n4\n5\n6");
    egui_layout(&ctx);
    int16_t h4 = ctx.nodes[ta].h;
    egui_textarea_set_text(&ctx, ta, "1\n2\n3\n4");
    egui_layout(&ctx);
    int16_t h4_cap = ctx.nodes[ta].h;
    CHECK(h4 > h1);
    CHECK(h4 == h4_cap); /* capped at max_rows=4 */
}

static void test_docview_search_desktop(void)
{
    printf("Testing desktop DocView in-document search & scroll_to_block...\n");
    static GuiDocBlock s_blks[4];
    const char *p0 = "Alpha beta token gamma";
    const char *c1 = "int Token = 1;\nreturn token + 2;";
    const char *m2 = "Paragraph with **TOKEN** inside markdown.";
    const char *p3 = "Tail block far below without match";

    memset(s_blks, 0, sizeof(s_blks));
    s_blks[0].kind = EGUI_DOC_PARAGRAPH;
    s_blks[0].text = p0;
    s_blks[0].text_len = (uint32_t)strlen(p0);
    s_blks[1].kind = EGUI_DOC_CODE;
    s_blks[1].title = "demo.c";
    s_blks[1].title_len = 6u;
    s_blks[1].text = c1;
    s_blks[1].text_len = (uint32_t)strlen(c1);
    s_blks[2].kind = EGUI_DOC_PARAGRAPH;
    s_blks[2].text = m2;
    s_blks[2].text_len = (uint32_t)strlen(m2);
    s_blks[3].kind = EGUI_DOC_PARAGRAPH;
    s_blks[3].text = p3;
    s_blks[3].text_len = (uint32_t)strlen(p3);

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 140), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 640, 140);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 480, 100);
    CHECK(egui_docview_set_blocks(&ctx, dv, s_blks, 4u));
    egui_layout(&ctx);

    CHECK(egui_docview_set_search(&ctx, dv, "token") == 4u);
    CHECK(egui_docview_search_count(&ctx, dv) == 4u);
    CHECK(egui_docview_search_current(&ctx, dv) == 0);
    CHECK(egui_docview_search_next(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 1);
    CHECK(egui_docview_search_next(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 2);
    CHECK(egui_docview_search_next(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 3);
    CHECK(egui_docview_search_next(&ctx, dv)); /* wrap */
    CHECK(egui_docview_search_current(&ctx, dv) == 0);
    CHECK(egui_docview_search_prev(&ctx, dv)); /* wrap backwards */
    CHECK(egui_docview_search_current(&ctx, dv) == 3);

    egui_docview_scroll_to_block(&ctx, dv, 3u);
    CHECK(egui_docview_get_scroll(&ctx, dv) > 0);

    egui_docview_scroll_to_block(&ctx, dv, 0u);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect br;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &br));
    bool found_hl = false;
    for (int16_t y = br.y1; y <= br.y2 && !found_hl; y++) {
        for (int16_t x = br.x1; x <= br.x2; x++) {
            uint32_t px = px_at(x, y);
            uint8_t r = (uint8_t)((px >> 16) & 0xFFu);
            uint8_t g = (uint8_t)((px >> 8) & 0xFFu);
            uint8_t b = (uint8_t)(px & 0xFFu);
            if (r > b + 30u && g > b + 20u) {
                found_hl = true;
                break;
            }
        }
    }
    CHECK(found_hl);

    egui_docview_clear_search(&ctx, dv);
    CHECK(egui_docview_search_count(&ctx, dv) == 0u);
}

static void test_docview_unclosed_backticks_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 240), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 440, 200);

    static char adv[1025];
    memset(adv, '[', 512u);
    memset(adv + 512u, '`', 512u);
    adv[1024] = '\0';

    GuiDocBlock blocks[2];
    memset(blocks, 0, sizeof(blocks));
    blocks[0].kind = EGUI_DOC_PARAGRAPH;
    blocks[0].text = adv;
    blocks[0].text_len = 1024u;
    blocks[1].kind = EGUI_DOC_PARAGRAPH;
    blocks[1].text = "**a ``b` c**";
    blocks[1].text_len = (uint32_t)strlen(blocks[1].text);

    egui_docview_set_blocks(&ctx, dv, blocks, 2u);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect br;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &br));
    CHECK(egui_docview_block_rect(&ctx, dv, 1u, &br));
}

static void test_docview_heading_size_clamp_desktop(void)
{
    static const CssProp props[] = {
        {PROP_WIDTH, UNIT_PCT, {.i16 = 100}},
        {PROP_HEIGHT, UNIT_PCT, {.i16 = 100}},
        {PROP_FONT_SIZE, UNIT_PX, {.i16 = 60}},
    };
    static const CssRule rules[] = {
        {0x0100u, TAG_BOX, 0u, 0x01u, 0, 2},
        {0x0101u, TAG_DOCVIEW, 0u, 0x02u, 2, 1},
    };
    static const GuiStylesheet sheet = {rules, 2u, props};

    GuiCtx ctx;
    egui_init(&ctx, make_hal(640, 240), &sheet);
    egui_set_font(&ctx, &g_font_ui);
#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create(NULL, NULL);
    CHECK(ft != NULL);
    egui_set_font_backend(&ctx, egui_ft_backend(ft));
#endif

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, 0x01u);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0x02u);
    egui_set_size(&ctx, dv, 600, 200);

    GuiDocBlock b;
    memset(&b, 0, sizeof(b));
    b.kind = EGUI_DOC_HEADING;
    b.flags = 1u;
    b.text = "Big H1";
    b.text_len = 6u;

    egui_docview_set_blocks(&ctx, dv, &b, 1u);
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect br;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &br));
#ifdef EGUI_USE_FREETYPE
    /* A 63px heading (never collapsed to 14px via 64 & 0x3F == 0) produces tall block metrics. */
    CHECK((br.y2 - br.y1 + 1) >= 40);
    egui_ft_destroy(ft);
#endif
}

static void test_docview_search_range_bound_desktop(void)
{
    static char big[8192];
    uint32_t pos = 0u;
    for (int i = 0; i < 220 && pos + 32u < sizeof(big); i++) {
        int n = snprintf(big + pos, sizeof(big) - pos, "line %03d alpha beta needle_%03d\n", i, i);
        if (n > 0) pos += (uint32_t)n;
    }

    GuiCtx ctx;
    egui_init(&ctx, make_hal(480, 260), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 440, 220);

    GuiDocBlock b;
    memset(&b, 0, sizeof(b));
    b.kind = EGUI_DOC_CODE;
    b.text = big;
    b.text_len = pos;
    egui_docview_set_blocks(&ctx, dv, &b, 1u);
    egui_layout(&ctx);

    CHECK(egui_docview_set_search(&ctx, dv, "needle_002") == 1u);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect br;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &br));
    bool found_hl = false;
    for (int16_t y = br.y1; y <= br.y2 && y < g_cap_h && !found_hl; y++) {
        for (int16_t x = br.x1; x <= br.x2 && x < g_cap_w; x++) {
            uint32_t px = px_at(x, y);
            uint8_t r = (uint8_t)((px >> 16) & 0xFFu);
            uint8_t g = (uint8_t)((px >> 8) & 0xFFu);
            uint8_t bl = (uint8_t)(px & 0xFFu);
            if (r > bl + 30u && g > bl + 20u) {
                found_hl = true;
                break;
            }
        }
    }
    CHECK(found_hl);
}

static void test_docview_ansi_bold_wrap_desktop(void)
{
    GuiCtx ctx;
    egui_init(&ctx, make_hal(320, 260), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
#ifdef EGUI_USE_FREETYPE
    EguiFtEngine *ft = egui_ft_create(NULL, NULL);
    CHECK(ft != NULL);
    egui_set_font_backend(&ctx, egui_ft_backend(ft));
#endif

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 180, 220);

    static const char *ansi_txt = "\x1b[1mWWWWWWWWWW WWWWWWWWWW\x1b[0m\n"
                                  "second line regular text here";
    GuiDocBlock b;
    memset(&b, 0, sizeof(b));
    b.kind = EGUI_DOC_TOOL_CALL;
    b.text = ansi_txt;
    b.text_len = (uint32_t)strlen(ansi_txt);
    b.flags = 0u;

    egui_docview_set_blocks(&ctx, dv, &b, 1u);
    egui_layout(&ctx);
    GuiRect br0;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &br0));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiRect br1;
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &br1));
    CHECK(br0.y2 == br1.y2);

#ifdef EGUI_USE_FREETYPE
    egui_ft_destroy(ft);
#endif
}

static void test_docview_scroll_anim_fallback_desktop(void)
{
    static char tall_txt[4096];
    uint32_t pos = 0u;
    for (int i = 0; i < 120 && pos + 24u < sizeof(tall_txt); i++) {
        int n = snprintf(tall_txt + pos, sizeof(tall_txt) - pos, "Line %d content\n", i);
        if (n > 0) pos += (uint32_t)n;
    }
    GuiCtx ctx;
    egui_init(&ctx, make_hal(400, 180), &g_pc_light_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, 0u);
    egui_set_size(&ctx, dv, 360, 140);
    egui_docview_set_flags(&ctx, dv, EGUI_DOCVIEW_SMOOTH_SCROLL | EGUI_DOCVIEW_FOLLOW_BOTTOM);

    GuiDocBlock b;
    memset(&b, 0, sizeof(b));
    b.kind = EGUI_DOC_PARAGRAPH;
    b.text = tall_txt;
    b.text_len = pos;
    egui_docview_set_blocks(&ctx, dv, &b, 1u);
    egui_layout(&ctx);

    for (uint16_t i = 0; i < EGUI_MAX_ANIMS; i++) {
        CHECK(egui_anim_start(&ctx, EGUI_NULL_IDX, (uint16_t)(200u + i), 0, 10, 500u,
                              EGUI_EASE_LINEAR, NULL, NULL));
    }
    egui_docview_scroll_to(&ctx, dv, 120);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 120);
}

void run_desktop_ai_tests(void)
{
    test_richtext_code_selection_desktop();
    test_docview_desktop();
    test_docview_inline_md_desktop();
    test_docview_diff_and_table_desktop();
    test_docview_codex_features_desktop();
    test_docview_search_desktop();
    test_docview_unclosed_backticks_desktop();
    test_docview_heading_size_clamp_desktop();
    test_docview_search_range_bound_desktop();
    test_docview_ansi_bold_wrap_desktop();
    test_docview_scroll_anim_fallback_desktop();
    test_palette_and_autocomplete_desktop();
    test_async_worker_stream_desktop();
}
