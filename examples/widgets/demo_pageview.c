/* demo_pageview.c - TAG_PAGEVIEW swipeable carousel with indicator dots. */
#include "demo_common.h"

static GuiIdx g_pv = EGUI_NULL_IDX;

static void on_pv_change(GuiIdx n, uint16_t page, void *u)
{
    (void)n;
    (void)u;
    demo_status("Page %u / 3", (unsigned)(page + 1u));
}

static void on_prev(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    uint16_t p = egui_pageview_get_page(&g_ctx, g_pv);
    egui_pageview_scroll_to(&g_ctx, g_pv, (p > 0u) ? (uint16_t)(p - 1u) : 2u, 180u);
}

static void on_next(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    uint16_t p = egui_pageview_get_page(&g_ctx, g_pv);
    egui_pageview_scroll_to(&g_ctx, g_pv, (uint16_t)((p + 1u) % 3u), 180u);
}

static void build_demo(GuiIdx body)
{
    g_pv = demo_node(body, TAG_PAGEVIEW, CLS_GROW);
    egui_pageview_configure(&g_ctx, g_pv, EGUI_PAGEVIEW_INDICATORS | EGUI_PAGEVIEW_LOOP);
    egui_pageview_set_on_change(&g_ctx, g_pv, on_pv_change);

    static const char *const k_titles[3] = {"Slide 1: Welcome", "Slide 2: Telemetry",
                                            "Slide 3: Done"};
    static const char *const k_subs[3] = {
        "Swipe horizontally or tap dots",
        "140ms integer ease-out glide",
        "Zero-malloc loop carousel",
    };
    for (int i = 0; i < 3; i++) {
        GuiIdx p =
            demo_node(g_pv, TAG_BOX,
                      (i == 1) ? (CLS_CARD | CLS_ACCENT | CLS_CENTER) : (CLS_CARD | CLS_CENTER));
        demo_label(p, 0, k_titles[i]);
        demo_label(p, CLS_DIM, k_subs[i]);
    }

    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(row, CLS_GROW, "< Prev", on_prev);
    egui_set_size(&g_ctx, b1, 140, 26);
    GuiIdx b2 = demo_btn(row, CLS_PRIMARY | CLS_GROW, "Next >", on_next);
    egui_set_size(&g_ctx, b2, 140, 26);
    demo_status("Page 1 / 3");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "PageView (TAG_PAGEVIEW)", build_demo, NULL);
}
