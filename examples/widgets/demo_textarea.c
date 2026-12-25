/* demo_textarea.c - TAG_TEXTAREA multi-line scrollable text editor with undo. */
#include "demo_common.h"

static GuiIdx g_ta = EGUI_NULL_IDX;
static char g_ta_buf[256] = "eGUI MCU TextArea\n"
                            "Line 2: zero malloc\n"
                            "Line 3: undo/redo ring\n";
static int g_line_no = 4;

static void on_ta_change(GuiIdx n, const char *text, void *u)
{
    (void)n;
    (void)u;
    demo_status("Chars: %u", (unsigned)(text ? strlen(text) : 0u));
}

static void on_append(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    char line[32];
    snprintf(line, sizeof(line), "Line %d: appended\n", g_line_no++);
    egui_textarea_append(&g_ctx, g_ta, line, true);
    demo_status("Appended line (%u B)", (unsigned)strlen(g_ta_buf));
}

static void on_ta_undo(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    if (egui_textarea_undo(&g_ctx, g_ta))
        demo_status("Undo (%u B)", (unsigned)strlen(g_ta_buf));
    else
        demo_status("Undo empty");
}

static void on_ta_clear(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_textarea_set_text(&g_ctx, g_ta, "");
    demo_status("Cleared textarea");
}

static void build_demo(GuiIdx body)
{
    g_ta = demo_node(body, TAG_TEXTAREA, CLS_GROW);
    egui_textarea_bind(&g_ctx, g_ta, g_ta_buf, sizeof(g_ta_buf), "Type multi-line notes...");
    egui_textarea_set_on_change(&g_ctx, g_ta, on_ta_change);

    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(row, CLS_PRIMARY | CLS_GROW, "Append", on_append);
    egui_set_size(&g_ctx, b1, 90, 26);
    GuiIdx b2 = demo_btn(row, CLS_GROW, "Undo", on_ta_undo);
    egui_set_size(&g_ctx, b2, 90, 26);
    GuiIdx b3 = demo_btn(row, CLS_DANGER | CLS_GROW, "Clear", on_ta_clear);
    egui_set_size(&g_ctx, b3, 90, 26);
    demo_status("Chars: %u", (unsigned)strlen(g_ta_buf));
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "TextArea (TAG_TEXTAREA)", build_demo, NULL);
}
