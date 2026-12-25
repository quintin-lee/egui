#include "test_mcu_common.h"
#include "font_ui.h"
#include "ui_style.h"

static int g_prompt_submits;
static uint8_t g_prompt_last_mods;
static char g_prompt_last_text[64];

static void on_prompt_submit_cb(GuiIdx node, const char *text, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    (void)node;
    g_prompt_submits++;
    g_prompt_last_mods = egui_input_get_mods(ctx);
    snprintf(g_prompt_last_text, sizeof(g_prompt_last_text), "%s", text ? text : "");
}

static void test_key_mods_and_textarea_prompt(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    ctx.user_data = &ctx;
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);

    GuiIdx inp = egui_add_node(&ctx, root, TAG_INPUT, 0);
    egui_set_size(&ctx, inp, 120, 22);
    char in_buf[32] = "abcd";
    CHECK(egui_input_bind(&ctx, inp, in_buf, (uint16_t)sizeof(in_buf), NULL));

    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 160, 48);
    char ta_buf[48] = "hi";
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), NULL));
    egui_layout(&ctx);

    /* TAG_INPUT Shift+Left / Shift+Right / Shift+Home / Shift+End */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 6), (int16_t)(ctx.nodes[inp].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[inp].x + 6), (int16_t)(ctx.nodes[inp].y + 6), false);
    egui_input_key_mod(&ctx, EGUI_KEY_END, EGUI_MOD_NONE, true);
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_SHIFT, true);
    egui_input_key_mod(&ctx, EGUI_KEY_LEFT, EGUI_MOD_SHIFT, true);
    uint16_t s0 = 0u, s1 = 0u;
    CHECK(egui_input_get_selection(&ctx, inp, &s0, &s1) && s0 == 2u && s1 == 4u);
    egui_input_key_mod(&ctx, EGUI_KEY_HOME, EGUI_MOD_SHIFT, true);
    CHECK(egui_input_get_selection(&ctx, inp, &s0, &s1) && s0 == 0u && s1 == 4u);
    egui_input_key(&ctx, EGUI_KEY_RIGHT, true);
    CHECK(!egui_input_get_selection(&ctx, inp, &s0, &s1));
    CHECK(egui_input_get_mods(&ctx) == EGUI_MOD_NONE);

    /* TAG_TEXTAREA EGUI_TEXTAREA_ENTER_SUBMIT vs Shift+Enter vs Ctrl+Enter */
    g_prompt_submits = 0;
    g_prompt_last_mods = 0xFFu;
    g_prompt_last_text[0] = '\0';
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    egui_input_key_mod(&ctx, EGUI_KEY_END, EGUI_MOD_NONE, true);
    egui_textarea_set_on_submit(&ctx, ta, on_prompt_submit_cb);
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_NONE, true);
    CHECK(g_prompt_submits == 1 && g_prompt_last_mods == EGUI_MOD_NONE);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "hi") == 0);

    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_SHIFT, true);
    CHECK(g_prompt_submits == 1);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "hi\n") == 0);
    egui_input_text(&ctx, "you");

    egui_textarea_set_flags(&ctx, ta, 0u);
    egui_input_key_mod(&ctx, EGUI_KEY_ENTER, EGUI_MOD_CTRL, true);
    CHECK(g_prompt_submits == 2 && g_prompt_last_mods == EGUI_MOD_CTRL);
    CHECK(strcmp(g_prompt_last_text, "hi\nyou") == 0);
    CHECK(egui_input_get_mods(&ctx) == EGUI_MOD_NONE);

    /* TAG_TEXTAREA Shift+Left / Shift+Home / Shift+Down selection */
    egui_input_key_mod(&ctx, EGUI_KEY_HOME, EGUI_MOD_SHIFT, true);
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s0 == 3u && s1 == 6u);
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    egui_input_key_mod(&ctx, EGUI_KEY_DOWN, EGUI_MOD_SHIFT, true);
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s0 == 0u && s1 == 3u);

    /* Read-only streaming append + follow_bottom behavior */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    egui_textarea_set_text(&ctx, ta, "L1\r\nL2\nL3\nL4");
    egui_textarea_scroll_to_bottom(&ctx, ta);
    CHECK(egui_textarea_is_at_bottom(&ctx, ta));
    CHECK(egui_textarea_append(&ctx, ta, "\r\nL5\nL6\nL7\nL8", true));
    CHECK(egui_textarea_is_at_bottom(&ctx, ta));
    CHECK(strchr(egui_textarea_get_text(&ctx, ta), '\r') == NULL);

    egui_textarea_set_scroll(&ctx, ta, 0);
    CHECK(!egui_textarea_is_at_bottom(&ctx, ta));
    CHECK(egui_textarea_append(&ctx, ta, "\nL9", true));
    CHECK(egui_textarea_get_scroll(&ctx, ta) == 0);
    /* UTF-8 capacity boundary: never split multi-byte char (3-byte CJK) */
    egui_textarea_set_text(&ctx, ta, "123456789012345678901234567890123456789012345");
    CHECK(!egui_textarea_append(&ctx, ta, "\xE4\xB8\xAD", false));
}

static int g_ta_undo_changes;

static void on_ta_undo_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_ta_undo_changes++;
}

static void test_textarea_undo_redo(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, CAP_W, CAP_H);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 200, 60);

    char buf[512] = "init";
    CHECK(egui_textarea_bind(&ctx, ta, buf, (uint16_t)sizeof(buf), NULL));
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));
    g_ta_undo_changes = 0;
    egui_textarea_set_on_change(&ctx, ta, on_ta_undo_change);
    egui_layout(&ctx);

    /* Focus and place caret at end */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    egui_input_key(&ctx, EGUI_KEY_END, true);

    /* Multi-step edits: text, Enter, Backspace, Delete */
    egui_input_text(&ctx, "a");
    egui_input_text(&ctx, "b");
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    egui_input_text(&ctx, "c");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_textarea_set_caret(&ctx, ta, 0u);
    egui_input_key(&ctx, EGUI_KEY_DELETE, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "nitab\n") == 0);
    CHECK(egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));

    int chg_before = g_ta_undo_changes;
    CHECK(egui_textarea_undo(&ctx, ta));
    CHECK(g_ta_undo_changes == chg_before + 1);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "initab\n") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 0u);
    CHECK(egui_textarea_can_redo(&ctx, ta));

    CHECK(egui_textarea_undo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "initab\nc") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 8u);
    CHECK(egui_textarea_undo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "initab\n") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 7u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 6u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "inita") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 5u);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "init") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 4u);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_undo(&ctx, ta));

    /* Redo three steps then branch with a new edit */
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "inita") == 0);
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "initab") == 0);
    CHECK(egui_textarea_redo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "initab\n") == 0);
    CHECK(egui_textarea_can_redo(&ctx, ta));
    egui_input_text(&ctx, "X");
    CHECK(!egui_textarea_can_redo(&ctx, ta));
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "initab\nX") == 0);

    /* Selection replacement as single atomic op restoring selection on undo */
    egui_textarea_set_text(&ctx, ta, "hello world");
    CHECK(!egui_textarea_can_undo(&ctx, ta));
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    for (int i = 0; i < 5; i++)
        egui_input_key_mod(&ctx, EGUI_KEY_RIGHT, EGUI_MOD_SHIFT, true);
    egui_input_text(&ctx, "HI");
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "HI world") == 0);
    CHECK(egui_textarea_undo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "hello world") == 0);
    uint16_t s0 = 0u, s1 = 0u;
    CHECK(egui_textarea_get_selection(&ctx, ta, &s0, &s1) && s0 == 0u && s1 == 5u);
    CHECK(egui_textarea_redo(&ctx, ta) &&
          strcmp(egui_textarea_get_text(&ctx, ta), "HI world") == 0);
    CHECK(!egui_textarea_get_selection(&ctx, ta, &s0, &s1) &&
          egui_textarea_get_caret(&ctx, ta) == 2u);

    /* Multi-byte UTF-8 undo / redo */
    egui_textarea_set_text(&ctx, ta, "");
    egui_input_text(&ctx, "\xE4\xB8\xAD\xE6\x96\x87");
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "\xE4\xB8\xAD") == 0);
    CHECK(egui_textarea_undo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "\xE4\xB8\xAD"
                                                                                   "\xE6\x96"
                                                                                   "\x87") == 0);
    CHECK(egui_textarea_redo(&ctx, ta) && strcmp(egui_textarea_get_text(&ctx, ta), "\xE4\xB8"
                                                                                   "\xAD") == 0);

    /* Readonly blocks undo/redo and append resets history */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_READONLY);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_undo(&ctx, ta));
    CHECK(egui_textarea_append(&ctx, ta, "!", false));
    egui_textarea_set_flags(&ctx, ta, 0u);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));

    /* Ring eviction keeps newest EGUI_TEXTAREA_UNDO_MAX entries */
    egui_textarea_set_text(&ctx, ta, "");
    for (int i = 0; i < EGUI_TEXTAREA_UNDO_MAX + 4; i++) {
        char ch[2];
        ch[0] = (char)('a' + (i % 26));
        ch[1] = '\0';
        egui_input_text(&ctx, ch);
    }
    int undone = 0;
    while (egui_textarea_undo(&ctx, ta))
        undone++;
    CHECK(undone == EGUI_TEXTAREA_UNDO_MAX);
    CHECK(strcmp(egui_textarea_get_text(&ctx, ta), "abcd") == 0);

    /* Oversized edit > EGUI_TEXTAREA_UNDO_BYTES clears history without corrupting later edits */
    char big[300];
    for (int i = 0; i < 280; i++)
        big[i] = 'x';
    big[280] = '\0';
    egui_textarea_set_text(&ctx, ta, "");
    egui_input_text(&ctx, "ok");
    egui_input_text(&ctx, big);
    CHECK(strlen(egui_textarea_get_text(&ctx, ta)) == 282u);
    CHECK(!egui_textarea_can_undo(&ctx, ta));
    egui_input_text(&ctx, "!");
    CHECK(egui_textarea_can_undo(&ctx, ta));
    CHECK(egui_textarea_undo(&ctx, ta) && strlen(egui_textarea_get_text(&ctx, ta)) == 282u);

    /* Monospace flag + line-height bitmask safety + clear_history */
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_MONO);
    CHECK((egui_textarea_get_flags(&ctx, ta) & EGUI_TEXTAREA_MONO) != 0u);
    CHECK(egui_font_line_height(&ctx, (uint8_t)(14u | EGUI_FONT_MONO)) ==
          egui_font_line_height(&ctx, 14u));
    egui_textarea_clear_history(&ctx, ta);
    CHECK(!egui_textarea_can_undo(&ctx, ta) && !egui_textarea_can_redo(&ctx, ta));
}

