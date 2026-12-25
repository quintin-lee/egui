/* demo_input.c - TAG_INPUT single-line text & password input with undo/clear. */
#include "demo_common.h"

static GuiIdx g_in_user = EGUI_NULL_IDX;
static GuiIdx g_in_pass = EGUI_NULL_IDX;
static char g_user_buf[48] = "mcu_user";
static char g_pass_buf[48] = "secret";

static void on_input_change(GuiIdx n, const char *text, void *u)
{
    (void)u;
    demo_status("%s: len=%u", (n == g_in_user) ? "User" : "Pass",
                (unsigned)(text ? strlen(text) : 0u));
}

static void on_input_submit(GuiIdx n, const char *text, void *u)
{
    (void)n;
    (void)u;
    demo_status("Submit: '%s'", text ? text : "");
}

static void on_undo(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    if (egui_input_undo(&g_ctx, g_in_user))
        demo_status("Undo applied");
    else
        demo_status("Nothing to undo");
}

static void on_clear(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_user_buf[0] = '\0';
    egui_input_bind(&g_ctx, g_in_user, g_user_buf, sizeof(g_user_buf), "Enter username...");
    demo_status("Cleared username");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Username:");
    g_in_user = demo_node(card, TAG_INPUT, 0);
    egui_input_bind(&g_ctx, g_in_user, g_user_buf, sizeof(g_user_buf), "Enter username...");
    egui_input_set_callbacks(&g_ctx, g_in_user, on_input_change, on_input_submit);

    demo_label(card, CLS_DIM, "Password (masked):");
    g_in_pass = demo_node(card, TAG_INPUT, 0);
    egui_input_bind(&g_ctx, g_in_pass, g_pass_buf, sizeof(g_pass_buf), "Password...");
    egui_input_set_flags(&g_ctx, g_in_pass, EGUI_INPUT_PASSWORD);
    egui_input_set_callbacks(&g_ctx, g_in_pass, on_input_change, on_input_submit);

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx bu = demo_btn(row, CLS_GROW, "Undo", on_undo);
    egui_set_size(&g_ctx, bu, 120, 26);
    GuiIdx bc = demo_btn(row, CLS_DANGER | CLS_GROW, "Clear", on_clear);
    egui_set_size(&g_ctx, bc, 120, 26);
    demo_status("TAG_INPUT: text & password");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Input (TAG_INPUT)", build_demo, NULL);
}
