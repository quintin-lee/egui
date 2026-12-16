/* demo_menu.c - Cascading context menu overlay (egui_menu_open). */
#include "demo_common.h"

static const GuiMenuItem k_fmt_sub[2] = {
    { "JSON", 0, NULL, NULL, 0 },
    { "CSV",  0, NULL, NULL, 0 },
};
static const GuiMenuItem k_ctx_items[4] = {
    { "Refresh",   0, "F5", NULL, 0 },
    { "Export As", 0, NULL, k_fmt_sub, 2 },
    { NULL,        EGUI_MENU_SEPARATOR, NULL, NULL, 0 },
    { "Auto Sync", EGUI_MENU_CHECKED,   NULL, NULL, 0 },
};

static void on_menu_path(const uint16_t *path, uint8_t depth, void *u)
{
    (void)u;
    demo_status("Selected menu path[0]=%u (depth=%u)",
                (unsigned)(depth ? path[0] : 0u), (unsigned)depth);
}

static void on_open_menu(GuiIdx n, void *u)
{
    (void)n; (void)u;
    egui_menu_open(&g_ctx, 40, 62, k_ctx_items, 4, NULL);
    egui_menu_set_on_select_path(&g_ctx, on_menu_path);
    demo_status("Context menu open");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Cascading context menu with submenus:");
    GuiIdx btn = demo_btn(card, CLS_PRIMARY, "Open Context Menu", on_open_menu);
    egui_set_size(&g_ctx, btn, 150, 28);

    egui_menu_open(&g_ctx, 40, 62, k_ctx_items, 4, NULL);
    egui_menu_set_on_select_path(&g_ctx, on_menu_path);
    demo_status("Context menu open");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Context Menu", build_demo, NULL);
}
