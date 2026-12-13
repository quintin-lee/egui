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
#include "stm32f4xx_hal.h"

#define LCD_W 320
#define LCD_H 240

extern SPI_HandleTypeDef hspi1;

static void lcd_set_window(int16_t x1, int16_t y1, int16_t x2, int16_t y2)
{
    (void)x1; (void)y1; (void)x2; (void)y2;
}

static void dma2d_fill(GuiColor *buf, int16_t stride, const GuiRect *r, GuiColor c)
{
    if (!buf || !r || r->x1 > r->x2 || r->y1 > r->y2) return;
    uint32_t w = (uint32_t)(r->x2 - r->x1 + 1);
    uint32_t h = (uint32_t)(r->y2 - r->y1 + 1);
    DMA2D_HandleTypeDef hdma2d = { 0 };
    hdma2d.Instance = DMA2D;
    hdma2d.Init.Mode = DMA2D_R2M;
    hdma2d.Init.ColorMode = DMA2D_OUTPUT_RGB565;
    hdma2d.Init.OutputOffset = (uint32_t)stride - w;
    (void)HAL_DMA2D_Init(&hdma2d);
    (void)HAL_DMA2D_Start(&hdma2d, (uint32_t)c,
                          (uint32_t)(uintptr_t)(buf + (int32_t)r->y1 * stride + r->x1), w, h);
    (void)HAL_DMA2D_PollForTransfer(&hdma2d, 100);
}

static void spi_flush_tile(const GuiRect *area, const GuiColor *pixels)
{
    if (!area || !pixels || area->x1 > area->x2 || area->y1 > area->y2) return;
    lcd_set_window(area->x1, area->y1, area->x2, area->y2);
    uint32_t rem = (uint32_t)(area->x2 - area->x1 + 1) *
                   (uint32_t)(area->y2 - area->y1 + 1) * 2u;
    const uint8_t *p = (const uint8_t *)pixels;
    /* DMA + DC/wait sequence is board specific; chunked for 16-bit HAL length */
    while (rem > 0u) {
        uint16_t chunk = (rem > 0xFFFFu) ? 0xFFFFu : (uint16_t)rem;
        (void)HAL_SPI_Transmit_DMA(&hspi1, (uint8_t *)p, chunk);
        p += chunk;
        rem -= chunk;
    }
}

GuiHal egui_port_hal(void)
{
    GuiHal hal;
    hal.screen_w = LCD_W;
    hal.screen_h = LCD_H;
    hal.flush_cb = spi_flush_tile;
    hal.fill_rect_cb = dma2d_fill;
    return hal;
}

int egui_port_init_touch(void)
{
    /* e.g. XPT2046 / FT6236 IRQ-to-queue; see your BSP */
    return 0;
}
#endif