/* demo_combobox.c - TAG_COMBOBOX editable & filterable dropdown. */
#include "demo_common.h"

static GuiIdx g_combo = EGUI_NULL_IDX;
static char g_combo_buf[48] = "";
static const char *const k_boards[6] = {
    "STM32F407", "STM32H743", "ESP32-S3", "RP2040", "nRF52840", "RISC-V K210",
};

static void on_combo_select(GuiIdx n, uint16_t idx, const char *text, void *u)
{
    (void)n; (void)u;
    demo_status("Picked #%u: %s", (unsigned)idx, text ? text : "");
}

static void on_combo_change(GuiIdx n, const char *text, void *u)
{
    (void)u;
    demo_status("Matches: %u ('%s')",
                (unsigned)egui_combobox_filtered_count(&g_ctx, n),
                text ? text : "");
}

static void on_open_popup(GuiIdx n, void *u)
{
    (void)n; (void)u;
    egui_combobox_open(&g_ctx, g_combo);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Filter or pick target MCU:");

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW);
    g_combo = demo_node(row, TAG_COMBOBOX, CLS_GROW);
    egui_set_size(&g_ctx, g_combo, 210, 26);
    egui_combobox_bind(&g_ctx, g_combo, g_combo_buf, sizeof(g_combo_buf), "Type STM/ESP...");
    egui_combobox_set_items(&g_ctx, g_combo, k_boards, 6);
    egui_combobox_set_flags(&g_ctx, g_combo, EGUI_COMBO_OPEN_ON_TYPE);
    egui_combobox_set_callbacks(&g_ctx, g_combo, on_combo_select, on_combo_change);

    GuiIdx open_b = demo_btn(row, CLS_PRIMARY, "List", on_open_popup);
    egui_set_size(&g_ctx, open_b, 56, 26);
    demo_status("6 MCU boards available");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "ComboBox (TAG_COMBOBOX)", build_demo, NULL);
}
