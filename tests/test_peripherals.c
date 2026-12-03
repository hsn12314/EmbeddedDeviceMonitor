#include "adc_sensor.h"
#include "mpu6500.h"
#include "oled.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned configuration, adc_stops, adc_fails, oled_packets, imu_fails, wrong_range;
static uint8_t last_oled[17];
static unsigned last_oled_length;
static GPIO_TypeDef gpioa;
GPIO_TypeDef *GPIOA = &gpioa;

HAL_StatusTypeDef HAL_I2C_Mem_Read(I2C_HandleTypeDef *i2c, uint16_t address,
    uint16_t reg, uint16_t size, uint8_t *data, uint16_t length, uint32_t timeout)
{
    static const uint8_t axes[] = {0,1,0xFF,0xFF,0x80,0,0x12,0x34,0,4,0,5,0,6};
    (void)i2c;
    assert(size == 1 && timeout > 0);
    if (reg == 0x75) {
        assert(length == 1);
        if (address != 0xD2) return HAL_ERROR;
        data[0] = 0x70;
    } else if (reg == 0x1B) {
        assert(address == 0xD2 && length == 2);
        data[0] = 0;
        data[1] = wrong_range ? 0x08 : 0;
    } else {
        assert(reg == 0x3B && address == 0xD2 && length == sizeof(axes));
        if (imu_fails) return HAL_TIMEOUT;
        memcpy(data, axes, sizeof(axes));
    }
    return HAL_OK;
}

HAL_StatusTypeDef HAL_I2C_Mem_Write(I2C_HandleTypeDef *i2c, uint16_t address,
    uint16_t reg, uint16_t size, uint8_t *data, uint16_t length, uint32_t timeout)
{
    static const uint8_t registers[] = {0x6B,0x1A,0x1B,0x1C,0x1D,0x19};
    static const uint8_t values[] = {1,3,0,0,3,19};
    (void)i2c;
    assert(address == 0xD2 && size == 1 && length == 1 && timeout > 0);
    assert(configuration < sizeof(registers));
    assert(reg == registers[configuration] && *data == values[configuration]);
    ++configuration;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_I2C_Master_Transmit(I2C_HandleTypeDef *i2c, uint16_t address,
    uint8_t *data, uint16_t length, uint32_t timeout)
{
    (void)i2c;
    assert(timeout > 0);
    if (address == 0x78) return HAL_ERROR;
    assert(address == 0x7A);
    ++oled_packets;
    if (length <= sizeof(last_oled)) memcpy(last_oled, data, length);
    last_oled_length = length;
    return HAL_OK;
}

void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *pins)
{
    assert(port == GPIOA && pins->Pin == 7 && pins->Mode == GPIO_MODE_ANALOG);
}

HAL_StatusTypeDef HAL_ADCEx_Calibration_Start(ADC_HandleTypeDef *adc)
{
    (void)adc;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_ADC_ConfigChannel(ADC_HandleTypeDef *adc, ADC_ChannelConfTypeDef *config)
{
    (void)adc;
    assert(config->Channel == 2 && config->Rank == ADC_REGULAR_RANK_1);
    return HAL_OK;
}

HAL_StatusTypeDef HAL_ADC_Start(ADC_HandleTypeDef *adc)
{
    (void)adc;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_ADC_PollForConversion(ADC_HandleTypeDef *adc, uint32_t timeout)
{
    (void)adc;
    assert(timeout != 0);
    return adc_fails ? HAL_TIMEOUT : HAL_OK;
}

uint32_t HAL_ADC_GetValue(ADC_HandleTypeDef *adc)
{
    (void)adc;
    return 4095;
}

HAL_StatusTypeDef HAL_ADC_Stop(ADC_HandleTypeDef *adc)
{
    (void)adc;
    ++adc_stops;
    return HAL_OK;
}

int main(void)
{
    I2C_HandleTypeDef i2c;
    ADC_HandleTypeDef adc;
    Mpu6500 imu = {&i2c, 0};
    Oled oled = {&i2c, 0};
    uint16_t raw = 0;
    int16_t axes[6];

    assert(MPU6500_Init(&imu) == HAL_OK && configuration == 6);
    assert(MPU6500_Read(&imu, axes) == HAL_OK);
    assert(axes[0] == 1 && axes[1] == -1 && axes[2] == INT16_MIN);
    assert(axes[3] == 4 && axes[4] == 5 && axes[5] == 6);
    imu_fails = 1;
    assert(MPU6500_Read(&imu, axes) == HAL_TIMEOUT);

    configuration = 0;
    wrong_range = 1;
    assert(MPU6500_Init(&imu) == HAL_ERROR);

    assert(OLED_Init(&oled) == HAL_OK && oled.address == 0x7A && oled_packets == 1);
    assert(OLED_DrawTextSegment(&oled, 2, 16, "  A             ") == HAL_OK);
    assert(oled_packets == 3 && last_oled_length == 17 && last_oled[0] == 0x40);
    assert(last_oled[1] == 0 && last_oled[2] == 0x7E && last_oled[3] == 9 && last_oled[7] == 0);

    assert(ADC_SensorInit(&adc) == HAL_OK);
    assert(ADC_SensorRead(&adc, 2, &raw) == HAL_OK && raw == 4095 && adc_stops == 1);
    adc_fails = 1;
    assert(ADC_SensorRead(&adc, 2, &raw) == HAL_TIMEOUT && adc_stops == 2);
    puts("PASS: MPU6500 register setup/axes, OLED segment, ADC conversion/timeout");
    return 0;
}
