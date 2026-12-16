/* demo_dnd.c - Zero-malloc drag-and-drop framework with ghost preview. */
#include "demo_common.h"

static GuiIdx g_src_a = EGUI_NULL_IDX;
static GuiIdx g_src_b = EGUI_NULL_IDX;
static GuiIdx g_zone_todo = EGUI_NULL_IDX;
static GuiIdx g_zone_done = EGUI_NULL_IDX;
static GuiIdx g_todo_cnt_lbl = EGUI_NULL_IDX;
static GuiIdx g_done_cnt_lbl = EGUI_NULL_IDX;
static DemoText g_todo_slot, g_done_slot;
static int g_todo_cnt = 2, g_done_cnt = 0;

static void refresh_counts(void)
{
    demo_set_text_fmt(g_todo_cnt_lbl, &g_todo_slot, "Count: %d", g_todo_cnt);
    demo_set_text_fmt(g_done_cnt_lbl, &g_done_slot, "Count: %d", g_done_cnt);
}

static bool on_dnd(GuiIdx source, GuiIdx target, GuiDndEvent ev,
                   int16_t x, int16_t y, uint32_t payload_id,
                   void *payload_ptr, void *user)
{
    (void)source; (void)x; (void)y; (void)payload_ptr; (void)user;
    if (ev == EGUI_DND_MOVE) {
        return (target == g_zone_todo || target == g_zone_done);
    }
    if (ev == EGUI_DND_DROP) {
        if (target == g_zone_done) {
            if (g_todo_cnt > 0) g_todo_cnt--;
            g_done_cnt++;
            demo_status("Dropped Task #%u -> Done", (unsigned)payload_id);
        } else if (target == g_zone_todo) {
            if (g_done_cnt > 0) g_done_cnt--;
            g_todo_cnt++;
            demo_status("Dropped Task #%u -> Todo", (unsigned)payload_id);
        }
        refresh_counts();
    } else if (ev == EGUI_DND_CANCEL) {
        demo_status("Drag cancelled");
    }
    return false;
}

static void on_drag_press(GuiIdx n, void *u)
{
    (void)u;
    uint32_t pid = (n == g_src_a) ? 1u : 2u;
    const char *lbl = (n == g_src_a) ? "Task A" : "Task B";
    egui_dnd_begin(&g_ctx, n, pid, NULL, lbl, true);
    demo_status("Drag %s to Todo or Done", lbl);
}

static void build_demo(GuiIdx body)
{
    egui_dnd_set_handler(&g_ctx, on_dnd);

    GuiIdx src_row = demo_node(body, TAG_BOX, CLS_ROW);
    g_src_a = demo_btn(src_row, CLS_PRIMARY | CLS_GROW, "Drag: Task A", on_drag_press);
    egui_set_size(&g_ctx, g_src_a, 140, 30);
    g_src_b = demo_btn(src_row, CLS_ACCENT | CLS_GROW, "Drag: Task B", on_drag_press);
    egui_set_size(&g_ctx, g_src_b, 140, 30);

    GuiIdx drop_row = demo_node(body, TAG_BOX, CLS_ROW | CLS_GROW);
    g_zone_todo = demo_node(drop_row, TAG_BOX, CLS_CARD | CLS_CENTER | CLS_GROW);
    demo_label(g_zone_todo, 0, "Todo Zone");
    g_todo_cnt_lbl = demo_label(g_zone_todo, CLS_DIM, "Count: 2");

    g_zone_done = demo_node(drop_row, TAG_BOX, CLS_CARD | CLS_ACCENT | CLS_CENTER | CLS_GROW);
    demo_label(g_zone_done, 0, "Done Zone");
    g_done_cnt_lbl = demo_label(g_zone_done, CLS_DIM, "Count: 0");

    demo_status("Tap a Task and drag to a drop zone");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Drag & Drop", build_demo, NULL);
}
