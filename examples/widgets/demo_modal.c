/* demo_modal.c - TAG_MODAL stacked modal dialogs with backdrop dismissal. */
#include "demo_common.h"

static GuiIdx g_m1 = EGUI_NULL_IDX;
static GuiIdx g_m2 = EGUI_NULL_IDX;

static void on_modal_closed(GuiIdx modal, void *u)
{
    (void)modal;
    (void)u;
    demo_status("Modal depth: %u", (unsigned)egui_modal_depth(&g_ctx));
}

static void on_open_m1(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_modal_open(&g_ctx, g_m1, true, on_modal_closed);
    demo_status("Opened Modal #1 (depth=%u)", (unsigned)egui_modal_depth(&g_ctx));
}

static void on_open_m2(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_modal_open(&g_ctx, g_m2, true, on_modal_closed);
    demo_status("Opened Nested Modal #2 (depth=%u)", (unsigned)egui_modal_depth(&g_ctx));
}

static void on_close_top(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_modal_close(&g_ctx);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Supports nested modal stack (depth<=2)");
    GuiIdx b1 = demo_btn(card, CLS_PRIMARY, "Open Modal #1", on_open_m1);
    egui_set_size(&g_ctx, b1, 140, 28);

    g_m1 = demo_node(g_demo_root, TAG_MODAL, 0);
    egui_set_size(&g_ctx, g_m1, 220, 120);
    demo_label(g_m1, 0, "Modal Dialog #1");
    demo_label(g_m1, CLS_DIM, "Click backdrop or Close");
    GuiIdx r1 = demo_node(g_m1, TAG_BOX, CLS_ROW);
    GuiIdx bn = demo_btn(r1, CLS_PRIMARY | CLS_GROW, "Nest #2", on_open_m2);
    egui_set_size(&g_ctx, bn, 90, 26);
    GuiIdx bc = demo_btn(r1, CLS_GROW, "Close", on_close_top);
    egui_set_size(&g_ctx, bc, 90, 26);

    g_m2 = demo_node(g_demo_root, TAG_MODAL, 0);
    egui_set_size(&g_ctx, g_m2, 180, 96);
    demo_label(g_m2, 0, "Nested Modal #2");
    GuiIdx bc2 = demo_btn(g_m2, CLS_DANGER, "Pop Top", on_close_top);
    egui_set_size(&g_ctx, bc2, 100, 26);

    egui_modal_open(&g_ctx, g_m1, true, on_modal_closed);
    demo_status("Modal depth: %u", (unsigned)egui_modal_depth(&g_ctx));
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Modal (TAG_MODAL)", build_demo, NULL);
}