static void test_richtext_code_and_selection(void)
{
    static const GuiRichSpan plain_sp[1] = {{"foo", 0u, 0u, 0u}};
    static const GuiRichSpan code_sp[1] = {{"foo", 0u, EGUI_RICH_CODE, 0u}};
    static const GuiRichSpan rich_spans[4] = {{"Hi ", 0u, 0u, 0u},
                                              {"code", 0u, EGUI_RICH_CODE, 0u},
                                              {" 中文 ", 0u, EGUI_RICH_STRIKE, 0u},
                                              {"Link", 0u, EGUI_RICH_LINK | EGUI_RICH_NEWLINE, 9u}};
    static const GuiRichSpan prefix_spans[2] = {{"Hi ", 0u, 0u, 0u},
                                                {"code", 0u, EGUI_RICH_CODE, 0u}};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx rt_a = egui_add_node(&ctx, root, TAG_RICHTEXT, 0);
    GuiIdx rt_b = egui_add_node(&ctx, root, TAG_RICHTEXT, 0);
    CHECK(egui_richtext_set_spans(&ctx, rt_a, plain_sp, 1u));
    CHECK(egui_richtext_set_spans(&ctx, rt_b, code_sp, 1u));
    int16_t pw = 0, ph = 0, cw = 0, ch = 0;
    egui_measure(&ctx, rt_a, &pw, &ph);
    egui_measure(&ctx, rt_b, &cw, &ch);
    CHECK(pw > 0 && cw == pw + 6 && ch == ph);

    /* Measure "Hi code" width to drive exact drag coordinates */
    CHECK(egui_richtext_set_spans(&ctx, rt_b, prefix_spans, 2u));
    int16_t pref_w = 0, pref_h = 0;
    egui_measure(&ctx, rt_b, &pref_w, &pref_h);
    CHECK(pref_w > 0 && pref_h > 0);

    egui_remove_node(&ctx, rt_a);
    egui_remove_node(&ctx, rt_b);

    GuiIdx rt = egui_add_node(&ctx, root, TAG_RICHTEXT, CLS_CARD);
    egui_set_size(&ctx, rt, 220, 72);
    CHECK(egui_richtext_set_spans(&ctx, rt, rich_spans, 4u));
    g_mcu_rt_links = 0;
    egui_richtext_set_on_link(&ctx, rt, on_mcu_rt_link);
    egui_layout(&ctx);

    CssComputed st;
    egui_resolve_style(&ctx, &ctx.nodes[rt], &st);
    int16_t inset = (int16_t)(st.pad + st.border_w);
    int16_t sx = (int16_t)(ctx.nodes[rt].x + inset);
    int16_t sy = (int16_t)(ctx.nodes[rt].y + inset);

    /* Render code pill + strikethrough */
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor card_bg = px(ctx.nodes[rt].x + 2, ctx.nodes[rt].y + 2);
    bool painted = false;
    for (int16_t y = sy; y < sy + 14 && !painted; y++) {
        for (int16_t x = sx; x < sx + pref_w; x++) {
            if (px(x, y) != card_bg) {
                painted = true;
                break;
            }
        }
    }
    CHECK(painted);

    /* Default flags==0: drag does not create selection, link click fires normally */
    CHECK(egui_richtext_get_flags(&ctx, rt) == 0u);
    int16_t lx = -1, ly = -1;
    for (int16_t y = ctx.nodes[rt].y; y < ctx.nodes[rt].y + ctx.nodes[rt].h && lx < 0; y += 2) {
        for (int16_t x = ctx.nodes[rt].x; x < ctx.nodes[rt].x + ctx.nodes[rt].w; x += 2) {
            if (egui_richtext_hit_link(&ctx, rt, x, y) == 9) {
                lx = x;
                ly = y;
                break;
            }
        }
    }
    CHECK(lx >= 0);
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), false);
    uint32_t sa = 0u, sb = 0u;
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 1 && g_mcu_rt_link_id == 9u);

    /* Selectable: mouse drag across "Hi code", copy selection, suppress link click on drag */
    egui_richtext_set_flags(&ctx, rt, EGUI_RICHTEXT_SELECTABLE);
    CHECK(egui_richtext_get_flags(&ctx, rt) == EGUI_RICHTEXT_SELECTABLE);
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, (int16_t)(sx + pref_w), (int16_t)(sy + 4), false);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(sa == 0u && sb == 7u);
    char copy_buf[64];
    CHECK(egui_richtext_copy_selection(&ctx, rt, copy_buf, (uint16_t)sizeof(copy_buf)) == 7u);
    CHECK(strcmp(copy_buf, "Hi code") == 0);

    /* Drag ending on link suppresses on_link; plain tap on link fires on_link */
    egui_input_touch(&ctx, sx, (int16_t)(sy + 4), true);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 1);
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, lx, ly, false);
    CHECK(g_mcu_rt_links == 2 && g_mcu_rt_link_id == 9u);

    /* Ctrl+A selects all including EGUI_RICH_NEWLINE as '\n', Escape clears */
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    static const char k_expected[] = "Hi code \xE4\xB8\xAD\xE6\x96\x87 \nLink";
    CHECK(sa == 0u && sb == (uint32_t)sizeof(k_expected) - 1u);
    CHECK(egui_richtext_copy_selection(&ctx, rt, copy_buf, (uint16_t)sizeof(copy_buf)) ==
          (uint16_t)(sizeof(k_expected) - 1u));
    CHECK(strcmp(copy_buf, k_expected) == 0);

    /* Small buffer UTF-8 safe truncation: cap=11 leaves room for 10 bytes, splitting "中" */
    char small_buf[11];
    CHECK(egui_richtext_copy_selection(&ctx, rt, small_buf, (uint16_t)sizeof(small_buf)) == 8u);
    CHECK(strcmp(small_buf, "Hi code ") == 0);

    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));

    /* set_selection clamps to total, clear_selection resets, set_spans clears sel keeping flags */
    egui_richtext_set_selection(&ctx, rt, 3u, 9999u);
    CHECK(egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(sa == 3u && sb == (uint32_t)sizeof(k_expected) - 1u);
    egui_richtext_clear_selection(&ctx, rt);
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));

    egui_richtext_set_selection(&ctx, rt, 0u, 5u);
    CHECK(egui_richtext_set_spans(&ctx, rt, rich_spans, 4u));
    CHECK(!egui_richtext_get_selection(&ctx, rt, &sa, &sb));
    CHECK(egui_richtext_get_flags(&ctx, rt) == EGUI_RICHTEXT_SELECTABLE);
}

