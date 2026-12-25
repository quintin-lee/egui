/* demo_toast.c - Auto-dismissing toast notification overlay demo. */
#include "demo_common.h"

static void show_toast(GuiToastKind kind, const char *msg, const char *tag)
{
    egui_toast_show(&g_ctx, msg, kind, 1800u);
    demo_status("Toast [%s] shown", tag);
}

static void on_info(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_toast(EGUI_TOAST_INFO, "Firmware ready", "INFO");
}
static void on_ok(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_toast(EGUI_TOAST_SUCCESS, "Saved to flash!", "SUCCESS");
}
static void on_warn(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_toast(EGUI_TOAST_WARN, "Low battery (12%)", "WARN");
}
static void on_err(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_toast(EGUI_TOAST_ERROR, "CRC check failed!", "ERROR");
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW | CLS_CENTER);
    demo_label(card, CLS_DIM, "Tap a severity button (auto-hides in 1.8s):");

    GuiIdx r1 = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx b1 = demo_btn(r1, CLS_PRIMARY | CLS_GROW, "Info", on_info);
    egui_set_size(&g_ctx, b1, 120, 28);
    GuiIdx b2 = demo_btn(r1, CLS_ACCENT | CLS_GROW, "Success", on_ok);
    egui_set_size(&g_ctx, b2, 120, 28);

    GuiIdx r2 = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx b3 = demo_btn(r2, CLS_GROW, "Warn", on_warn);
    egui_set_size(&g_ctx, b3, 120, 28);
    GuiIdx b4 = demo_btn(r2, CLS_DANGER | CLS_GROW, "Error", on_err);
    egui_set_size(&g_ctx, b4, 120, 28);

    egui_toast_show(&g_ctx, "Saved to flash!", EGUI_TOAST_SUCCESS, 1800u);
    demo_status("Toast [SUCCESS] shown");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Toast Overlay", build_demo, NULL);
}
