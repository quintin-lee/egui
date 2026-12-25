/* demo_docview.c - TAG_DOCVIEW zero-malloc Markdown streaming document viewer. */
#include "demo_common.h"

static GuiIdx g_dv = EGUI_NULL_IDX;
static GuiDocBlock g_blocks[16];
static bool g_search_active = false;

static const char k_markdown[] = "# eGUI DocView\n"
                                 "Virtualized **Markdown** block renderer for MCU displays.\n"
                                 "> Zero heap allocation; parses static text in-place.\n"
                                 "- Supports headings, quotes, lists\n"
                                 "- Supports code blocks with Copy\n"
                                 "```c\n"
                                 "egui_init(&ctx, hal, &sheet);\n"
                                 "```\n";

static void on_copy_code(GuiIdx n, uint32_t block_idx, const char *code, uint32_t len, void *u)
{
    (void)n;
    (void)block_idx;
    (void)code;
    (void)u;
    demo_status("Copied code block (%u B)", (unsigned)len);
}

static void on_toggle_search(GuiIdx n, void *u)
{
    (void)u;
    g_search_active = !g_search_active;
    if (g_search_active) {
        uint32_t hits = egui_docview_set_search(&g_ctx, g_dv, "MCU");
        egui_set_text(&g_ctx, n, "Clear Find");
        demo_status("Matches for 'MCU': %u", (unsigned)hits);
    } else {
        egui_docview_clear_search(&g_ctx, g_dv);
        egui_set_text(&g_ctx, n, "Find 'MCU'");
        demo_status("Search cleared");
    }
}

static void build_demo(GuiIdx body)
{
    g_dv = demo_node(body, TAG_DOCVIEW, CLS_GROW);
    uint32_t cnt =
        egui_md_parse_blocks(k_markdown, (uint32_t)(sizeof(k_markdown) - 1u), g_blocks, 16u);
    egui_docview_set_blocks(&g_ctx, g_dv, g_blocks, cnt);
    egui_docview_set_flags(&g_ctx, g_dv, EGUI_DOCVIEW_SELECTABLE);
    egui_docview_set_on_copy_code(&g_ctx, g_dv, on_copy_code);

    GuiIdx btn = demo_btn(body, CLS_PRIMARY, "Find 'MCU'", on_toggle_search);
    egui_set_size(&g_ctx, btn, 120, 26);
    demo_status("Parsed %u Markdown blocks", (unsigned)cnt);
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "DocView (TAG_DOCVIEW)", build_demo, NULL);
}