static int g_mcu_dv_copy_cnt = 0;
static uint32_t g_mcu_dv_copy_idx = 0u;
static uint32_t g_mcu_dv_copy_len = 0u;
static char g_mcu_dv_copy_buf[160];
static int g_mcu_dv_toggle_cnt = 0;
static uint32_t g_mcu_dv_toggle_idx = 0u;
static bool g_mcu_dv_toggle_state = false;

static void on_mcu_dv_copy(GuiIdx node, uint32_t block_idx, const char *code, uint32_t len,
                           void *user)
{
    (void)node;
    (void)user;
    g_mcu_dv_copy_cnt++;
    g_mcu_dv_copy_idx = block_idx;
    g_mcu_dv_copy_len = len;
    uint32_t n = (len < (uint32_t)(sizeof(g_mcu_dv_copy_buf) - 1u))
                     ? len
                     : (uint32_t)(sizeof(g_mcu_dv_copy_buf) - 1u);
    if (code && n > 0u) memcpy(g_mcu_dv_copy_buf, code, n);
    g_mcu_dv_copy_buf[n] = '\0';
}

static void on_mcu_dv_toggle(GuiIdx node, uint32_t block_idx, bool collapsed, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dv_toggle_cnt++;
    g_mcu_dv_toggle_idx = block_idx;
    g_mcu_dv_toggle_state = collapsed;
}

static int g_mcu_dv_link_cnt = 0;
static uint32_t g_mcu_dv_link_blk = 0u;
static char g_mcu_dv_link_url[128];
static char g_mcu_dv_link_lbl[64];

static void on_mcu_dv_link(GuiIdx node, uint32_t block_idx, const char *url, uint32_t url_len,
                           const char *label, uint32_t label_len, void *user)
{
    (void)node;
    (void)user;
    g_mcu_dv_link_cnt++;
    g_mcu_dv_link_blk = block_idx;
    uint32_t un = (url_len < (uint32_t)(sizeof(g_mcu_dv_link_url) - 1u))
                      ? url_len
                      : (uint32_t)(sizeof(g_mcu_dv_link_url) - 1u);
    uint32_t ln = (label_len < (uint32_t)(sizeof(g_mcu_dv_link_lbl) - 1u))
                      ? label_len
                      : (uint32_t)(sizeof(g_mcu_dv_link_lbl) - 1u);
    if (url && un > 0u) memcpy(g_mcu_dv_link_url, url, un);
    g_mcu_dv_link_url[un] = '\0';
    if (label && ln > 0u) memcpy(g_mcu_dv_link_lbl, label, ln);
    g_mcu_dv_link_lbl[ln] = '\0';
}

