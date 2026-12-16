/* demo_autocomplete.c - Anchored prompt autocomplete popup overlay. */
#include "demo_common.h"

static GuiIdx g_in = EGUI_NULL_IDX;
static char g_buf[64] = "/";

static const GuiAutoItem k_items[4] = {
    { "/status", "Show MCU health",   "/status ", 1 },
    { "/flash",  "Program binary",    "/flash ",  2 },
    { "/reboot", "Soft reset target", "/reboot",  3 },
    { "/help",   "List commands",     "/help",    4 },
};

static void on_ac_close(void *u)
{
    (void)u;
    demo_status("Autocomplete closed");
}

static void on_ac_select(uint16_t item_idx, const GuiAutoItem *item, void *u)
{
    (void)item_idx; (void)u;
    if (item && item->insert) {
        snprintf(g_buf, sizeof(g_buf), "%s", item->insert);
        egui_input_bind(&g_ctx, g_in, g_buf, sizeof(g_buf), "Type /command...");
        demo_status("Inserted: %s", item->label);
    }
}

static void open_ac(void)
{
    const GuiNode *n = &g_ctx.nodes[g_in];
    GuiRect anchor = { n->x, n->y, (int16_t)(n->x + n->w - 1), (int16_t)(n->y + n->h - 1) };
    egui_autocomplete_open(&g_ctx, g_in, anchor, "Slash Commands",
                           k_items, 4u, "", on_ac_select, on_ac_close);
}

static void on_trigger(GuiIdx n, void *u)
{
    (void)n; (void)u;
    open_ac();
    demo_status("Autocomplete (%u items)", (unsigned)egui_autocomplete_match_count(&g_ctx));
}

static void build_demo(GuiIdx body)
{
    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    g_in = demo_node(row, TAG_INPUT, CLS_GROW);
    egui_input_bind(&g_ctx, g_in, g_buf, sizeof(g_buf), "Type /command...");

    GuiIdx btn = demo_btn(row, CLS_PRIMARY, "Suggest", on_trigger);
    egui_set_size(&g_ctx, btn, 72, 26);

    egui_layout(&g_ctx);
    open_ac();
    demo_status("Autocomplete open (4 items)");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Autocomplete Overlay", build_demo, NULL);
}
