/* demo_pagination.c - TAG_PAGINATION multi-page navigation bar. */
#include "demo_common.h"

static GuiIdx g_pg_lbl = EGUI_NULL_IDX;
static DemoText g_pg_slot;

static void on_page_change(GuiIdx n, uint16_t page, void *u)
{
    (void)n;
    (void)u;
    demo_set_text_fmt(g_pg_lbl, &g_pg_slot, "Showing records %u .. %u", (unsigned)(page * 10u + 1u),
                      (unsigned)((page + 1u) * 10u));
    demo_status("Page %u / 12", (unsigned)(page + 1u));
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Dataset Preview");
    g_pg_lbl = demo_label(card, 0, "Showing records 1 .. 10");

    GuiIdx pg = demo_node(body, TAG_PAGINATION, 0);
    egui_set_size(&g_ctx, pg, 308, 30);
    egui_pagination_set_total(&g_ctx, pg, 12, 0);
    egui_pagination_set_on_change(&g_ctx, pg, on_page_change);
    demo_status("Page 1 / 12");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Pagination (TAG_PAGINATION)", build_demo, NULL);
}
