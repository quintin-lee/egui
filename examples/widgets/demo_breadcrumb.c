/* demo_breadcrumb.c - TAG_BREADCRUMB clickable path trail. */
#include "demo_common.h"

static GuiIdx g_bc = EGUI_NULL_IDX;
static const char *const k_full_path[4] = {"Root", "Drivers", "SPI", "Flash"};

static void on_bc_select(GuiIdx n, uint16_t idx, void *u)
{
    (void)u;
    if (idx < 4u) {
        egui_breadcrumb_set_items(&g_ctx, n, k_full_path, (uint16_t)(idx + 1u));
        demo_status("Navigated to: %s (depth %u)", k_full_path[idx], (unsigned)(idx + 1u));
    }
}

static void on_bc_reset(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_breadcrumb_set_items(&g_ctx, g_bc, k_full_path, 4);
    demo_status("Path reset to Root / Drivers / SPI / Flash");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Tap any segment to truncate path:");

    g_bc = demo_node(card, TAG_BREADCRUMB, 0);
    egui_set_size(&g_ctx, g_bc, 290, 26);
    egui_breadcrumb_set_items(&g_ctx, g_bc, k_full_path, 4);
    egui_breadcrumb_set_separator(&g_ctx, g_bc, "/");
    egui_breadcrumb_set_on_select(&g_ctx, g_bc, on_bc_select);

    GuiIdx btn = demo_btn(card, CLS_PRIMARY, "Restore Full Path", on_bc_reset);
    egui_set_size(&g_ctx, btn, 150, 28);
    demo_status("Path depth: 4");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Breadcrumb (TAG_BREADCRUMB)", build_demo, NULL);
}
