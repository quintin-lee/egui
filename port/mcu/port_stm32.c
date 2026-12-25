/*
 * port_stm32.c - STM32F4/F7/H7 + SPI/RGB panel.
 *
 * Structure of a real integration (HAL calls kept explicit, no BSP layered on
 * top so the whole flow stays visible):
 *   flush_cb     -> sets the LCD GRAM window for `area`, then streams the tile
 *                   over SPI (or over the RGB i80/DBI interface on F4 LTDC
 *                   panels) with DMA; the CPU is free while DMA runs.
 *   fill_rect_cb -> DMA2D register-to-memory fill, ~20x cheaper than software.
 *
 * This file compiles with gcc -fsyntax-only under __ARM_EABI__/stub headers to
 * prove the port wiring typechecks; build it for real with the vendor HAL.
 */
#include "egui/egui.h"

#include <stdint.h>

#ifdef EGUI_PORT_STM32_STUB
/* Syntax-only stub so the port can be checked without the vendor HAL. */
static GuiColor s_stub_tile0[320 * EGUI_TILE_H];
static GuiColor s_stub_tile1[320 * EGUI_TILE_H];
static GuiColor *s_stub_ptrs[2] = {s_stub_tile0, s_stub_tile1};

/** Syntax-only fill_rect stub for STM32 stub builds. */
static void stub_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    (void)buf;
    (void)stride;
    (void)r;
    (void)c;
}
/** Syntax-only tile flush stub for STM32 stub builds. */
static void stub_flush(const GuiRect *area, const GuiColor *pixels)
{
    (void)area;
    (void)pixels;
}
GuiHal egui_port_hal(void);
GuiColor **egui_port_tile_bufs(void);

/** Return the stub GuiHal configured for a 320x240 STM32 display. */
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
#include "stm32f4xx_hal.h"
#include <stddef.h>

#define LCD_W 320
#define LCD_H 240

extern SPI_HandleTypeDef hspi1;

#if defined(_MSC_VER)
__declspec(align(32)) static GuiColor s_dma_tile0[LCD_W * EGUI_TILE_H];
__declspec(align(32)) static GuiColor s_dma_tile1[LCD_W * EGUI_TILE_H];
#else
_Alignas(32) static GuiColor s_dma_tile0[LCD_W * EGUI_TILE_H];
_Alignas(32) static GuiColor s_dma_tile1[LCD_W * EGUI_TILE_H];
#endif
static GuiColor *s_dma_ptrs[2] = {s_dma_tile0, s_dma_tile1};
static volatile uint8_t s_spi_dma_busy;
static const uint8_t *volatile s_spi_rem_ptr;
static volatile uint32_t s_spi_rem_bytes;

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi);
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi);
GuiColor **egui_port_tile_bufs(void);
GuiHal egui_port_hal(void);
int egui_port_init_touch(void);

static inline void stm32_dcache_clean(const void *addr, uint32_t bytes)
{
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    uintptr_t start = (uintptr_t)addr & ~(uintptr_t)31u;
    uintptr_t end = ((uintptr_t)addr + bytes + 31u) & ~(uintptr_t)31u;
    SCB_CleanDCache_by_Addr((uint32_t *)start, (int32_t)(end - start));
#else
    (void)addr;
    (void)bytes;
#endif
}

static inline void stm32_dcache_clean_invalidate(void *addr, uint32_t bytes)
{
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    uintptr_t start = (uintptr_t)addr & ~(uintptr_t)31u;
    uintptr_t end = ((uintptr_t)addr + bytes + 31u) & ~(uintptr_t)31u;
    SCB_CleanInvalidateDCache_by_Addr((uint32_t *)start, (int32_t)(end - start));
#else
    (void)addr;
    (void)bytes;
#endif
}

static inline void stm32_wait_irq(void)
{
#if defined(__arm__) || defined(__thumb__)
    __disable_irq();
    if (s_spi_dma_busy) {
        __DSB();
        __WFI();
    }
    __enable_irq();
#else
    __WFI();
#endif
}

/** Program the panel GRAM column/page address window via DBI/SPI commands (BSP hook). */
static void lcd_set_window(int16_t x1, int16_t y1, int16_t x2, int16_t y2)
{
    (void)x1;
    (void)y1;
    (void)x2;
    (void)y2;
}

/** Assert or release the SPI LCD chip-select GPIO line (BSP hook). */
static void lcd_cs_set(bool active)
{
    (void)active;
}

/** HAL SPI DMA completion ISR continuation splitting >64 KB chunks and releasing CS. */
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi != &hspi1) return;
    if (s_spi_rem_bytes > 0u) {
        uint16_t chunk = (s_spi_rem_bytes > 0xFFFFu) ? 0xFFFFu : (uint16_t)s_spi_rem_bytes;
        const uint8_t *cur = s_spi_rem_ptr;
        s_spi_rem_ptr += chunk;
        s_spi_rem_bytes -= chunk;
        if (HAL_SPI_Transmit_DMA(&hspi1, (uint8_t *)(uintptr_t)cur, chunk) != HAL_OK) {
            s_spi_rem_bytes = 0u;
            lcd_cs_set(false);
            s_spi_dma_busy = 0u;
        }
    } else {
        lcd_cs_set(false);
        s_spi_dma_busy = 0u;
    }
}

