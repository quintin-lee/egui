/*
 * port_esp32.c - ESP32 / ESP32-S3 with an ESP-IDF LCD panel + DMA ping-pong.
 *
 * Uses two internal DMA-capable tile buffers rotated by eGUI (`buf_idx ^= 1`)
 * and a binary FreeRTOS semaphore posted from `on_color_trans_done` so CPU
 * tile rasterization overlaps cleanly with SPI / LCD-CAM DMA transfers.
 * Requires ESP-IDF headers when built without EGUI_PORT_ESP32_STUB.
 */
#include "egui/egui.h"

#ifdef EGUI_PORT_ESP32_STUB
static GuiColor s_stub_tile0[320 * EGUI_TILE_H];
static GuiColor s_stub_tile1[320 * EGUI_TILE_H];
static GuiColor *s_stub_ptrs[2] = { s_stub_tile0, s_stub_tile1 };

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
GuiColor **egui_port_tile_bufs(void);

GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = 320;
    hal.screen_h = 240;
    hal.flush_cb = stub_flush;
    hal.fill_rect_cb = stub_fill;
    return hal;
}

GuiColor **egui_port_tile_bufs(void)
{
    return s_stub_ptrs;
}
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

#define ESP32_LCD_W 320
#define ESP32_LCD_H 240

extern esp_lcd_panel_handle_t g_panel;

static SemaphoreHandle_t s_flush_done;
static GuiColor *s_dma_tiles[2];
static volatile bool s_dma_inflight;

bool egui_port_on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                   esp_lcd_panel_io_event_data_t *edata, void *user_ctx);
void egui_port_init(void);
GuiColor **egui_port_tile_bufs(void);
GuiHal egui_port_hal(void);
int egui_port_main(void);

bool IRAM_ATTR egui_port_on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                             esp_lcd_panel_io_event_data_t *edata,
                                             void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    s_dma_inflight = false;
    if (s_flush_done) {
        (void)xSemaphoreGiveFromISR(s_flush_done, &woken);
    }
    return woken == pdTRUE;
}

void egui_port_init(void)
{
    if (!s_flush_done) {
        s_flush_done = xSemaphoreCreateBinary();
        if (!s_flush_done) return;
        (void)xSemaphoreGive(s_flush_done);
    }
    size_t tile_bytes = (size_t)ESP32_LCD_W * (size_t)EGUI_TILE_H * sizeof(GuiColor);
    for (int i = 0; i < 2; i++) {
        if (!s_dma_tiles[i]) {
            s_dma_tiles[i] = (GuiColor *)heap_caps_malloc(
                tile_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
            if (!s_dma_tiles[i]) {
                for (int j = 0; j < i; j++) {
                    heap_caps_free(s_dma_tiles[j]);
                    s_dma_tiles[j] = NULL;
                }
                return;
            }
        }
    }
}

GuiColor **egui_port_tile_bufs(void)
{
    return (s_dma_tiles[0] && s_dma_tiles[1]) ? s_dma_tiles : NULL;
}

static void panel_flush_tile(const GuiRect *area, const GuiColor *pixels)
{
    if (!g_panel || !area || !pixels || !s_flush_done) return;
    /* Wait only for the previous DMA transfer so CPU overlaps the next tile. */
    if (xSemaphoreTake(s_flush_done, portMAX_DELAY) != pdTRUE) return;
    s_dma_inflight = true;
    if (esp_lcd_panel_draw_bitmap(g_panel, area->x1, area->y1,
                                  area->x2 + 1, area->y2 + 1, pixels) != ESP_OK) {
        s_dma_inflight = false;
        (void)xSemaphoreGive(s_flush_done);
    }
}

GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = ESP32_LCD_W;
    hal.screen_h = ESP32_LCD_H;
    hal.flush_cb = panel_flush_tile;
    hal.fill_rect_cb = NULL;
    return hal;
}

int egui_port_main(void)
{
    egui_port_init();
    return 0;
}
#endif