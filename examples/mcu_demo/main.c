/*
 * examples/main.c - demo page: toolbar, chips, card, modal, focus ring.
 * Build for the simulator (default) or an MCU port by linking one port_*.c.
 */
#include "egui/egui.h"
#include "font_ui.h"
#include "sim_port.h"
#include "ui_style.h"
#include "ui_style_dark.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GuiCtx g_ctx;
GuiColor g_tiles[2][320 * EGUI_TILE_H];
GuiColor *g_tile_bufs[2];
bool g_dark; /* live stylesheet: g_ui_sheet / g_dark_sheet */

static GuiIdx g_modal, g_fill, g_slider_track, g_slider_label, g_status_led;
static int g_level = 40;

static void apply_level(void)
{
    const GuiNode *track = &g_ctx.nodes[g_slider_track];
    int16_t fw = (int16_t)(track->w * g_level / 100);
    if (fw < 8) fw = 8; /* keep the rounded cap visible */
    egui_set_size(&g_ctx, g_fill, fw, track->h);
    /* egui keeps the pointer, so it must outlive this call; alternate two
     * buffers so egui_set_text can still compare against the old string */
    static char bufs[2][8];
    static int cur;
    cur ^= 1;
    snprintf(bufs[cur], sizeof(bufs[cur]), "%d%%", g_level);
    egui_set_text(&g_ctx, g_slider_label, bufs[cur]);
}

static void on_save(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_remove_class(&g_ctx, g_status_led, CLS_STATUS_OFF);
    egui_add_class(&g_ctx, g_status_led, CLS_STATUS_OK);
}

static void on_modal_close(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_remove_class(&g_ctx, g_modal, CLS_SHOWN);
}

static void on_dialog(GuiIdx node, void *user)
{
    (void)node;
    (void)user;
    egui_add_class(&g_ctx, g_modal, CLS_SHOWN);
}

static void on_toggle_chip(GuiIdx node, void *user)
{
    (void)user;
    egui_toggle_state(&g_ctx, node, ST_CHECKED);
}

static void on_level_down(GuiIdx node, void *user)
{
    (void)node;
    int *lvl = (int *)user;
    if (*lvl > 0) *lvl -= 10;
    apply_level();
}

static void on_level_up(GuiIdx node, void *user)
{
    (void)node;
    int *lvl = (int *)user;
    if (*lvl < 100) *lvl += 10;
    apply_level();
}

static void build_ui(void)
{
    egui_init(&g_ctx, sim_hal(), &g_ui_sheet);
    egui_set_font(&g_ctx, &g_font_ui);
    egui_set_user_data(&g_ctx, &g_level);

    GuiIdx screen = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx bar = egui_add_node(&g_ctx, screen, TAG_BOX, CLS_TOOLBAR);
    GuiIdx title = egui_add_node(&g_ctx, bar, TAG_LABEL, CLS_TITLE);
    egui_set_text(&g_ctx, title, "eGUI");
    (void)egui_add_node(&g_ctx, bar, TAG_BOX, CLS_GROW); /* right-aligns Save */
    GuiIdx t1 = egui_add_node(&g_ctx, bar, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, t1, "Save");
    egui_set_on_click(&g_ctx, t1, on_save);

    GuiIdx card = egui_add_node(&g_ctx, screen, TAG_BOX, CLS_CARD);
    GuiIdx row = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    g_status_led = egui_add_node(&g_ctx, row, TAG_BOX, CLS_STATUS_OFF);
    GuiIdx led_txt = egui_add_node(&g_ctx, row, TAG_LABEL, CLS_STATUS_TEXT);
    egui_set_text(&g_ctx, led_txt, "link up");
    g_slider_label = egui_add_node(&g_ctx, card, TAG_LABEL, CLS_DIM);

    g_slider_track = egui_add_node(&g_ctx, card, TAG_LABEL, CLS_SLIDER_TRACK);
    g_fill = egui_add_node(&g_ctx, g_slider_track, TAG_BOX, CLS_SLIDER_FILL);

    GuiIdx btns = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    GuiIdx minus = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, minus, "-");
    egui_set_on_click(&g_ctx, minus, on_level_down);
    GuiIdx plus = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, plus, "+");
    egui_set_on_click(&g_ctx, plus, on_level_up);
    GuiIdx auto_btn = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, auto_btn, "Auto");
    egui_set_on_click(&g_ctx, auto_btn, on_toggle_chip);
    GuiIdx dlg = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    egui_set_text(&g_ctx, dlg, "Dialog");
    egui_set_on_click(&g_ctx, dlg, on_dialog);

    g_modal = egui_add_node(&g_ctx, screen, TAG_BOX, CLS_MODAL);
    GuiIdx mt = egui_add_node(&g_ctx, g_modal, TAG_LABEL, CLS_TITLE);
    egui_set_text(&g_ctx, mt, "Confirm");
    GuiIdx ok = egui_add_node(&g_ctx, g_modal, TAG_BTN, CLS_PRIMARY);
    egui_set_text(&g_ctx, ok, "OK");
    egui_set_on_click(&g_ctx, ok, on_modal_close);

    g_tile_bufs[0] = g_tiles[0];
    g_tile_bufs[1] = g_tiles[1];

    egui_layout(&g_ctx); /* measures the track before sizing the fill */
    apply_level();
    egui_layout(&g_ctx);
    egui_invalidate(&g_ctx, (GuiRect){0, 0, 319, 239});
}

