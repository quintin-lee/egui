/* demo_progress.c - TAG_PROGRESS determinate and animated progress bars. */
#include "demo_common.h"

static GuiIdx g_prog_manual = EGUI_NULL_IDX;
static GuiIdx g_prog_auto = EGUI_NULL_IDX;
static GuiIdx g_auto_btn = EGUI_NULL_IDX;
static int g_val = 45;
static int g_auto_val = 20;
static bool g_auto_on = true;
static uint32_t g_accum = 0;

static void sync_manual(void)
{
    egui_set_value(&g_ctx, g_prog_manual, (int16_t)g_val);
    demo_status("Manual: %d%%  Auto: %d%%", g_val, g_auto_val);
}

static void on_dec(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_val = (g_val >= 10) ? g_val - 10 : 0;
    sync_manual();
}
static void on_inc(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_val = (g_val <= 90) ? g_val + 10 : 100;
    sync_manual();
}

static void on_toggle_auto(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_auto_on = !g_auto_on;
    egui_set_text(&g_ctx, g_auto_btn, g_auto_on ? "Pause Auto" : "Resume Auto");
}

static void on_tick(uint32_t dt_ms)
{
    if (!g_auto_on) return;
    g_accum += dt_ms;
    if (g_accum >= 80u) {
        g_accum -= 80u;
        g_auto_val = (g_auto_val + 2) % 102;
        if (g_auto_val > 100) g_auto_val = 0;
        egui_set_value(&g_ctx, g_prog_auto, (int16_t)g_auto_val);
    }
}

static void build_demo(GuiIdx body)
{
    GuiIdx card = demo_node(body, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(card, CLS_DIM, "Manual Progress:");
    g_prog_manual = demo_node(card, TAG_PROGRESS, 0);
    egui_set_size(&g_ctx, g_prog_manual, 290, 14);
    egui_set_range(&g_ctx, g_prog_manual, 0, 100, (int16_t)g_val, 1);

    demo_label(card, CLS_DIM, "Animated Stream Progress:");
    g_prog_auto = demo_node(card, TAG_PROGRESS, 0);
    egui_set_size(&g_ctx, g_prog_auto, 290, 14);
    egui_set_range(&g_ctx, g_prog_auto, 0, 100, (int16_t)g_auto_val, 1);

    GuiIdx row = demo_node(card, TAG_BOX, CLS_ROW);
    GuiIdx bd = demo_btn(row, 0, "-10%", on_dec);
    egui_set_size(&g_ctx, bd, 66, 26);
    GuiIdx bi = demo_btn(row, CLS_PRIMARY, "+10%", on_inc);
    egui_set_size(&g_ctx, bi, 66, 26);
    g_auto_btn = demo_btn(row, CLS_GROW, "Pause Auto", on_toggle_auto);
    egui_set_size(&g_ctx, g_auto_btn, 140, 26);
    sync_manual();
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Progress (TAG_PROGRESS)", build_demo, on_tick);
}
