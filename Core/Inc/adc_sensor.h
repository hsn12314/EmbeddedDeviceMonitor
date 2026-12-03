#ifndef ADC_SENSOR_H
#define ADC_SENSOR_H
#include "stm32f1xx_hal.h"
HAL_StatusTypeDef ADC_SensorInit(ADC_HandleTypeDef *adc);
HAL_StatusTypeDef ADC_SensorRead(ADC_HandleTypeDef *adc, uint32_t channel, uint16_t *reading);
#endif