/* registered via sim_set_theme_toggle_cb so the D key switches the live sheet */
static void egui_demo_toggle_theme(void)
{
    g_dark = !g_dark;
    egui_set_theme(&g_ctx, g_dark ? &g_dark_sheet : &g_ui_sheet);
}

static void demo_toggle_theme_cb(void *user)
{
    (void)user;
    egui_demo_toggle_theme();
}

static int sim_run(GuiCtx *ctx, int frames)
{
    int redraw = 1; /* build_ui() invalidated the whole screen */
    for (int i = 0; frames <= 0 || i < frames; i++) {
        if (!sim_poll(ctx, &redraw)) return 0;
        if (redraw) {
            egui_render_frame(ctx, g_tile_bufs);
            sim_present();
        }
        redraw = 0;
        sim_delay(16);
    }
    return 0;
}

int main(int argc, char **argv)
{
    int headless = 0, frames = 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless"))
            headless = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = argv[++i];
    }
    if (headless && !dump) dump = "egui_frame.ppm";
    if (sim_init(headless, frames) != 0) return 1;
    sim_set_theme_toggle_cb(demo_toggle_theme_cb, NULL);
    build_ui();

    if (headless) {
        egui_render_frame(&g_ctx, g_tile_bufs);
        /* scripted input for regression shots: --click X,Y taps (press +
         * release) in canvas pixels, --key tab|shift-tab|enter|space|d */
        for (int i = 1; i < argc; i++) {
            int x, y;
            if (!strcmp(argv[i], "--click") && i + 1 < argc &&
                sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
                egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true);
                egui_render_frame(&g_ctx, g_tile_bufs);
                egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, false);
            } else if (!strcmp(argv[i], "--press") && i + 1 < argc &&
                       sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
                egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true); /* held down */
            } else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
                const char *k = argv[++i];
                if (!strcmp(k, "tab"))
                    egui_input_focus_next(&g_ctx);
                else if (!strcmp(k, "shift-tab"))
                    egui_input_focus_prev(&g_ctx);
                else if (!strcmp(k, "enter")) {
                    egui_input_key(&g_ctx, EGUI_KEY_ENTER, true);
                    egui_render_frame(&g_ctx, g_tile_bufs);
                    egui_input_key(&g_ctx, EGUI_KEY_ENTER, false);
                } else if (!strcmp(k, "space")) {
                    egui_input_key(&g_ctx, EGUI_KEY_SPACE, true);
                    egui_render_frame(&g_ctx, g_tile_bufs);
                    egui_input_key(&g_ctx, EGUI_KEY_SPACE, false);
                } else if (!strcmp(k, "d"))
                    egui_demo_toggle_theme();
            }
            egui_render_frame(&g_ctx, g_tile_bufs);
        }
        sim_dump(dump);
        sim_shutdown();
        return 0;
    }
    sim_run(&g_ctx, frames);
    sim_shutdown();
    return 0;
}
