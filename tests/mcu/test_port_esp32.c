/* tests/mcu/test_port_esp32.c - tests non-stub DMA/ISR paths of port/mcu/port_esp32.c. */
#include "egui/egui.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

#include <stdio.h>
#include <stdlib.h>

extern esp_lcd_panel_handle_t g_panel;
bool egui_port_on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                   esp_lcd_panel_io_event_data_t *edata, void *user_ctx);
void egui_port_init(void);
GuiColor **egui_port_tile_bufs(void);
GuiHal egui_port_hal(void);
int egui_port_main(void);

struct MockSem {
    int count;
};

static struct MockSem g_sem_obj;
static int g_fake_panel_obj;
esp_lcd_panel_handle_t g_panel = &g_fake_panel_obj;

static int g_checks;
static int g_fail;

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static bool g_sem_create_fail;
static int g_alloc_fail_after = -1;
static int g_alloc_calls;
static int g_live_allocs;
static void *g_tracked_ptrs[4];

static int g_draw_calls;
static int g_draw_x1, g_draw_y1, g_draw_x2, g_draw_y2;
static const void *g_draw_data;
static esp_err_t g_draw_ret = ESP_OK;

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    if (g_sem_create_fail) return NULL;
    g_sem_obj.count = 0;
    return &g_sem_obj;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t xSemaphore)
{
    if (!xSemaphore) return pdFALSE;
    xSemaphore->count = 1;
    return pdTRUE;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t xSemaphore, uint32_t xBlockTime)
{
    (void)xBlockTime;
    if (!xSemaphore || xSemaphore->count <= 0) return pdFALSE;
    xSemaphore->count = 0;
    return pdTRUE;
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t xSemaphore,
                                 BaseType_t *pxHigherPriorityTaskWoken)
{
    if (!xSemaphore) return pdFALSE;
    xSemaphore->count = 1;
    if (pxHigherPriorityTaskWoken) *pxHigherPriorityTaskWoken = pdTRUE;
    return pdTRUE;
}

void *heap_caps_malloc(size_t size, uint32_t caps)
{
    (void)caps;
    int idx = g_alloc_calls++;
    if (g_alloc_fail_after >= 0 && idx >= g_alloc_fail_after) {
        return NULL;
    }
    void *p = malloc(size);
    if (p) {
        for (int i = 0; i < 4; i++) {
            if (!g_tracked_ptrs[i]) {
                g_tracked_ptrs[i] = p;
                break;
            }
        }
        g_live_allocs++;
    }
    return p;
}

void heap_caps_free(void *ptr)
{
    if (!ptr) return;
    for (int i = 0; i < 4; i++) {
        if (g_tracked_ptrs[i] == ptr) {
            g_tracked_ptrs[i] = NULL;
            g_live_allocs--;
            break;
        }
    }
    free(ptr);
}

esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x_start, int y_start,
                                    int x_end, int y_end, const void *color_data)
{
    (void)panel;
    g_draw_calls++;
    g_draw_x1 = x_start;
    g_draw_y1 = y_start;
    g_draw_x2 = x_end;
    g_draw_y2 = y_end;
    g_draw_data = color_data;
    return g_draw_ret;
}

int main(void)
{
    /* 1. Semaphore creation failure */
    g_sem_create_fail = true;
    egui_port_init();
    CHECK(egui_port_tile_bufs() == NULL);
    GuiHal hal = egui_port_hal();
    CHECK(hal.screen_w == 320 && hal.screen_h == 240 && hal.flush_cb != NULL);
    GuiRect r = {0, 0, 15, 7};
    GuiColor dummy_px[16 * 8] = {0};
    hal.flush_cb(&r, dummy_px); /* safe no-op without semaphore */
    CHECK(g_draw_calls == 0);

    /* 2. Partial OOM on 2nd DMA tile buffer must free 1st buffer (zero leaks) */
    g_sem_create_fail = false;
    g_alloc_calls = 0;
    g_alloc_fail_after = 1;
    egui_port_init();
    CHECK(g_live_allocs == 0);
    CHECK(egui_port_tile_bufs() == NULL);

    /* 3. Normal init succeeds and allocates 2 distinct DMA tile buffers */
    g_alloc_calls = 0;
    g_alloc_fail_after = -1;
    CHECK(egui_port_main() == 0);
    GuiColor **bufs = egui_port_tile_bufs();
    CHECK(g_live_allocs == 2);
    CHECK(bufs != NULL && bufs[0] != NULL && bufs[1] != NULL && bufs[0] != bufs[1]);

    /* 4. Normal flush + ISR completion */
    hal.flush_cb(&r, bufs[0]);
    CHECK(g_draw_calls == 1 && g_draw_x1 == 0 && g_draw_y1 == 0 && g_draw_x2 == 16 &&
          g_draw_y2 == 8);
    CHECK(g_draw_data == bufs[0] && g_sem_obj.count == 0);
    CHECK(egui_port_on_color_trans_done(NULL, NULL, NULL));
    CHECK(g_sem_obj.count == 1);

    /* 5. esp_lcd_panel_draw_bitmap error must release semaphore immediately */
    g_draw_ret = ESP_FAIL;
    hal.flush_cb(&r, bufs[1]);
    CHECK(g_draw_calls == 2 && g_sem_obj.count == 1);
    g_draw_ret = ESP_OK;
    hal.flush_cb(&r, bufs[0]);
    CHECK(g_draw_calls == 3 && g_sem_obj.count == 0);
    CHECK(egui_port_on_color_trans_done(NULL, NULL, NULL));

    /* 6. NULL guards must not consume semaphore */
    hal.flush_cb(NULL, bufs[0]);
    hal.flush_cb(&r, NULL);
    g_panel = NULL;
    hal.flush_cb(&r, bufs[0]);
    CHECK(g_sem_obj.count == 1 && g_draw_calls == 3);

    /* Clean up allocated DMA tile buffers so ASan/LSan sees 0 leaks */
    for (int i = 0; i < 4; i++) {
        if (g_tracked_ptrs[i]) heap_caps_free(g_tracked_ptrs[i]);
    }
    CHECK(g_live_allocs == 0);

    if (g_fail == 0) {
        printf("PASSED: %d ESP32 port checks, 0 failures\n", g_checks);
        return 0;
    }
    printf("FAILED: %d of %d ESP32 port checks\n", g_fail, g_checks);
    return 1;
}
