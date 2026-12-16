/* demo_menubar.c - TAG_MENUBAR top application menu bar with cascading submenu. */
#include "demo_common.h"

static const GuiMenuItem k_export_sub[2] = {
    { "PNG Image", 0, NULL, NULL, 0 },
    { "PPM Frame", 0, NULL, NULL, 0 },
};
static const GuiMenuItem k_file_items[4] = {
    { "New",    0, "Ctrl+N", NULL, 0 },
    { "Export", 0, NULL, k_export_sub, 2 },
    { NULL,     EGUI_MENU_SEPARATOR, NULL, NULL, 0 },
    { "Quit",   EGUI_MENU_DISABLED,  "Ctrl+Q", NULL, 0 },
};
static const GuiMenuItem k_edit_items[2] = {
    { "Undo", 0, "Ctrl+Z", NULL, 0 },
    { "Redo", 0, "Ctrl+Y", NULL, 0 },
};
static const GuiMenuItem k_view_items[2] = {
    { "Grid",   EGUI_MENU_CHECKED, NULL, NULL, 0 },
    { "Rulers", 0, NULL, NULL, 0 },
};
static const GuiMenubarMenu k_menus[3] = {
    { "File", k_file_items, 4 },
    { "Edit", k_edit_items, 2 },
    { "View", k_view_items, 2 },
};

static void on_menu_select(GuiIdx n, uint16_t menu_idx, const uint16_t *path,
                           uint8_t depth, void *u)
{
    (void)n; (void)u;
    const char *top = (menu_idx < 3u) ? k_menus[menu_idx].label : "?";
    demo_status("Menu %s path[0]=%u depth=%u", top,
                (unsigned)(depth ? path[0] : 0u), (unsigned)depth);
}

static void build_demo(GuiIdx body)
{
    GuiIdx mb = demo_node(body, TAG_MENUBAR, 0);
    egui_set_size(&g_ctx, mb, 308, 26);
    egui_menubar_set_menus(&g_ctx, mb, k_menus, 3, on_menu_select);

    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, 0, "Click File / Edit / View above");
    demo_label(card, CLS_DIM, "Supports separators, checks & submenus");
    demo_status("TAG_MENUBAR ready");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "MenuBar (TAG_MENUBAR)", build_demo, NULL);
}
