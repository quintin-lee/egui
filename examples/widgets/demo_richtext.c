/* demo_richtext.c - TAG_RICHTEXT inline styled text spans & clickable links. */
#include "demo_common.h"

static const GuiRichSpan k_spans[] = {
    { "eGUI supports ", 0, 0, 0 },
    { "bold", 0, EGUI_RICH_BOLD, 0 },
    { ", ", 0, 0, 0 },
    { "underlined", 0, EGUI_RICH_UNDERLINE, 0 },
    { " & ", 0, 0, 0 },
    { "strike", 0, EGUI_RICH_STRIKE, 0 },
    { " runs.", 0, 0, 0 },
    { "Inline code: ", 0, EGUI_RICH_NEWLINE, 0 },
    { "egui_init()", 0, EGUI_RICH_CODE, 0 },
    { "Color: ", 0, EGUI_RICH_NEWLINE, 0 },
    { "Green OK", EGUI_COL_RGB(0x16, 0xA3, 0x4A), EGUI_RICH_HAS_COLOR | EGUI_RICH_BOLD, 0 },
    { "  Links: ", 0, 0, 0 },
    { "[Docs]", EGUI_COL_RGB(0x25, 0x63, 0xEB), EGUI_RICH_HAS_COLOR | EGUI_RICH_LINK | EGUI_RICH_UNDERLINE, 1 },
    { " ", 0, 0, 0 },
    { "[Repo]", EGUI_COL_RGB(0x25, 0x63, 0xEB), EGUI_RICH_HAS_COLOR | EGUI_RICH_LINK | EGUI_RICH_UNDERLINE, 2 },
};

static void on_rich_link(GuiIdx n, uint16_t link_id, void *u)
{
    (void)n; (void)u;
    demo_status("Clicked link #%u (%s)", (unsigned)link_id,
                (link_id == 1u) ? "Docs" : "Repo");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    GuiIdx rt = demo_node(card, TAG_RICHTEXT, CLS_GROW);
    egui_richtext_set_spans(&g_ctx, rt, k_spans,
                            (uint16_t)(sizeof(k_spans) / sizeof(k_spans[0])));
    egui_richtext_set_flags(&g_ctx, rt, EGUI_RICHTEXT_SELECTABLE);
    egui_richtext_set_on_link(&g_ctx, rt, on_rich_link);
    demo_status("Click [Docs] or [Repo] links");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "RichText (TAG_RICHTEXT)", build_demo, NULL);
}
