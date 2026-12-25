/* demo_drawer.c - TAG_DRAWER animated edge-sliding overlay panel. */
#include "demo_common.h"

static GuiIdx g_drawer = EGUI_NULL_IDX;

static void on_drawer_closed(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    demo_status("Drawer closed");
}

static void open_edge(GuiDrawerEdge edge, int16_t size_px, const char *name)
{
    egui_drawer_open_animated(&g_ctx, g_drawer, edge, size_px, true, 160u, on_drawer_closed);
    demo_status("Drawer opened from %s", name);
}

static void on_left(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_edge(EGUI_DRAWER_LEFT, 150, "Left");
}
static void on_right(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_edge(EGUI_DRAWER_RIGHT, 150, "Right");
}
static void on_top(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_edge(EGUI_DRAWER_TOP, 104, "Top");
}
static void on_bottom(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_edge(EGUI_DRAWER_BOTTOM, 104, "Bottom");
}
static void on_close_dr(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_drawer_close_animated(&g_ctx, 140u);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Slide in from any screen edge:");

    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx bl = demo_btn(r1, CLS_PRIMARY | CLS_GROW, "Left", on_left);
    egui_set_size(&g_ctx, bl, 120, 28);
    GuiIdx br = demo_btn(r1, CLS_PRIMARY | CLS_GROW, "Right", on_right);
    egui_set_size(&g_ctx, br, 120, 28);

    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx bt = demo_btn(r2, CLS_GROW, "Top", on_top);
    egui_set_size(&g_ctx, bt, 120, 28);
    GuiIdx bb = demo_btn(r2, CLS_GROW, "Bottom", on_bottom);
    egui_set_size(&g_ctx, bb, 120, 28);

    g_drawer = demo_node(g_demo_root, TAG_DRAWER, 0);
    demo_label(g_drawer, 0, "Navigation Drawer");
    demo_label(g_drawer, CLS_DIM, "Edge-sliding panel");
    GuiIdx cb = demo_btn(g_drawer, CLS_PRIMARY, "Close", on_close_dr);
    egui_set_size(&g_ctx, cb, 96, 26);

    egui_drawer_open_animated(&g_ctx, g_drawer, EGUI_DRAWER_LEFT, 150, true, 160u,
                              on_drawer_closed);
    demo_status("Drawer opened from Left");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Drawer (TAG_DRAWER)", build_demo, NULL);
}