static void test_docview_and_markdown_mcu(void)
{
    static const GuiDocBlock k_blocks[7] = {
        {EGUI_DOC_HEADING, 0u, 1u, (const char *)0, 0u, 0u, "Session Title", 13u, 1u, NULL, NULL},
        {EGUI_DOC_PARAGRAPH, 0u, EGUI_DOC_ROLE_USER, "User", 4u, 0u, "Summarize diff", 14u, 2u,
         NULL, NULL},
        {EGUI_DOC_TOOL_CALL, 0u, EGUI_DOC_COLLAPSED | EGUI_DOC_STATUS_OK, "read_file", 9u, 0u,
         "src/egui_docview.c lines 1-40\nok", 32u, 3u, NULL, NULL},
        {EGUI_DOC_CODE, 0u, 0u, "c", 1u, 0u, "int x = 1;\nreturn x;", 20u, 4u, NULL, NULL},
        {EGUI_DOC_QUOTE, 0u, 0u, (const char *)0, 0u, 0u, "Zero malloc inside src/", 23u, 5u, NULL,
         NULL},
        {EGUI_DOC_LIST_ITEM, 0u, 0u, "1.", 2u, 0u, "First item in stream", 20u, 6u, NULL, NULL},
        {EGUI_DOC_DIVIDER, 0u, 0u, (const char *)0, 0u, 0u, (const char *)0, 0u, 7u, NULL, NULL}};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 300, 180);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 7u));
    g_mcu_dv_copy_cnt = 0;
    g_mcu_dv_toggle_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_mcu_dv_copy);
    egui_docview_set_on_toggle_block(&ctx, dv, on_mcu_dv_toggle);
    egui_layout(&ctx);

    GuiRect body = {0, 0, 0, 0};
    int32_t max_s = 0, total_h = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_h));
    CHECK(total_h > 100 && max_s > 0);
    /* Initial set_blocks pins to bottom when FOLLOW_BOTTOM is enabled */
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    CHECK(egui_docview_get_scroll(&ctx, dv) == max_s);

    /* Scroll to top, verify tool call toggle expands height & invokes callback */
    egui_docview_set_scroll(&ctx, dv, 0);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    CHECK(egui_docview_is_block_collapsed(&ctx, dv, 2u));

    GuiRect tool_r = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &tool_r));
    int16_t tx = (int16_t)(tool_r.x1 + 12);
    int16_t ty = (int16_t)(tool_r.y1 + 6);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    CHECK(g_mcu_dv_toggle_cnt == 1 && g_mcu_dv_toggle_idx == 2u && !g_mcu_dv_toggle_state);
    CHECK(!egui_docview_is_block_collapsed(&ctx, dv, 2u));

    int32_t total_expanded = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_expanded));
    CHECK(total_expanded > total_h);

    /* Click again to collapse back */
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &tool_r));
    ty = (int16_t)(tool_r.y1 + 6);
    egui_input_touch(&ctx, tx, ty, true);
    egui_input_touch(&ctx, tx, ty, false);
    CHECK(g_mcu_dv_toggle_cnt == 2 && g_mcu_dv_toggle_state);
    int32_t total_recollapsed = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &max_s, &total_recollapsed));
    CHECK(total_recollapsed == total_h);

    /* Code block Copy button click triggers on_copy_code with exact slice */
    GuiRect copy_r = {0, 0, 0, 0};
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 3u, &copy_r));
    int16_t cx = (int16_t)((copy_r.x1 + copy_r.x2) / 2);
    int16_t cy = (int16_t)((copy_r.y1 + copy_r.y2) / 2);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(g_mcu_dv_copy_cnt == 1 && g_mcu_dv_copy_idx == 3u && g_mcu_dv_copy_len == 20u);
    CHECK(strcmp(g_mcu_dv_copy_buf, "int x = 1;\nreturn x;") == 0);

    /* Render frame cleanly across all block types */
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Cross-block selection + UTF-8 safe truncation + Ctrl+A / Escape */
    egui_docview_set_selection(&ctx, dv, 0u, 8u, 1u, 9u);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 0u && so == 8u && eb == 1u && eo == 9u);
    char copied[128];
    uint32_t ncopy = egui_docview_copy_selection(&ctx, dv, copied, (uint32_t)sizeof(copied));
    CHECK(ncopy == 15u);
    CHECK(strcmp(copied, "Title\nSummarize") == 0);

    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 0u && so == 0u && eb == 6u);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

    /* UTF-8 boundary-safe copy check */
    static const GuiDocBlock k_utf8[1] = {{EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u,
                                           "A\xE4\xB8\xAD"
                                           "B",
                                           5u, 1u, NULL, NULL}};
    CHECK(egui_docview_set_blocks(&ctx, dv, k_utf8, 1u));
    egui_docview_set_selection(&ctx, dv, 0u, 0u, 0u, 5u);
    char utf8_out[4]; /* room for 3 bytes + NUL -> must copy only 'A' (1 byte), not split '中' */
    CHECK(egui_docview_copy_selection(&ctx, dv, utf8_out, (uint32_t)sizeof(utf8_out)) == 1u);
    CHECK(strcmp(utf8_out, "A") == 0);

    /* Large virtualized document (> 40000px total_h) + auto-stick-to-bottom pause/resume */
    static const char k_big_line[] = "Streaming message line 1\nStreaming message line "
                                     "2\nStreaming message line 3";
    static GuiDocBlock k_big[2000];
    for (uint32_t i = 0u; i < 2000u; i++) {
        k_big[i].kind = (i % 10u == 0u) ? EGUI_DOC_HEADING : EGUI_DOC_PARAGRAPH;
        k_big[i].action_count = 0u;
        k_big[i].flags = (i % 10u == 0u) ? 2u : 0u;
        k_big[i].title = (const char *)0;
        k_big[i].title_len = 0u;
        k_big[i]._pad = 0u;
        k_big[i].text = k_big_line;
        k_big[i].text_len = (uint32_t)(sizeof(k_big_line) - 1u);
        k_big[i].id = i;
    }
    CHECK(egui_docview_set_blocks(&ctx, dv, k_big, 1900u));
    int32_t big_h = 0, big_max = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &big_max, &big_h));
    CHECK(big_h > 40000 && big_max > 38000);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    CHECK(egui_docview_get_scroll(&ctx, dv) == big_max);

    /* Growing while at bottom auto-follows */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_big, 1950u));
    int32_t big_max2 = 0;
    CHECK(egui_docview_viewport(&ctx, dv, &body, &big_max2, &big_h));
    CHECK(big_max2 > big_max);
    CHECK(egui_docview_get_scroll(&ctx, dv) == big_max2);

    /* User scrolls up -> auto-follow pauses even on notify_changed(true) */
    egui_docview_set_scroll(&ctx, dv, 10000);
    CHECK(!egui_docview_is_at_bottom(&ctx, dv));
    k_big[1950].text = "Appended chunk";
    k_big[1950].text_len = 14u;
    egui_docview_set_blocks(&ctx, dv, k_big, 1960u);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 10000);

    /* scroll_to_bottom resumes stickiness, notify_changed follows again */
    egui_docview_scroll_to_bottom(&ctx, dv);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    GuiRect last_r = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 1959u, &last_r));
    CHECK(last_r.y2 <= body.y2);
    k_big[1959].text = "Expanded line 1\nExpanded line 2\nExpanded line 3\nExpanded line 4";
    k_big[1959].text_len = 0u;
    int32_t prev_s = egui_docview_get_scroll(&ctx, dv);
    egui_docview_notify_changed(&ctx, dv, true);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));
    CHECK(egui_docview_get_scroll(&ctx, dv) > prev_s);
    egui_render_frame(&ctx, g_tile_ptrs);

    /* Keyboard scroll navigation */
    egui_input_key(&ctx, EGUI_KEY_HOME, true);
    CHECK(egui_docview_get_scroll(&ctx, dv) == 0);
    egui_input_key(&ctx, EGUI_KEY_PAGE_DOWN, true);
    CHECK(egui_docview_get_scroll(&ctx, dv) > 0);
    egui_input_key(&ctx, EGUI_KEY_END, true);
    CHECK(egui_docview_is_at_bottom(&ctx, dv));

    /* Zero-malloc incremental Markdown parser (closed + unclosed streaming fence) */
    static const char k_md[] = "# Heading One\n"
                               "## Heading Two\n"
                               "\n"
                               "First line\n"
                               "second line\n"
                               "\n"
                               "> Quoted text\n"
                               "- Bullet item\n"
                               "2. Ordered item\n"
                               "---\n"
                               "```python\n"
                               "print('ok')\n"
                               "```\n"
                               "```c\n"
                               "streaming_half_line";
    GuiDocBlock md_blocks[16];
    uint32_t md_n = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), md_blocks, 16u);
    CHECK(md_n == 9u);
    CHECK(md_blocks[0].kind == EGUI_DOC_HEADING &&
          (md_blocks[0].flags & EGUI_DOC_HEADING_MASK) == 1u);
    CHECK(md_blocks[0].text_len == 11u && strncmp(md_blocks[0].text, "Heading One", 11u) == 0);
    CHECK(md_blocks[1].kind == EGUI_DOC_HEADING &&
          (md_blocks[1].flags & EGUI_DOC_HEADING_MASK) == 2u);
    CHECK(md_blocks[2].kind == EGUI_DOC_PARAGRAPH && md_blocks[2].text_len == 22u &&
          strncmp(md_blocks[2].text, "First line\nsecond line", 22u) == 0);
    CHECK(md_blocks[3].kind == EGUI_DOC_QUOTE && md_blocks[3].text_len == 11u &&
          strncmp(md_blocks[3].text, "Quoted text", 11u) == 0);
    CHECK(md_blocks[4].kind == EGUI_DOC_LIST_ITEM && md_blocks[4].title_len == 0u &&
          strncmp(md_blocks[4].text, "Bullet item", 11u) == 0);
    CHECK(md_blocks[5].kind == EGUI_DOC_LIST_ITEM && md_blocks[5].title_len == 2u &&
          strncmp(md_blocks[5].title, "2.", 2u) == 0 &&
          strncmp(md_blocks[5].text, "Ordered item", 12u) == 0);
    CHECK(md_blocks[6].kind == EGUI_DOC_DIVIDER);
    CHECK(md_blocks[7].kind == EGUI_DOC_CODE && md_blocks[7].title_len == 6u &&
          strncmp(md_blocks[7].title, "python", 6u) == 0 && md_blocks[7].text_len == 11u &&
          strncmp(md_blocks[7].text, "print('ok')", 11u) == 0);
    CHECK(md_blocks[8].kind == EGUI_DOC_CODE && md_blocks[8].title_len == 1u &&
          strncmp(md_blocks[8].title, "c", 1u) == 0 && md_blocks[8].text_len == 19u &&
          strncmp(md_blocks[8].text, "streaming_half_line", 19u) == 0);
}

static void test_docview_inline_markdown_mcu(void)
{
    static const char k_rich[] = "**bold** *italic* ***both*** `code_pill` ~~strike~~ "
                                 "[eGUI](https://egui.dev/a_(b)) \\*escaped\\* snake_case_var";
    static const GuiDocBlock k_blocks[6] = {
        {EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, k_rich,
         (uint32_t)(sizeof(k_rich) - 1u), 1u, NULL, NULL},
        {EGUI_DOC_PARAGRAPH, 0u, EGUI_DOC_PLAIN_TEXT, (const char *)0, 0u, 0u, "**raw**", 0u, 2u,
         NULL, NULL},
        {EGUI_DOC_PARAGRAPH, 0u, 0u, (const char *)0, 0u, 0u, "Streaming **open and `code", 0u, 3u,
         NULL, NULL},
        {EGUI_DOC_HEADING, 0u, 2u, (const char *)0, 0u, 0u, "Title `fn()` **now**", 0u, 4u, NULL,
         NULL},
        {EGUI_DOC_QUOTE, 0u, 0u, (const char *)0, 0u, 0u, "Quoted ~~old~~ *new*", 0u, 5u, NULL,
         NULL},
        {EGUI_DOC_LIST_ITEM, 0u, 0u, (const char *)0, 0u, 0u, "Item [doc](https://egui.dev)", 0u,
         6u, NULL, NULL}};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 300, 210);

    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 1u));
    g_mcu_dv_link_cnt = 0;
    egui_docview_set_on_link_click(&ctx, dv, on_mcu_dv_link);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);

    /* Ctrl+A + copy strips Markdown syntax and unescapes backslash punctuation */
    egui_input_focus_next(&ctx);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    char out[256];
    uint32_t copied = egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out));
    CHECK(copied > 0u);
    CHECK(strcmp(out, "bold italic both code_pill strike eGUI *escaped* snake_case_var") == 0);
    egui_docview_clear_selection(&ctx, dv);

    /* Find and click link across block 0; drag across same point must select without link click */
    GuiRect r0 = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 0u, &r0));
    bool clicked_link = false;
    int16_t lx = 0, ly = 0;
    for (int16_t y = (int16_t)(r0.y1 + 2); y <= r0.y2 && !clicked_link; y = (int16_t)(y + 6)) {
        for (int16_t x = r0.x1; x <= r0.x2 && !clicked_link; x = (int16_t)(x + 4)) {
            g_mcu_dv_link_cnt = 0;
            egui_input_touch(&ctx, x, y, true);
            egui_input_touch(&ctx, x, y, false);
            if (g_mcu_dv_link_cnt == 1) {
                clicked_link = true;
                lx = x;
                ly = y;
            }
        }
    }
    CHECK(clicked_link);
    CHECK(g_mcu_dv_link_blk == 0u);
    CHECK(strcmp(g_mcu_dv_link_url, "https://egui.dev/a_(b)") == 0);
    CHECK(strcmp(g_mcu_dv_link_lbl, "eGUI") == 0);

    g_mcu_dv_link_cnt = 0;
    egui_input_touch(&ctx, lx, ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, true);
    egui_input_touch(&ctx, (int16_t)(lx + 24), ly, false);
    CHECK(g_mcu_dv_link_cnt == 0);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));

    /* All 6 blocks (plain override, unclosed streaming, heading, quote, list) render & copy */
    CHECK(egui_docview_set_blocks(&ctx, dv, k_blocks, 6u));
    egui_layout(&ctx);
    egui_render_frame(&ctx, g_tile_ptrs);

    egui_docview_set_selection(&ctx, dv, 1u, 0u, 1u, 7u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) == 7u);
    CHECK(strcmp(out, "**raw**") == 0);

    egui_docview_set_selection(&ctx, dv, 2u, 0u, 2u, 26u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) == 26u);
    CHECK(strcmp(out, "Streaming **open and `code") == 0);

    egui_docview_set_selection(&ctx, dv, 3u, 0u, 5u, 28u);
    CHECK(egui_docview_copy_selection(&ctx, dv, out, (uint32_t)sizeof(out)) > 0u);
    CHECK(strcmp(out, "Title fn() now\nQuoted old new\nItem doc") == 0);
}

