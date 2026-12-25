/* demo_select.c - TAG_SELECT dropdown option selectors. */
#include "demo_common.h"

static GuiIdx g_sel_baud = EGUI_NULL_IDX;
static GuiIdx g_sel_par = EGUI_NULL_IDX;
static const char *const k_bauds[4] = {"9600", "38400", "115200", "921600"};
static const char *const k_parity[3] = {"None", "Even", "Odd"};

static void on_sel_change(GuiIdx n, uint16_t idx, void *u)
{
    (void)n;
    (void)idx;
    (void)u;
    uint16_t b = egui_select_get_index(&g_ctx, g_sel_baud);
    uint16_t p = egui_select_get_index(&g_ctx, g_sel_par);
    demo_status("UART: %s baud, %s parity", k_bauds[b], k_parity[p]);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);

    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW);
    demo_label(r1, CLS_GROW, "Baud Rate:");
    g_sel_baud = demo_node(r1, TAG_SELECT, 0);
    egui_set_size(&g_ctx, g_sel_baud, 140, 26);
    egui_select_set_options(&g_ctx, g_sel_baud, k_bauds, 4, 2);
    egui_select_set_on_change(&g_ctx, g_sel_baud, on_sel_change);

    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW);
    demo_label(r2, CLS_GROW, "Parity Bit:");
    g_sel_par = demo_node(r2, TAG_SELECT, 0);
    egui_set_size(&g_ctx, g_sel_par, 140, 26);
    egui_select_set_options(&g_ctx, g_sel_par, k_parity, 3, 0);
    egui_select_set_on_change(&g_ctx, g_sel_par, on_sel_change);

    demo_label(card, CLS_DIM, "Tap a select box to open its popup");
    demo_status("UART: 115200 baud, None parity");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Select (TAG_SELECT)", build_demo, NULL);
}
