#include "adc_sensor.h"

HAL_StatusTypeDef ADC_SensorInit(ADC_HandleTypeDef *adc)
{
    GPIO_InitTypeDef pins = {0};
    pins.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2;
    pins.Mode = GPIO_MODE_ANALOG;
    HAL_GPIO_Init(GPIOA, &pins);
    return HAL_ADCEx_Calibration_Start(adc);
}

HAL_StatusTypeDef ADC_SensorRead(ADC_HandleTypeDef *adc, uint32_t channel, uint16_t *reading)
{
    ADC_ChannelConfTypeDef config = {0};
    HAL_StatusTypeDef result, stopped;
    config.Channel = channel;
    config.Rank = ADC_REGULAR_RANK_1;
    config.SamplingTime = ADC_SAMPLETIME_239CYCLES_5;
    result = HAL_ADC_ConfigChannel(adc, &config);
    if (result != HAL_OK) return result;
    result = HAL_ADC_Start(adc);
    if (result != HAL_OK) return result;
    result = HAL_ADC_PollForConversion(adc, 2);
    if (result == HAL_OK) *reading = (uint16_t)HAL_ADC_GetValue(adc);
    stopped = HAL_ADC_Stop(adc);
    return result == HAL_OK ? stopped : result;
}