static void test_docview_diff_and_table_mcu(void)
{
    static const char k_md[] = "Before table\n"
                               "| Feature | Align | Bytes |\n"
                               "| :--- | :---: | ---: |\n"
                               "| Diff | mid | 0 |\n"
                               "| Table | right | 86 |\n"
                               "\n"
                               "```diff\n"
                               "--- a/src/foo.c\n"
                               "+++ b/src/foo.c\n"
                               "@@ -10,2 +10,3 @@\n"
                               " int a = 1;\n"
                               "-int b = 2;\n"
                               "+int b = 3;\n"
                               "+int c = 4;\n"
                               "```\n"
                               "```patch custom.h\n"
                               "-old\n"
                               "+new\n"
                               "```\n"
                               "```diff\n"
                               "@@ -1 +1 @@\n"
                               "+stream_line";
    GuiDocBlock md_blocks[8];
    uint32_t n = egui_md_parse_blocks(k_md, (uint32_t)(sizeof(k_md) - 1u), md_blocks, 8u);
    CHECK(n == 5u);
    CHECK(md_blocks[0].kind == EGUI_DOC_PARAGRAPH && md_blocks[0].text_len == 12u &&
          strncmp(md_blocks[0].text, "Before table", 12u) == 0);
    CHECK(md_blocks[1].kind == EGUI_DOC_TABLE);
    CHECK(md_blocks[2].kind == EGUI_DOC_DIFF && md_blocks[2].title_len == 9u &&
          strncmp(md_blocks[2].title, "src/foo.c", 9u) == 0);
    CHECK(md_blocks[3].kind == EGUI_DOC_DIFF && md_blocks[3].title_len == 8u &&
          strncmp(md_blocks[3].title, "custom.h", 8u) == 0);
    CHECK(md_blocks[4].kind == EGUI_DOC_DIFF && md_blocks[4].title_len == 4u &&
          strncmp(md_blocks[4].title, "diff", 4u) == 0);

    /* Streaming header-only table stays paragraph until separator row arrives */
    static const char k_half_tbl[] = "| Col A | Col B |";
    GuiDocBlock half_blk[4];
    uint32_t hn =
        egui_md_parse_blocks(k_half_tbl, (uint32_t)(sizeof(k_half_tbl) - 1u), half_blk, 4u);
    CHECK(hn == 1u && half_blk[0].kind == EGUI_DOC_PARAGRAPH);

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 300, 220);

    CHECK(egui_docview_set_blocks(&ctx, dv, md_blocks, n));
    g_mcu_dv_copy_cnt = 0;
    egui_docview_set_on_copy_code(&ctx, dv, on_mcu_dv_copy);
    egui_layout(&ctx);
    egui_docview_set_scroll(&ctx, dv, 0);

    GuiRect copy_r = {0, 0, 0, 0};
    CHECK(!egui_docview_copy_btn_rect(&ctx, dv, 1u, &copy_r));
    CHECK(egui_docview_copy_btn_rect(&ctx, dv, 2u, &copy_r));

    int16_t cx = (int16_t)((copy_r.x1 + copy_r.x2) / 2);
    int16_t cy = (int16_t)((copy_r.y1 + copy_r.y2) / 2);
    egui_input_touch(&ctx, cx, cy, true);
    egui_input_touch(&ctx, cx, cy, false);
    CHECK(g_mcu_dv_copy_cnt == 1 && g_mcu_dv_copy_idx == 2u);
    CHECK(g_mcu_dv_copy_len == md_blocks[2].text_len);
    CHECK(strncmp(g_mcu_dv_copy_buf, md_blocks[2].text, md_blocks[2].text_len) == 0);

    egui_render_frame(&ctx, g_tile_ptrs);

    /* Ctrl+A copies across paragraph, table, and diff blocks */
    egui_input_focus_next(&ctx);
    egui_input_key(&ctx, EGUI_KEY_SELECT_ALL, true);
    char all_out[512];
    CHECK(egui_docview_copy_selection(&ctx, dv, all_out, (uint32_t)sizeof(all_out)) > 40u);
    CHECK(strstr(all_out, "Feature") != NULL);
    CHECK(strstr(all_out, "+int b = 3;") != NULL);

    /* Drag selection inside table row */
    GuiRect tbl_r = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 1u, &tbl_r));
    egui_docview_clear_selection(&ctx, dv);
    egui_input_touch(&ctx, (int16_t)(tbl_r.x1 + 4), (int16_t)(tbl_r.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(tbl_r.x1 + 64), (int16_t)(tbl_r.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(tbl_r.x1 + 64), (int16_t)(tbl_r.y1 + 6), false);
    uint32_t sb = 0u, so = 0u, eb = 0u, eo = 0u;
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 1u && eb == 1u);
    char cell_out[64];
    CHECK(egui_docview_copy_selection(&ctx, dv, cell_out, (uint32_t)sizeof(cell_out)) > 0u);

    /* Drag selection inside diff body */
    GuiRect diff_r = {0, 0, 0, 0};
    CHECK(egui_docview_block_rect(&ctx, dv, 2u, &diff_r));
    int16_t diff_body_y = (int16_t)(copy_r.y2 + 6);
    egui_docview_clear_selection(&ctx, dv);
    egui_input_touch(&ctx, (int16_t)(diff_r.x1 + 10), diff_body_y, true);
    egui_input_touch(&ctx, (int16_t)(diff_r.x1 + 120), diff_body_y, true);
    egui_input_touch(&ctx, (int16_t)(diff_r.x1 + 120), diff_body_y, false);
    CHECK(egui_docview_get_selection(&ctx, dv, &sb, &so, &eb, &eo));
    CHECK(sb == 2u && eb == 2u);
    CHECK(egui_docview_copy_selection(&ctx, dv, cell_out, (uint32_t)sizeof(cell_out)) > 0u);
}

static int g_mcu_cp_sel_cnt;
static uint16_t g_mcu_cp_last_idx;
static uint32_t g_mcu_cp_last_id;
static int g_mcu_cp_close_cnt;

static void on_mcu_cp_select(uint16_t item_idx, uint32_t id, void *user)
{
    (void)user;
    g_mcu_cp_sel_cnt++;
    g_mcu_cp_last_idx = item_idx;
    g_mcu_cp_last_id = id;
}

