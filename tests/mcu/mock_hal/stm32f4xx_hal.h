#ifndef MOCK_STM32F4XX_HAL_H
#define MOCK_STM32F4XX_HAL_H

#include <stdint.h>

typedef struct {
    int instance_id;
} SPI_HandleTypeDef;

typedef enum {
    HAL_OK = 0,
    HAL_ERROR = 1
} HAL_StatusTypeDef;

typedef struct {
    uint32_t Mode;
    uint32_t ColorMode;
    uint32_t OutputOffset;
} DMA2D_InitTypeDef;

typedef struct {
    uintptr_t Instance;
    DMA2D_InitTypeDef Init;
} DMA2D_HandleTypeDef;

#define DMA2D               ((uintptr_t)0x4002B000u)
#define DMA2D_R2M           0x00030000u
#define DMA2D_OUTPUT_RGB565 0x00000002u

HAL_StatusTypeDef HAL_SPI_Transmit_DMA(SPI_HandleTypeDef *hspi, uint8_t *pData, uint16_t Size);
HAL_StatusTypeDef HAL_DMA2D_Init(DMA2D_HandleTypeDef *hdma2d);
HAL_StatusTypeDef HAL_DMA2D_Start(DMA2D_HandleTypeDef *hdma2d, uint32_t pdata,
                                  uint32_t DstAddress, uint32_t Width, uint32_t Height);
HAL_StatusTypeDef HAL_DMA2D_PollForTransfer(DMA2D_HandleTypeDef *hdma2d, uint32_t Timeout);
void __WFI(void);

#endif
