/* demo_box.c - TAG_BOX flex container demo (row, column, wrap, cards). */
#include "demo_common.h"

static void build_demo(GuiIdx body)
{
    GuiIdx row = demo_node(body, TAG_BOX, CLS_ROW);
    GuiIdx c1 = demo_node(row, TAG_BOX, CLS_CARD | CLS_GROW);
    demo_label(c1, 0, "Card A");
    demo_label(c1, CLS_DIM, "grow = 1");

    GuiIdx c2 = demo_node(row, TAG_BOX, CLS_CARD | CLS_ACCENT | CLS_GROW);
    demo_label(c2, 0, "Card B");
    demo_label(c2, CLS_DIM, "accent");

    GuiIdx wrap = demo_node(body, TAG_BOX, CLS_CARD | CLS_ROW | CLS_WRAP);
    static const char *const k_tags[5] = { "Flex", "Row", "Wrap", "Gap", "Pad" };
    for (int i = 0; i < 5; i++) {
        GuiIdx pill = demo_node(wrap, TAG_BOX, CLS_ACCENT | CLS_PILL);
        demo_label(pill, 0, k_tags[i]);
    }

    GuiIdx col = demo_node(body, TAG_BOX, CLS_CARD | CLS_COL | CLS_GROW);
    demo_label(col, 0, "Column Box");
    demo_label(col, CLS_DIM, "flex-direction: column");
    demo_status("TAG_BOX: row / col / wrap / card");
}

int main(int argc, char **argv)
{
    return demo_run(argc, argv, "Box (TAG_BOX)", build_demo, NULL);
}