static void on_mcu_cp_close(void *user)
{
    (void)user;
    g_mcu_cp_close_cnt++;
}

static const GuiCmdItem g_mcu_cp_items[4] = {{"Toggle Theme", "Appearance", "Ctrl+D", 101u},
                                             {"Switch AI Worker", "Navigation", "Tab 8", 102u},
                                             {"Run Demo Prompt", "AI Worker", NULL, 103u},
                                             {"Clear Session", "AI Worker", "/clear", 104u}};

static bool on_mcu_shortcut(GuiKey key, uint8_t mods, void *user)
{
    GuiCtx *ctx = (GuiCtx *)user;
    (void)mods;
    if (key == EGUI_KEY_CMD_PALETTE && ctx) {
        egui_cmdpalette_open(ctx, g_mcu_cp_items, 4u, "Search commands...", on_mcu_cp_select,
                             on_mcu_cp_close);
        return true;
    }
    return false;
}

static int g_mcu_pal_ta_chg;
static int g_mcu_pal_ta_sub;

static void on_mcu_pal_ta_change(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_pal_ta_chg++;
}

static void on_mcu_pal_ta_submit(GuiIdx node, const char *text, void *user)
{
    (void)node;
    (void)text;
    (void)user;
    g_mcu_pal_ta_sub++;
}

static int g_mcu_ac_sel_cnt;
static uint32_t g_mcu_ac_last_id;
static char g_mcu_ac_last_ins[32];
static int g_mcu_ac_close_cnt;
static bool g_mcu_outside_clicked;

static void on_mcu_ac_select(uint16_t item_idx, const GuiAutoItem *item, void *user)
{
    (void)item_idx;
    (void)user;
    g_mcu_ac_sel_cnt++;
    if (item) {
        g_mcu_ac_last_id = item->id;
        const char *s = item->insert ? item->insert : item->label;
        snprintf(g_mcu_ac_last_ins, sizeof(g_mcu_ac_last_ins), "%s", s ? s : "");
    }
}

static void on_mcu_ac_close(void *user)
{
    (void)user;
    g_mcu_ac_close_cnt++;
}

static void on_mcu_outside_click(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    g_mcu_outside_clicked = true;
}

static const GuiAutoItem g_mcu_ac_items[4] = {{"/help", "Show commands", "/help ", 1u},
                                              {"/diff", "Diff preview", "/diff ", 2u},
                                              {"/table", "Table block", "/table ", 3u},
                                              {"/clear", "Reset chat", "/clear", 4u}};

static void test_palette_and_autocomplete_mcu(void)
{
    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    egui_set_user_data(&ctx, &ctx);
    egui_set_on_shortcut(&ctx, on_mcu_shortcut);

    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, 0);
    egui_set_size(&ctx, ta, 280, 60);
    GuiIdx btn = egui_add_node(&ctx, root, TAG_BTN, 0);
    egui_set_text(&ctx, btn, "Out");
    egui_set_size(&ctx, btn, 60, 24);
    egui_set_on_click(&ctx, btn, on_mcu_outside_click);

    static char ta_buf[128];
    ta_buf[0] = '\0';
    CHECK(egui_textarea_bind(&ctx, ta, ta_buf, (uint16_t)sizeof(ta_buf), "Prompt"));
    egui_textarea_set_flags(&ctx, ta, EGUI_TEXTAREA_ENTER_SUBMIT);
    g_mcu_pal_ta_chg = 0;
    g_mcu_pal_ta_sub = 0;
    egui_textarea_set_on_change(&ctx, ta, on_mcu_pal_ta_change);
    egui_textarea_set_on_submit(&ctx, ta, on_mcu_pal_ta_submit);
    egui_layout(&ctx);

    /* Focus textarea and type, verify caret_rect + replace_range + undo/redo */
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), true);
    egui_input_touch(&ctx, (int16_t)(ctx.nodes[ta].x + 6), (int16_t)(ctx.nodes[ta].y + 6), false);
    CHECK(ctx.focused_node == ta);

    GuiRect cr0 = {0, 0, 0, 0}, cr1 = {0, 0, 0, 0};
    CHECK(egui_textarea_caret_rect(&ctx, ta, &cr0));
    egui_input_text(&ctx, "hi /di");
    CHECK(egui_textarea_caret_rect(&ctx, ta, &cr1));
    CHECK(cr1.x1 > cr0.x1);
    int chg_before = g_mcu_pal_ta_chg;
    CHECK(egui_textarea_replace_range(&ctx, ta, 3u, 6u, "/diff "));
    CHECK(strcmp(ta_buf, "hi /diff ") == 0);
    CHECK(egui_textarea_get_caret(&ctx, ta) == 9u);
    CHECK(g_mcu_pal_ta_chg == chg_before + 1);
    CHECK(egui_textarea_undo(&ctx, ta));
    CHECK(strcmp(ta_buf, "hi /di") == 0);
    CHECK(egui_textarea_redo(&ctx, ta));
    CHECK(strcmp(ta_buf, "hi /diff ") == 0);

    /* Command Palette via Ctrl+K shortcut hook */
    g_mcu_cp_sel_cnt = 0;
    g_mcu_cp_close_cnt = 0;
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    CHECK(egui_cmdpalette_match_count(&ctx) == 4u);
    CHECK(egui_cmdpalette_selected_item(&ctx) == 0);

    /* Filter, backspace, Up/Down, Enter commit */
    egui_input_text(&ctx, "thm");
    CHECK(strcmp(egui_cmdpalette_get_query(&ctx), "thm") == 0);
    CHECK(egui_cmdpalette_match_count(&ctx) == 1u);
    CHECK(egui_cmdpalette_selected_item(&ctx) == 0);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    egui_input_key(&ctx, EGUI_KEY_BACKSPACE, true);
    CHECK(egui_cmdpalette_match_count(&ctx) == 4u);
    egui_input_text(&ctx, "ai");
    CHECK(egui_cmdpalette_match_count(&ctx) >= 2u);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    int16_t picked_orig = egui_cmdpalette_selected_item(&ctx);
    CHECK(picked_orig >= 0);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_sel_cnt == 1);
    CHECK(g_mcu_cp_last_idx == (uint16_t)picked_orig);
    CHECK(g_mcu_cp_last_id == g_mcu_cp_items[picked_orig].id);

    /* Render RGB565 with palette open + item click + backdrop dismiss + Esc/Ctrl+K toggle */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    GuiRect cp_r = {0, 0, 0, 0}, cp_ir = {0, 0, 0, 0};
    CHECK(egui_cmdpalette_rect(&ctx, &cp_r));
    CHECK(egui_cmdpalette_item_rect(&ctx, 1u, &cp_ir));
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);
    GuiColor c_in = px(cp_r.x1 + 12, cp_r.y1 + 8);
    bool diff_px = false;
    for (int y = cp_r.y1 + 4; y < cp_r.y2 - 4 && !diff_px; y += 3) {
        for (int x = cp_r.x1 + 6; x < cp_r.x2 - 6; x += 4) {
            if (px(x, y) != c_in) {
                diff_px = true;
                break;
            }
        }
    }
    CHECK(diff_px);

    /* Click second visible row */
    egui_input_touch(&ctx, (int16_t)(cp_ir.x1 + 10), (int16_t)(cp_ir.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(cp_ir.x1 + 10), (int16_t)(cp_ir.y1 + 6), false);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_sel_cnt == 2 && g_mcu_cp_last_id == 102u);

    /* Reopen -> click backdrop outside box -> closes with on_close */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    egui_input_touch(&ctx, 2, 2, true);
    egui_input_touch(&ctx, 2, 2, false);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_close_cnt == 1);

    /* Reopen -> Escape closes; Reopen -> Ctrl+K toggles closed */
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_close_cnt == 2);

    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(egui_cmdpalette_is_open(&ctx));
    egui_input_key_mod(&ctx, EGUI_KEY_CMD_PALETTE, EGUI_MOD_CTRL, true);
    CHECK(!egui_cmdpalette_is_open(&ctx));
    CHECK(g_mcu_cp_close_cnt == 3);

    /* Autocomplete Popup tests */
    egui_textarea_set_text(&ctx, ta, "/d");
    egui_layout(&ctx);
    CHECK(egui_textarea_caret_rect(&ctx, ta, &cr1));
    g_mcu_ac_sel_cnt = 0;
    g_mcu_ac_close_cnt = 0;
    g_mcu_pal_ta_sub = 0;
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "di", on_mcu_ac_select,
                           on_mcu_ac_close);
    CHECK(egui_autocomplete_is_open(&ctx));
    CHECK(egui_autocomplete_match_count(&ctx) == 1u);
    CHECK(egui_autocomplete_selected_item(&ctx) == 1);
    egui_autocomplete_update(&ctx, cr1, "");
    CHECK(egui_autocomplete_match_count(&ctx) == 4u);
    CHECK(egui_autocomplete_selected_item(&ctx) == 1);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    CHECK(egui_autocomplete_selected_item(&ctx) == 2);
    egui_input_key(&ctx, EGUI_KEY_UP, true);
    CHECK(egui_autocomplete_selected_item(&ctx) == 1);
    egui_input_key(&ctx, EGUI_KEY_TAB, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(ctx.focused_node == ta);
    CHECK(g_mcu_ac_sel_cnt == 1 && g_mcu_ac_last_id == 2u);
    CHECK(strcmp(g_mcu_ac_last_ins, "/diff ") == 0);
    CHECK(g_mcu_pal_ta_sub == 0);

    /* Typing passes through to textarea while open; Enter commits without on_submit */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "", on_mcu_ac_select,
                           on_mcu_ac_close);
    CHECK(egui_autocomplete_is_open(&ctx));
    egui_input_text(&ctx, "x");
    CHECK(strcmp(ta_buf, "/dx") == 0);
    egui_input_key(&ctx, EGUI_KEY_DOWN, true);
    egui_input_key(&ctx, EGUI_KEY_ENTER, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_ac_sel_cnt == 2 && g_mcu_pal_ta_sub == 0);

    /* Escape closes autocomplete */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "", on_mcu_ac_select,
                           on_mcu_ac_close);
    egui_input_key(&ctx, EGUI_KEY_ESCAPE, true);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_ac_close_cnt == 1);

    /* Click item row inside autocomplete commits */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "", on_mcu_ac_select,
                           on_mcu_ac_close);
    GuiRect ac_ir = {0, 0, 0, 0};
    CHECK(egui_autocomplete_item_rect(&ctx, 2u, &ac_ir));
    egui_input_touch(&ctx, (int16_t)(ac_ir.x1 + 8), (int16_t)(ac_ir.y1 + 6), true);
    egui_input_touch(&ctx, (int16_t)(ac_ir.x1 + 8), (int16_t)(ac_ir.y1 + 6), false);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_ac_sel_cnt == 3 && g_mcu_ac_last_id == 3u);

    /* Click outside autocomplete closes popup AND clicks underlying button */
    egui_autocomplete_open(&ctx, ta, cr1, "Slash", g_mcu_ac_items, 4u, "", on_mcu_ac_select,
                           on_mcu_ac_close);
    g_mcu_outside_clicked = false;
    const GuiNode *bn = &ctx.nodes[btn];
    egui_input_touch(&ctx, (int16_t)(bn->x + 10), (int16_t)(bn->y + 10), true);
    egui_input_touch(&ctx, (int16_t)(bn->x + 10), (int16_t)(bn->y + 10), false);
    CHECK(!egui_autocomplete_is_open(&ctx));
    CHECK(g_mcu_outside_clicked);
}

