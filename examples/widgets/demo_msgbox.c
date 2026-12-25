/* demo_msgbox.c - Modal message box overlay (OK, OK/Cancel, Yes/No). */
#include "demo_common.h"

static void on_msg_result(uint8_t button, void *u)
{
    (void)u;
    const char *name = "Unknown";
    if (button == EGUI_MSGBOX_OK)
        name = "OK";
    else if (button == EGUI_MSGBOX_CANCEL)
        name = "Cancel";
    else if (button == EGUI_MSGBOX_YES)
        name = "Yes";
    else if (button == EGUI_MSGBOX_NO)
        name = "No";
    demo_status("MsgBox result: %s", name);
}

static void on_info(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_msgbox_open(&g_ctx, "Info", "Calibration complete.", EGUI_MSGBOX_OK, on_msg_result);
}

static void on_confirm(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_msgbox_open(&g_ctx, "Confirm", "Erase flash sector 4?",
                     EGUI_MSGBOX_OK | EGUI_MSGBOX_CANCEL, on_msg_result);
}

static void on_yesno(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_msgbox_open(&g_ctx, "Reboot", "Apply settings & reboot now?",
                     EGUI_MSGBOX_YES | EGUI_MSGBOX_NO, on_msg_result);
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Zero-malloc modal message boxes:");

    GuiIdx b1 = demo_btn(card, CLS_PRIMARY, "Info (OK)", on_info);
    egui_set_size(&g_ctx, b1, 160, 26);
    GuiIdx b2 = demo_btn(card, 0, "Confirm (OK / Cancel)", on_confirm);
    egui_set_size(&g_ctx, b2, 160, 26);
    GuiIdx b3 = demo_btn(card, CLS_DANGER, "Prompt (Yes / No)", on_yesno);
    egui_set_size(&g_ctx, b3, 160, 26);

    egui_msgbox_open(&g_ctx, "Confirm", "Erase flash sector 4?",
                     EGUI_MSGBOX_OK | EGUI_MSGBOX_CANCEL, on_msg_result);
    demo_status("MsgBox open");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "MsgBox Overlay", build_demo, NULL);
}
