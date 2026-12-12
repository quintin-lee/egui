/*
 * examples/main.c - demo page: toolbar, chips, card, modal, focus ring.
 * Build for the simulator (default) or an MCU port by linking one port_*.c.
 */
#include "egui.h"
#include "font_ui.h"
#include "ui_style.h"
#include "ui_style_dark.h"

#include <SDL2/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

GuiCtx    g_ctx;
GuiColor  g_tiles[2][320 * EGUI_TILE_H];
GuiColor *g_tile_bufs[2];
bool      g_dark;             /* live stylesheet: g_ui_sheet / g_dark_sheet */

static GuiIdx g_modal, g_fill, g_slider_track, g_slider_label, g_status_led;
static int    g_level = 40;

void egui_demo_toggle_theme(void);

/* supplied by port/port_sdl2.c (or a port_*.c for an MCU target) */
int  sim_init(int headless, int frames);
void sim_present(void);
void sim_shutdown(void);
void sim_dump(const char *path);
GuiHal sim_hal(void);
int  sim_poll(GuiCtx *ctx, int *redraw);
int sim_poll(GuiCtx *ctx, int *redraw);

static void apply_level(void)
{
    GuiNode *n = &g_ctx.nodes[g_fill];
    int16_t track_w = g_ctx.nodes[g_slider_track].w; /* the card's content width */
    n->w = (int16_t)(track_w * g_level / 100);
    if (n->w < 6) n->w = 6;
    n->reserved |= EGUI_SIZE_PINNED; /* survives a relayout */
    egui_invalidate_node(&g_ctx, g_fill);
    char buf[24];
    snprintf(buf, sizeof(buf), "%d%%", g_level);
    egui_set_text(&g_ctx, g_slider_label, buf);
}

static void on_save(GuiIdx node, void *user)
{
    (void)node; (void)user;
    GuiNode *sb = &g_ctx.nodes[g_status_led];
    uint16_t cls = sb->class_mask;
    sb->class_mask = (uint16_t)((cls & ~(uint16_t)CLS_STATUS_OFF) | CLS_STATUS_OK);
    egui_invalidate_node(&g_ctx, g_status_led);
}

static void on_modal_close(GuiIdx node, void *user)
{
    (void)user;
    GuiNode *m = &g_ctx.nodes[g_modal];
    m->class_mask &= (uint16_t)~CLS_SHOWN;
    m->dirty = DIRTY_LAYOUT | DIRTY_PAINT;
    g_ctx.relayout = true;
    egui_invalidate(&g_ctx, (GuiRect){0, 0, 319, 239});
}

static void on_dialog(GuiIdx node, void *user)
{
    (void)node; (void)user;
    GuiNode *m = &g_ctx.nodes[g_modal];
    m->class_mask |= CLS_SHOWN;
    g_ctx.relayout = true;
    egui_invalidate(&g_ctx, (GuiRect){0, 0, 319, 239});
}

static void on_level_down(GuiIdx node, void *user)
{
    (void)node; (void)user;
    if (g_level > 0) g_level -= 10;
    apply_level();
}

static void on_level_up(GuiIdx node, void *user)
{
    (void)node; (void)user;
    if (g_level < 100) g_level += 10;
    apply_level();
}

static void build_ui(void)
{
    egui_init(&g_ctx, sim_hal(), &g_ui_sheet);
    g_ctx.font = &g_font_ui;

    GuiIdx screen = egui_add_node(&g_ctx, EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);
    GuiIdx bar    = egui_add_node(&g_ctx, screen, TAG_BOX, CLS_TOOLBAR);
    GuiIdx title  = egui_add_node(&g_ctx, bar, TAG_LABEL, CLS_TITLE);
    g_ctx.nodes[title].text = "eGUI";
    GuiIdx t1 = egui_add_node(&g_ctx, bar, TAG_BTN, CLS_PRIMARY);
    g_ctx.nodes[t1].text = "Save";
    g_ctx.nodes[t1].on_click = on_save;

    GuiIdx card = egui_add_node(&g_ctx, screen, TAG_BOX, CLS_CARD);
    GuiIdx row  = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    g_status_led   = egui_add_node(&g_ctx, row, TAG_BOX, CLS_STATUS_OFF);
    GuiIdx led_txt= egui_add_node(&g_ctx, row, TAG_LABEL, CLS_STATUS_TEXT);
    g_ctx.nodes[led_txt].text = "link up";
    g_slider_label = egui_add_node(&g_ctx, card, TAG_LABEL, CLS_DIM);

    g_slider_track = egui_add_node(&g_ctx, card, TAG_LABEL, CLS_SLIDER_TRACK);
    g_fill = egui_add_node(&g_ctx, card, TAG_BOX, CLS_SLIDER_FILL);

    GuiIdx btns = egui_add_node(&g_ctx, card, TAG_BOX, CLS_ROW);
    GuiIdx minus = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    g_ctx.nodes[minus].text = "-";
    g_ctx.nodes[minus].on_click = on_level_down;
    GuiIdx plus = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    g_ctx.nodes[plus].text = "+";
    g_ctx.nodes[plus].on_click = on_level_up;
    GuiIdx dlg = egui_add_node(&g_ctx, btns, TAG_BTN, CLS_CHIP);
    g_ctx.nodes[dlg].text = "Dialog";
    g_ctx.nodes[dlg].on_click = on_dialog;

    g_modal = egui_add_node(&g_ctx, screen, TAG_BOX, CLS_MODAL);
    GuiIdx mt = egui_add_node(&g_ctx, g_modal, TAG_LABEL, CLS_TITLE);
    g_ctx.nodes[mt].text = "Confirm";
    GuiIdx ok = egui_add_node(&g_ctx, g_modal, TAG_BTN, CLS_PRIMARY);
    g_ctx.nodes[ok].text = "OK";
    g_ctx.nodes[ok].on_click = on_modal_close;

    g_tile_bufs[0] = g_tiles[0];
    g_tile_bufs[1] = g_tiles[1];

    egui_layout(&g_ctx);          /* measures the track before sizing the fill */
    apply_level();
    egui_layout(&g_ctx);
    egui_invalidate(&g_ctx, (GuiRect){0, 0, 319, 239});
}

/* overrides the port's weak stub so the D key switches the live sheet */
void egui_demo_toggle_theme(void)
{
    g_dark = !g_dark;
    g_ctx.sheet = g_dark ? &g_dark_sheet : &g_ui_sheet;
    g_ctx.relayout = true;
    egui_invalidate(&g_ctx, (GuiRect){0, 0, 319, 239});
}

int sim_run(GuiCtx *ctx, int frames)
{
    int redraw = 1; /* build_ui() invalidated the whole screen */
    for (int i = 0; frames <= 0 || i < frames; i++) {
        if (!sim_poll(ctx, &redraw)) return 0;
        if (redraw) {
            egui_render_frame(ctx, g_tile_bufs);
            sim_present();
        }
        redraw = 0;
        SDL_Delay(16);
    }
    return 0;
}

int main(int argc, char **argv)
{
    int headless = 0, frames = 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
    }
    if (headless && !dump) dump = "egui_frame.ppm";
    if (sim_init(headless, frames) != 0) return 1;
    build_ui();

    if (headless) {
        egui_render_frame(&g_ctx, g_tile_bufs);
        sim_dump(dump);
        sim_shutdown();
        return 0;
    }
    sim_run(&g_ctx, frames);
    sim_shutdown();
    return 0;
}
