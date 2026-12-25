/* demo_keyboard.c - TAG_KEYBOARD virtual on-screen keyboard bound to TAG_INPUT. */
#include "demo_common.h"

static GuiIdx g_in = EGUI_NULL_IDX;
static GuiIdx g_kb = EGUI_NULL_IDX;
static char g_in_buf[48] = "hi";

static void on_kb_key(GuiIdx n, const char *label, void *u)
{
    (void)n;
    (void)u;
    demo_status("Key '%s' -> \"%s\"", label ? label : "", g_in_buf);
}

static void on_kb_submit(GuiIdx n, GuiIdx target, void *u)
{
    (void)n;
    (void)target;
    (void)u;
    demo_status("Submitted: \"%s\"", g_in_buf);
}

static void on_mode_btn(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    static const char *const k_names[4] = {"Lower", "Upper", "Symbols", "Numpad"};
    GuiKeyboardMode m = (GuiKeyboardMode)((egui_keyboard_get_mode(&g_ctx, g_kb) + 1) % 4);
    egui_keyboard_set_mode(&g_ctx, g_kb, m);
    demo_status("Mode: %s", k_names[m]);
}

static void build_demo(GuiIdx body)
{
    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    g_in = demo_node(row, TAG_INPUT, CLS_GROW);
    egui_input_bind(&g_ctx, g_in, g_in_buf, sizeof(g_in_buf), "Tap keys below...");
    GuiIdx mb = demo_btn(row, CLS_PRIMARY, "Mode", on_mode_btn);
    egui_set_size(&g_ctx, mb, 58, 26);

    g_kb = demo_node(body, TAG_KEYBOARD, CLS_GROW);
    egui_set_size(&g_ctx, g_kb, 308, 128);
    egui_keyboard_configure(&g_ctx, g_kb, EGUI_KB_LOWER, g_in);
    egui_keyboard_set_callbacks(&g_ctx, g_kb, on_kb_key, on_kb_submit);
    demo_status("Target buffer: \"%s\"", g_in_buf);
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Keyboard (TAG_KEYBOARD)", build_demo, NULL);
}
