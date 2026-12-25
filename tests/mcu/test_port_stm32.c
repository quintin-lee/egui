/* tests/mcu/test_port_stm32.c - tests non-stub DMA/ISR paths of port/mcu/port_stm32.c. */
#include "egui/egui.h"
#include "stm32f4xx_hal.h"

#include <stdio.h>
#include <string.h>

extern SPI_HandleTypeDef hspi1;
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi);
GuiColor **egui_port_tile_bufs(void);
GuiHal egui_port_hal(void);
int egui_port_init_touch(void);

SPI_HandleTypeDef hspi1 = {1};
static SPI_HandleTypeDef s_other_spi = {2};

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

static int g_spi_calls;
static uint16_t g_spi_sizes[8];
static const uint8_t *g_spi_ptrs[8];
static int g_spi_fail_on_call = -1;
static int g_wfi_calls;
static bool g_wfi_should_complete = true;

static int g_dma2d_inits;
static int g_dma2d_starts;
static int g_dma2d_polls;
static uint32_t g_dma2d_last_offset;
static uint32_t g_dma2d_last_w;
static uint32_t g_dma2d_last_h;

HAL_StatusTypeDef HAL_SPI_Transmit_DMA(SPI_HandleTypeDef *hspi, uint8_t *pData, uint16_t Size)
{
    if (hspi != &hspi1) return HAL_ERROR;
    int idx = g_spi_calls++;
    if (idx < 8) {
        g_spi_sizes[idx] = Size;
        g_spi_ptrs[idx] = pData;
    }
    if (g_spi_fail_on_call == idx) {
        return HAL_ERROR;
    }
    return HAL_OK;
}

HAL_StatusTypeDef HAL_DMA2D_Init(DMA2D_HandleTypeDef *hdma2d)
{
    g_dma2d_inits++;
    g_dma2d_last_offset = hdma2d->Init.OutputOffset;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_DMA2D_Start(DMA2D_HandleTypeDef *hdma2d, uint32_t pdata, uint32_t DstAddress,
                                  uint32_t Width, uint32_t Height)
{
    (void)hdma2d;
    (void)pdata;
    (void)DstAddress;
    g_dma2d_starts++;
    g_dma2d_last_w = Width;
    g_dma2d_last_h = Height;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_DMA2D_PollForTransfer(DMA2D_HandleTypeDef *hdma2d, uint32_t Timeout)
{
    (void)hdma2d;
    (void)Timeout;
    g_dma2d_polls++;
    return HAL_OK;
}

void __WFI(void)
{
    g_wfi_calls++;
    if (!g_wfi_should_complete || g_wfi_calls > 16) {
        g_fail++;
        fprintf(stderr, "FAIL: unexpected __WFI spin (calls=%d)\n", g_wfi_calls);
        return;
    }
    HAL_SPI_TxCpltCallback(&hspi1);
}

static void reset_mock_spi(void)
{
    g_spi_calls = 0;
    memset(g_spi_sizes, 0, sizeof(g_spi_sizes));
    memset(g_spi_ptrs, 0, sizeof(g_spi_ptrs));
    g_spi_fail_on_call = -1;
    g_wfi_calls = 0;
    g_wfi_should_complete = true;
}

int main(void)
{
    GuiHal hal = egui_port_hal();
    GuiColor **bufs = egui_port_tile_bufs();
    CHECK(hal.screen_w == 320 && hal.screen_h == 240);
    CHECK(hal.flush_cb != NULL && hal.fill_rect_cb != NULL);
    CHECK(bufs != NULL && bufs[0] != NULL && bufs[1] != NULL && bufs[0] != bufs[1]);
    CHECK(egui_port_init_touch() == 0);

    /* 1. Single-chunk DMA flush + foreign SPI callback ignored + busy-wait overlap */
    reset_mock_spi();
    GuiRect r1 = {0, 0, 319, 15};
    hal.flush_cb(&r1, bufs[0]);
    CHECK(g_spi_calls == 1 && g_spi_sizes[0] == 10240u);
    HAL_SPI_TxCpltCallback(&s_other_spi); /* must be ignored */
    hal.flush_cb(&r1, bufs[1]);           /* waits via __WFI -> completes first -> starts 2nd */
    CHECK(g_wfi_calls == 1 && g_spi_calls == 2);
    HAL_SPI_TxCpltCallback(&hspi1);

    /* 2. Multi-chunk (>65535 bytes) SPI DMA chaining */
    reset_mock_spi();
    GuiRect r_big = {0, 0, 319, 119}; /* 320*120*2 = 76800 bytes = 65535 + 11265 */
    hal.flush_cb(&r_big, bufs[0]);
    CHECK(g_spi_calls == 1 && g_spi_sizes[0] == 0xFFFFu);
    HAL_SPI_TxCpltCallback(&hspi1);
    CHECK(g_spi_calls == 2 && g_spi_sizes[1] == 76800u - 0xFFFFu);
    HAL_SPI_TxCpltCallback(&hspi1);

    /* 3. Initial HAL_SPI_Transmit_DMA failure must clear busy state immediately */
    reset_mock_spi();
    g_spi_fail_on_call = 0;
    g_wfi_should_complete = false;
    hal.flush_cb(&r1, bufs[0]);
    CHECK(g_spi_calls == 1);
    g_spi_fail_on_call = -1;
    hal.flush_cb(&r1, bufs[1]); /* must NOT enter __WFI */
    CHECK(g_wfi_calls == 0 && g_spi_calls == 2);
    HAL_SPI_TxCpltCallback(&hspi1);

    /* 4. Chained HAL_SPI_Transmit_DMA failure in ISR must clear busy & remaining bytes */
    reset_mock_spi();
    g_spi_fail_on_call = 1;
    g_wfi_should_complete = false;
    hal.flush_cb(&r_big, bufs[0]);
    HAL_SPI_TxCpltCallback(&hspi1); /* fails on 2nd chunk */
    CHECK(g_spi_calls == 2);
    g_spi_fail_on_call = -1;
    hal.flush_cb(&r1, bufs[1]); /* must NOT enter __WFI or re-send stale chunk */
    CHECK(g_wfi_calls == 0 && g_spi_calls == 3 && g_spi_sizes[2] == 10240u);
    HAL_SPI_TxCpltCallback(&hspi1);

    /* 5. NULL/invalid flush & DMA2D fill_rect guards */
    hal.flush_cb(NULL, bufs[0]);
    hal.flush_cb(&r1, NULL);
    GuiRect inv = {10, 5, 5, 5};
    hal.flush_cb(&inv, bufs[0]);

    static GuiColor dst[320 * 20];
    GuiRect fill_r = {10, 2, 29, 7}; /* w=20, h=6 */
    hal.fill_rect_cb(dst, 320, &fill_r, 0xF800u);
    CHECK(g_dma2d_inits == 1 && g_dma2d_starts == 1 && g_dma2d_polls == 1);
    CHECK(g_dma2d_last_offset == 300u && g_dma2d_last_w == 20u && g_dma2d_last_h == 6u);
    hal.fill_rect_cb(NULL, 320, &fill_r, 0u);
    hal.fill_rect_cb(dst, 320, NULL, 0u);
    hal.fill_rect_cb(dst, 320, &inv, 0u);

    if (g_fail == 0) {
        printf("PASSED: %d STM32 port checks, 0 failures\n", g_checks);
        return 0;
    }
    printf("FAILED: %d of %d STM32 port checks\n", g_fail, g_checks);
    return 1;
}
