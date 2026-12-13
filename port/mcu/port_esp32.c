/*
 * port_esp32.c - ESP32 / ESP32-S3 with an ESP-IDF LCD panel.
 *
 * flush_cb pulls the tile through the panel IO driver; on S3/P4 the PPA or the
 * LCD CAM DMA path can accelerate the copy. Requires ESP-IDF headers, so it
 * compiles only on the toolchain that ships them.
 */
#include "egui/egui.h"

#ifdef EGUI_PORT_ESP32_STUB
static void stub_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    (void)buf; (void)stride; (void)r; (void)c;
}
static void stub_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}
GuiHal egui_port_hal(void);

GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = 320;
    hal.screen_h = 240;
    hal.flush_cb = stub_flush;
    hal.fill_rect_cb = stub_fill;
    return hal;
}
#else
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

esp_lcd_panel_handle_t g_panel;

static void panel_flush_tile(const GuiRect *area, const GuiColor *pixels)
{
    if (!g_panel || !area || !pixels) return;
    (void)esp_lcd_panel_draw_bitmap(g_panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, pixels);
}

GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = 320;
    hal.screen_h = 240;
    hal.flush_cb = panel_flush_tile;
    hal.fill_rect_cb = NULL;
    return hal;
}

int egui_port_main(void)
{
    return 0;
}
#endif