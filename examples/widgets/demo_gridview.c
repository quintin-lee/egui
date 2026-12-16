/* demo_gridview.c - TAG_GRIDVIEW 2D tile grid with custom cell renderer. */
#include "demo_common.h"

static void grid_label(uint32_t item_idx, char *buf, uint16_t cap, void *u)
{
    (void)u;
    snprintf(buf, cap, "Tile %u", (unsigned)(item_idx + 1u));
}

static bool grid_draw_cell(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx,
                           GuiRect cell_rect, const GuiRect *tile, const GuiRect *clip,
                           GuiColor *buf, int16_t stride, bool selected, bool hovered,
                           void *u)
{
    (void)node; (void)u;
    static const GuiColor k_pal[4] = {
        EGUI_COL_RGB(0x3B, 0x82, 0xF6),
        EGUI_COL_RGB(0x10, 0xB9, 0x81),
        EGUI_COL_RGB(0xF5, 0x9E, 0x0B),
        EGUI_COL_RGB(0xEC, 0x48, 0x99),
    };
    GuiColor fill = k_pal[item_idx % 4u];
    egui_draw_rrect(buf, stride, tile, clip, cell_rect, 6, fill);
    if (selected || hovered) {
        egui_draw_rrect_border(buf, stride, tile, clip, cell_rect, 6, 2,
                               selected ? EGUI_COL_RGB(0x0F, 0x17, 0x2A) : EGUI_COLOR_WHITE);
    }
    char lbl[16];
    snprintf(lbl, sizeof(lbl), "#%u", (unsigned)(item_idx + 1u));
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, cell_rect, lbl, 12,
                           EGUI_COLOR_WHITE, TEXT_ALIGN_CENTER);
    return true;
}

static void on_grid_sel(GuiIdx n, uint32_t idx, void *u)
{
    (void)n; (void)u;
    demo_status("Selected tile #%u", (unsigned)(idx + 1u));
}

static void build_demo(GuiIdx body)
{
    GuiIdx gv = demo_node(body, TAG_GRIDVIEW, CLS_GROW);
    egui_gridview_set_model(&g_ctx, gv, 16, grid_label);
    egui_gridview_set_cell_size(&g_ctx, gv, 68, 46, 6);
    egui_gridview_set_cols(&g_ctx, gv, 4);
    egui_gridview_set_draw_cell(&g_ctx, gv, grid_draw_cell);
    egui_gridview_set_on_select(&g_ctx, gv, on_grid_sel);
    egui_gridview_set_selected(&g_ctx, gv, 0);
    demo_status("16 virtual tiles (4x4)");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "GridView (TAG_GRIDVIEW)", build_demo, NULL);
}