/** HAL SPI DMA error callback: abort remaining chunks, release CS, and unblock waiter. */
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi != &hspi1) return;
    s_spi_rem_bytes = 0u;
    s_spi_rem_ptr = NULL;
    lcd_cs_set(false);
    s_spi_dma_busy = 0u;
}

/** Software fallback fill used when DMA2D color mode is unavailable or HAL fails. */
static void stm32_sw_fill_rect(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    int16_t x1 = (r->x1 < 0) ? 0 : r->x1;
    int16_t x2 = (r->x2 >= stride) ? (int16_t)(stride - 1) : r->x2;
    if (x1 > x2 || r->y1 < 0 || r->y1 > r->y2) return;
    for (int32_t y = r->y1; y <= r->y2; y++) {
        GuiColor *row = buf + y * stride + x1;
        for (int32_t x = x1; x <= x2; x++)
            *row++ = c;
    }
}

/** GuiHal::fill_rect_cb using STM32 DMA2D register-to-memory fill with SW fallback. */
static void dma2d_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    if (!buf || !r || stride <= 0 || r->x1 > r->x2 || r->y1 > r->y2) return;
#if EGUI_COLOR_DEPTH == 32 && !defined(DMA2D_OUTPUT_ARGB8888)
    stm32_sw_fill_rect(buf, stride, r, c);
    return;
#else
    uint32_t w = (uint32_t)(r->x2 - r->x1 + 1);
    uint32_t h = (uint32_t)(r->y2 - r->y1 + 1);
    if ((uint32_t)stride < w) return;
    GuiColor *dst = buf + (int32_t)r->y1 * stride + r->x1;
    uint32_t span_bytes =
        (uint32_t)((size_t)(h - 1u) * (size_t)stride + w) * (uint32_t)sizeof(GuiColor);
    stm32_dcache_clean_invalidate(dst, span_bytes);
    DMA2D_HandleTypeDef hdma2d = {0};
    hdma2d.Instance = DMA2D;
    hdma2d.Init.Mode = DMA2D_R2M;
#if EGUI_COLOR_DEPTH == 32
    hdma2d.Init.ColorMode = DMA2D_OUTPUT_ARGB8888;
#else
    hdma2d.Init.ColorMode = DMA2D_OUTPUT_RGB565;
#endif
    hdma2d.Init.OutputOffset = (uint32_t)stride - w;
    if (HAL_DMA2D_Init(&hdma2d) != HAL_OK ||
        HAL_DMA2D_Start(&hdma2d, (uint32_t)c, (uint32_t)(uintptr_t)dst, w, h) != HAL_OK ||
        HAL_DMA2D_PollForTransfer(&hdma2d, 100) != HAL_OK) {
        stm32_sw_fill_rect(buf, stride, r, c);
        return;
    }
    stm32_dcache_clean_invalidate(dst, span_bytes);
#endif
}

/** GuiHal::flush_cb: wait on prior SPI DMA upload and launch async DMA for @p area. */
static void spi_flush_tile(const GuiRect *area, const GuiColor *pixels)
{
    if (!area || !pixels || area->x1 > area->x2 || area->y1 > area->y2) return;
    /* Wait only for any prior DMA upload; next tile is already rasterizing in alternate buffer. */
    while (s_spi_dma_busy) {
        stm32_wait_irq();
    }
    lcd_set_window(area->x1, area->y1, area->x2, area->y2);
    lcd_cs_set(true);
    uint32_t total = (uint32_t)(area->x2 - area->x1 + 1) * (uint32_t)(area->y2 - area->y1 + 1) *
                     (uint32_t)sizeof(GuiColor);
    stm32_dcache_clean(pixels, total);
    uint16_t first = (total > 0xFFFFu) ? 0xFFFFu : (uint16_t)total;
    const uint8_t *p = (const uint8_t *)pixels;
    s_spi_rem_ptr = p + first;
    s_spi_rem_bytes = total - first;
    s_spi_dma_busy = 1u;
    if (HAL_SPI_Transmit_DMA(&hspi1, (uint8_t *)(uintptr_t)p, first) != HAL_OK) {
        s_spi_rem_bytes = 0u;
        lcd_cs_set(false);
        s_spi_dma_busy = 0u;
    }
}

/** Return the two DMA-accessible static ping-pong tile buffers. */
GuiColor **egui_port_tile_bufs(void)
{
    return s_dma_ptrs;
}

/** Return the STM32 GuiHal descriptor wired to SPI DMA flush and DMA2D rect fill. */
GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = LCD_W;
    hal.screen_h = LCD_H;
    hal.flush_cb = spi_flush_tile;
    hal.fill_rect_cb = dma2d_fill;
    return hal;
}

/** Initialize the board touch controller (XPT2046/FT6236 BSP hook). */
int egui_port_init_touch(void)
{
    /* e.g. XPT2046 / FT6236 IRQ-to-queue; see your BSP */
    return 0;
}
#endif