typedef struct {
    int32_t codes[16];
    uint32_t count;
} McuAsyncAccum;

static void mcu_async_wake_cb(void *user)
{
    uint32_t *cnt = (uint32_t *)user;
    if (cnt) (*cnt)++;
}

static void mcu_async_poll_cb(const GuiWorkerEvent *ev, void *user)
{
    McuAsyncAccum *acc = (McuAsyncAccum *)user;
    if (acc && acc->count < 16u) {
        acc->codes[acc->count++] = ev->code;
    }
}

static void test_worker_queue_mcu(void)
{
    GuiWorkerEvent slots[4];
    GuiWorkerQueue q;
    uint32_t wakes = 0u;

    /* Invalid capacities and pointers rejected */
    CHECK(!egui_worker_queue_init(NULL, slots, 4u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, NULL, 4u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 0u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 1u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 3u, NULL, NULL));
    CHECK(!egui_worker_queue_init(&q, slots, 6u, NULL, NULL));

    CHECK(egui_worker_queue_init(&q, slots, 4u, mcu_async_wake_cb, &wakes));
    CHECK(egui_worker_queue_is_empty(&q));
    CHECK(!egui_worker_queue_is_full(&q));
    CHECK(egui_worker_queue_count(&q) == 0u);
    CHECK(egui_worker_queue_free(&q) == 4u);

    GuiWorkerEvent out;
    CHECK(!egui_worker_queue_pop(&q, &out));

    /* Fill 4 slots and verify backpressure on 5th push */
    for (int32_t i = 0; i < 4; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 1u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = 10 + i;
        ev.len = 2u;
        ev.text[0] = (char)('a' + i);
        ev.text[1] = '!';
        CHECK(egui_worker_queue_push(&q, &ev));
    }
    CHECK(egui_worker_queue_is_full(&q));
    CHECK(egui_worker_queue_count(&q) == 4u);
    CHECK(egui_worker_queue_free(&q) == 0u);
    CHECK(wakes == 4u);
    CHECK(egui_worker_queue_wake_count(&q) == 4u);

    GuiWorkerEvent overflow;
    memset(&overflow, 0, sizeof(overflow));
    overflow.job_id = 1u;
    overflow.kind = EGUI_WORKER_EV_STATUS;
    overflow.code = 99;
    CHECK(!egui_worker_queue_push(&q, &overflow));
    CHECK(egui_worker_queue_dropped(&q) == 1u);
    CHECK(wakes == 4u);

    /* Bounded poll drains 2 events cleanly */
    McuAsyncAccum acc;
    memset(&acc, 0, sizeof(acc));
    CHECK(egui_worker_queue_poll(&q, 2u, mcu_async_poll_cb, &acc) == 2u);
    CHECK(acc.count == 2u && acc.codes[0] == 10 && acc.codes[1] == 11);
    CHECK(egui_worker_queue_count(&q) == 2u);
    CHECK(egui_worker_queue_free(&q) == 2u);

    /* Push 2 more across wrap boundary and drain remainder */
    for (int32_t i = 4; i < 6; i++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 1u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = 10 + i;
        CHECK(egui_worker_queue_push(&q, &ev));
    }
    for (int32_t expected = 12; expected <= 15; expected++) {
        CHECK(egui_worker_queue_pop(&q, &out));
        CHECK(out.code == expected);
    }
    CHECK(egui_worker_queue_is_empty(&q));

    /* 100 wrap-around push/pop iterations */
    for (int32_t k = 0; k < 100; k++) {
        GuiWorkerEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.job_id = 7u;
        ev.kind = EGUI_WORKER_EV_TEXT_DELTA;
        ev.code = k;
        CHECK(egui_worker_queue_push(&q, &ev));
        CHECK(egui_worker_queue_pop(&q, &out));
        CHECK(out.code == k && out.job_id == 7u);
    }

    egui_worker_queue_reset(&q);
    CHECK(egui_worker_queue_dropped(&q) == 0u);
    CHECK(egui_worker_queue_wake_count(&q) == 0u);

    /* UTF-8-aware chunked push test straddling EGUI_WORKER_CHUNK_CAP boundary */
    GuiWorkerEvent chunk_slots[32];
    GuiWorkerQueue cq;
    CHECK(egui_worker_queue_init(&cq, chunk_slots, 32u, NULL, NULL));

    char utf8_src[400];
    uint32_t pos = 0u;
    for (int i = 0; i < 117; i++)
        utf8_src[pos++] = (char)('A' + (i % 26));
    /* Place 4-byte emoji right across byte 117..120 so boundary 119 would cut it */
    utf8_src[pos++] = (char)0xF0u;
    utf8_src[pos++] = (char)0x9Fu;
    utf8_src[pos++] = (char)0x9Au;
    utf8_src[pos++] = (char)0x80u;
    /* Followed by 3-byte CJK repeats */
    for (int i = 0; i < 60; i++) {
        utf8_src[pos++] = (char)0xE4u;
        utf8_src[pos++] = (char)0xB8u;
        utf8_src[pos++] = (char)0xADu;
    }
    utf8_src[pos] = '\0';

    uint32_t enq =
        egui_worker_queue_push_chunked(&cq, 9u, EGUI_WORKER_EV_TEXT_DELTA, 0u, 0, utf8_src, pos);
    CHECK(enq == pos);

    char reassembled[400];
    uint32_t rlen = 0u;
    uint32_t chunks = 0u;
    while (egui_worker_queue_pop(&cq, &out)) {
        chunks++;
        CHECK(out.len > 0u && out.len < EGUI_WORKER_CHUNK_CAP);
        /* First byte of every chunk must not be a UTF-8 continuation byte */
        CHECK(((uint8_t)out.text[0] & 0xC0u) != 0x80u);
        if (rlen + out.len < sizeof(reassembled)) {
            memcpy(reassembled + rlen, out.text, out.len);
            rlen += out.len;
        }
    }
    reassembled[rlen] = '\0';
    CHECK(chunks >= 3u);
    CHECK(rlen == pos);
    CHECK(memcmp(reassembled, utf8_src, pos) == 0);

    /* Cancellation token state machine */
    GuiCancelToken tok;
    egui_cancel_init(&tok);
    CHECK(!egui_cancel_is_requested(&tok));
    egui_cancel_request(&tok);
    CHECK(egui_cancel_is_requested(&tok));
    egui_cancel_reset(&tok);
    CHECK(!egui_cancel_is_requested(&tok));
}

