/* demo_cmdpalette.c - Command Palette fuzzy-search overlay (Ctrl+K). */
#include "demo_common.h"

static const GuiCmdItem k_cmds[6] = {
    { "Build Firmware", "Project", "Ctrl+B", 1 },
    { "Flash Device",   "Target",  "Ctrl+F", 2 },
    { "Toggle Theme",   "View",    "D",      3 },
    { "Open Terminal",  "Tools",   "Ctrl+`", 4 },
    { "Reset MCU",      "Target",  "Ctrl+R", 5 },
    { "About eGUI",     "Help",    "F1",     6 },
};

static void on_cmd_close(void *u)
{
    (void)u;
    demo_status("Command palette closed");
}

static void on_cmd_select(uint16_t item_idx, uint32_t id, void *u)
{
    (void)item_idx; (void)u;
    for (int i = 0; i < 6; i++) {
        if (k_cmds[i].id == id) {
            demo_status("Executed: %s", k_cmds[i].label);
            return;
        }
    }
}

static void on_open_palette(GuiIdx n, void *u)
{
    (void)n; (void)u;
    egui_cmdpalette_open(&g_ctx, k_cmds, 6u, "Type command...",
                         on_cmd_select, on_cmd_close);
    demo_status("Palette open (%u matches)", (unsigned)egui_cmdpalette_match_count(&g_ctx));
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Fuzzy command search overlay:");
    GuiIdx btn = demo_btn(card, CLS_PRIMARY, "Open Command Palette", on_open_palette);
    egui_set_size(&g_ctx, btn, 170, 28);

    egui_layout(&g_ctx);
    egui_cmdpalette_open(&g_ctx, k_cmds, 6u, "Type command...",
                         on_cmd_select, on_cmd_close);
    demo_status("Palette open (6 commands)");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Command Palette", build_demo, NULL);
}
