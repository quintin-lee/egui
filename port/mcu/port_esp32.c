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

/** Syntax-only fill_rect stub for ESP32 stub builds. */
static void stub_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    (void)buf; (void)stride; (void)r; (void)c;
}
/** Syntax-only tile flush stub for ESP32 stub builds. */
static void stub_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}
GuiHal egui_port_hal(void);
GuiColor **egui_port_tile_bufs(void);

/** Return the stub GuiHal configured for a 320x240 ESP32 display. */
GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = 320;
    hal.screen_h = 240;
    hal.flush_cb = stub_flush;
    hal.fill_rect_cb = stub_fill;
    return hal;
}

/** Return the stub ping-pong tile buffers sized for 320xEGUI_TILE_H. */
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
static volatile uint32_t s_dma_timeouts;

bool egui_port_on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                   esp_lcd_panel_io_event_data_t *edata, void *user_ctx);
void egui_port_init(void);
GuiColor **egui_port_tile_bufs(void);
GuiHal egui_port_hal(void);
int egui_port_main(void);

/** ESP-IDF panel I/O DMA completion callback signaling the binary semaphore from ISR. */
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

/** Allocate FreeRTOS flush semaphore and internal DMA-capable ping-pong tile buffers. */
void egui_port_init(void)
{
    bool created_sem = false;
    if (!s_flush_done) {
        s_flush_done = xSemaphoreCreateBinary();
        if (!s_flush_done) return;
        (void)xSemaphoreGive(s_flush_done);
        created_sem = true;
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
#ifdef vSemaphoreDelete
                if (created_sem && s_flush_done) {
                    vSemaphoreDelete(s_flush_done);
                    s_flush_done = NULL;
                }
#else
                (void)created_sem;
#endif
                return;
            }
        }
    }
}

/** Return the two DMA-capable tile scratch buffer pointers, or NULL if uninitialized. */
GuiColor **egui_port_tile_bufs(void)
{
    return (s_dma_tiles[0] && s_dma_tiles[1]) ? s_dma_tiles : NULL;
}

/** GuiHal::flush_cb: wait on prior panel DMA completion and submit esp_lcd_panel_draw_bitmap. */
static void panel_flush_tile(const GuiRect *area, const GuiColor *pixels)
{
    if (!g_panel || !area || !pixels || !s_flush_done) return;
    /* Wait only for the previous DMA transfer with a bounded timeout so a
     * stalled bus cannot deadlock the UI thread indefinitely. */
#ifdef pdMS_TO_TICKS
    uint32_t wait_ticks = (uint32_t)pdMS_TO_TICKS(100);
#else
    uint32_t wait_ticks = 100u;
#endif
    /* Retry waiting for the previous DMA transfer so a slow panel cannot overlap
     * buffers; if the bus remains stalled, keep s_dma_inflight set and drop the
     * new transfer rather than triggering CPU/DMA corruption. */
    bool acquired = false;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (xSemaphoreTake(s_flush_done, wait_ticks) == pdTRUE) {
            acquired = true;
            break;
        }
    }
    if (!acquired || s_dma_inflight) {
        s_dma_timeouts++;
        return;
    }
    s_dma_inflight = true;
    if (esp_lcd_panel_draw_bitmap(g_panel, area->x1, area->y1,
                                  area->x2 + 1, area->y2 + 1, pixels) != ESP_OK) {
        s_dma_inflight = false;
        (void)xSemaphoreGive(s_flush_done);
    }
}

/** Return the ESP32 GuiHal descriptor wired to async esp_lcd panel bitmap transfers. */
GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = ESP32_LCD_W;
    hal.screen_h = ESP32_LCD_H;
    hal.flush_cb = panel_flush_tile;
    hal.fill_rect_cb = NULL;
    return hal;
}

/** Minimal example entry point initializing ESP32 DMA resources. */
int egui_port_main(void)
{
    egui_port_init();
    return 0;
}
#endif