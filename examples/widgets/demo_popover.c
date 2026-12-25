/* demo_popover.c - TAG_POPOVER anchored popup with directional arrow. */
#include "demo_common.h"

static GuiIdx g_pop = EGUI_NULL_IDX;
static GuiIdx g_anchor = EGUI_NULL_IDX;

static void on_pop_closed(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    demo_status("Popover closed");
}

static void open_with_place(GuiPopoverPlacement p, const char *name)
{
    egui_popover_open(&g_ctx, g_pop, g_anchor, p, on_pop_closed);
    demo_status("Popover opened (%s)", name);
}

static void on_bottom(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_with_place(EGUI_POPOVER_BOTTOM, "Bottom");
}
static void on_top(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_with_place(EGUI_POPOVER_TOP, "Top");
}
static void on_auto(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_with_place(EGUI_POPOVER_AUTO, "Auto");
}
static void on_pop_ok(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_popover_close(&g_ctx);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    g_anchor = demo_btn(card, CLS_PRIMARY, "Anchor Button", on_auto);
    egui_set_size(&g_ctx, g_anchor, 130, 28);

    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(row, CLS_GROW, "Bottom", on_bottom);
    egui_set_size(&g_ctx, b1, 90, 26);
    GuiIdx b2 = demo_btn(row, CLS_GROW, "Top", on_top);
    egui_set_size(&g_ctx, b2, 90, 26);
    GuiIdx b3 = demo_btn(row, CLS_GROW, "Auto", on_auto);
    egui_set_size(&g_ctx, b3, 90, 26);

    g_pop = demo_node(g_demo_root, TAG_POPOVER, 0);
    egui_set_size(&g_ctx, g_pop, 160, 74);
    demo_label(g_pop, 0, "Popover Details");
    GuiIdx ok = demo_btn(g_pop, CLS_PRIMARY, "Dismiss", on_pop_ok);
    egui_set_size(&g_ctx, ok, 90, 24);

    egui_popover_set_arrow(&g_ctx, true);
    egui_popover_open(&g_ctx, g_pop, g_anchor, EGUI_POPOVER_BOTTOM, on_pop_closed);
    demo_status("Popover opened (Bottom)");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Popover (TAG_POPOVER)", build_demo, NULL);
}
