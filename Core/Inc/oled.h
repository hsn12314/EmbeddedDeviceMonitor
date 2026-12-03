#ifndef OLED_H
#define OLED_H
#include "stm32f1xx_hal.h"
typedef struct {
    I2C_HandleTypeDef *i2c;
    uint16_t address;
} Oled;
HAL_StatusTypeDef OLED_Init(Oled *oled);
HAL_StatusTypeDef OLED_DrawTextSegment(Oled *oled, uint8_t page, uint8_t column, const char line[16]);
#endif