static uint32_t g_mcu_act_blk = 0u;
static uint32_t g_mcu_act_id = 0u;
static void on_mcu_doc_action(GuiIdx node, uint32_t block_idx, uint32_t block_id,
                              uint32_t action_id, void *user)
{
    (void)node;
    (void)block_id;
    (void)user;
    g_mcu_act_blk = block_idx;
    g_mcu_act_id = action_id;
}

static void test_docview_ext_and_autogrow_mcu(void)
{
    static const GuiDocAction k_acts[2] = {{"Reject", 10u, EGUI_DOC_ACT_DANGER, 0u},
                                           {"Approve", 11u, EGUI_DOC_ACT_PRIMARY, 0u}};
    static const uint16_t k_img_px[4 * 4] = {0xF800u, 0x07E0u, 0x001Fu, 0xFFFFu, 0xF800u, 0x07E0u,
                                             0x001Fu, 0xFFFFu, 0xFFE0u, 0x07FFu, 0xF81Fu, 0x0000u,
                                             0xFFE0u, 0x07FFu, 0xF81Fu, 0x0000u};
    static const GuiImage k_img = {4u, 4u, EGUI_IMG_RGB565, 0u, k_img_px};
    static const GuiDocBlock k_ext[3] = {{.kind = EGUI_DOC_TOOL_CALL,
                                          .action_count = 2u,
                                          .flags = EGUI_DOC_STATUS_RUNNING | EGUI_DOC_ANSI,
                                          .title = "bash",
                                          .title_len = 4u,
                                          .text = "\x1b[32mPASS\x1b[0m",
                                          .text_len = 13u,
                                          .id = 100u,
                                          .actions = k_acts},
                                         {.kind = EGUI_DOC_IMAGE,
                                          .title = "preview.png",
                                          .title_len = 11u,
                                          .id = 101u,
                                          .image = &k_img},
                                         {.kind = EGUI_DOC_CODE,
                                          .title = "py",
                                          .title_len = 2u,
                                          .text = "def f(x):\n    return x + 1",
                                          .id = 102u}};

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 280, 140);
    egui_docview_set_on_block_action(&ctx, dv, on_mcu_doc_action);
    CHECK(egui_docview_set_blocks(&ctx, dv, k_ext, 3u));
    egui_layout(&ctx);
    cap_clear(0u);
    egui_render_frame(&ctx, g_tile_ptrs);

    GuiRect abr;
    CHECK(egui_docview_action_btn_rect(&ctx, dv, 0u, 1u, &abr));
    g_mcu_act_id = 0u;
    egui_input_touch(&ctx, (int16_t)((abr.x1 + abr.x2) / 2), (int16_t)((abr.y1 + abr.y2) / 2),
                     true);
    egui_input_touch(&ctx, (int16_t)((abr.x1 + abr.x2) / 2), (int16_t)((abr.y1 + abr.y2) / 2),
                     false);
    CHECK(g_mcu_act_blk == 0u && g_mcu_act_id == 11u);

    /* ANSI clean selection copy */
    egui_docview_set_selection(&ctx, dv, 0u, 0u, 0u, 13u);
    char clean[32];
    CHECK(egui_docview_copy_selection(&ctx, dv, clean, (uint32_t)sizeof(clean)) == 4u);
    CHECK(strcmp(clean, "PASS") == 0);

    /* TextArea auto-grow */
    char tbuf[128] = "hi";
    GuiIdx ta = egui_add_node(&ctx, root, TAG_TEXTAREA, CLS_CARD);
    CHECK(egui_textarea_bind(&ctx, ta, tbuf, (uint16_t)sizeof(tbuf), NULL));
    egui_textarea_set_auto_grow(&ctx, ta, true, 1u, 4u);
    egui_layout(&ctx);
    int16_t h1 = ctx.nodes[ta].h;
    egui_textarea_set_text(&ctx, ta, "line1\nline2\nline3");
    egui_layout(&ctx);
    int16_t h3 = ctx.nodes[ta].h;
    CHECK(h3 > h1);
}

static void test_docview_search_mcu(void)
{
    printf("Testing MCU DocView search...\n");
    static GuiDocBlock s_blks[3];
    const char *p0 = "First Token match";
    const char *c1 = "int token = 2;";
    const char *p2 = "Third block another TOKEN";

    memset(s_blks, 0, sizeof(s_blks));
    s_blks[0].kind = EGUI_DOC_PARAGRAPH;
    s_blks[0].text = p0;
    s_blks[0].text_len = (uint32_t)strlen(p0);
    s_blks[1].kind = EGUI_DOC_CODE;
    s_blks[1].title = "a.c";
    s_blks[1].title_len = 3u;
    s_blks[1].text = c1;
    s_blks[1].text_len = (uint32_t)strlen(c1);
    s_blks[2].kind = EGUI_DOC_PARAGRAPH;
    s_blks[2].text = p2;
    s_blks[2].text_len = (uint32_t)strlen(p2);

    GuiCtx ctx;
    egui_init(&ctx, cap_hal(), &g_ui_sheet);
    egui_set_font(&ctx, &g_font_ui);
    GuiIdx root = egui_add_node(&ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    egui_set_size(&ctx, root, 320, 240);
    GuiIdx dv = egui_add_node(&ctx, root, TAG_DOCVIEW, CLS_CARD);
    egui_set_size(&ctx, dv, 200, 60);
    CHECK(egui_docview_set_blocks(&ctx, dv, s_blks, 3u));
    egui_layout(&ctx);

    CHECK(egui_docview_set_search(&ctx, dv, "token") == 3u);
    CHECK(egui_docview_search_count(&ctx, dv) == 3u);
    CHECK(egui_docview_search_current(&ctx, dv) == 0);
    CHECK(egui_docview_search_next(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 1);
    CHECK(egui_docview_search_next(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 2);
    CHECK(egui_docview_search_next(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 0);
    CHECK(egui_docview_search_prev(&ctx, dv));
    CHECK(egui_docview_search_current(&ctx, dv) == 2);

    egui_docview_scroll_to_block(&ctx, dv, 2u);
    CHECK(egui_docview_get_scroll(&ctx, dv) >= 0);

    egui_docview_clear_search(&ctx, dv);
    CHECK(egui_docview_search_count(&ctx, dv) == 0u);
}

void run_mcu_ai_tests(void)
{
    test_key_mods_and_textarea_prompt();
    test_textarea_undo_redo();
    test_richtext_code_and_selection();
    test_docview_and_markdown_mcu();
    test_docview_inline_markdown_mcu();
    test_docview_diff_and_table_mcu();
    test_docview_ext_and_autogrow_mcu();
    test_docview_search_mcu();
    test_palette_and_autocomplete_mcu();
    test_worker_queue_mcu();
}
