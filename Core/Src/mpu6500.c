#include "mpu6500.h"
#include "app_config.h"

#define MPU6500_RANGE_BITS 0x18U
#define MPU6500_GYRO_250DPS 0U
#define MPU6500_ACCEL_2G 0U

static HAL_StatusTypeDef set_register(Mpu6500 *imu, uint8_t reg, uint8_t value)
{
    return HAL_I2C_Mem_Write(imu->i2c, imu->address, reg, I2C_MEMADD_SIZE_8BIT,
                             &value, 1, I2C_TRANSFER_TIMEOUT_MS);
}

HAL_StatusTypeDef MPU6500_Init(Mpu6500 *imu)
{
    uint8_t id, ranges[2];
    HAL_StatusTypeDef result;
    for (imu->address = 0x68U << 1; imu->address <= (0x69U << 1); imu->address += 2) {
        result = HAL_I2C_Mem_Read(imu->i2c, imu->address, 0x75, I2C_MEMADD_SIZE_8BIT,
                                   &id, 1, I2C_TRANSFER_TIMEOUT_MS);
        if (result == HAL_OK && id == 0x70U) {
            if (set_register(imu, 0x6B, 0x01) != HAL_OK ||
                set_register(imu, 0x1A, 0x03) != HAL_OK ||
                set_register(imu, 0x1B, MPU6500_GYRO_250DPS) != HAL_OK ||
                set_register(imu, 0x1C, MPU6500_ACCEL_2G) != HAL_OK ||
                set_register(imu, 0x1D, 0x03) != HAL_OK)
                return HAL_ERROR;
            result = HAL_I2C_Mem_Read(imu->i2c, imu->address, 0x1B, I2C_MEMADD_SIZE_8BIT,
                                      ranges, sizeof(ranges), I2C_TRANSFER_TIMEOUT_MS);
            if (result != HAL_OK) return result;
            if ((ranges[0] & MPU6500_RANGE_BITS) != MPU6500_GYRO_250DPS ||
                (ranges[1] & MPU6500_RANGE_BITS) != MPU6500_ACCEL_2G)
                return HAL_ERROR;
            return set_register(imu, 0x19, 19);
        }
    }
    return HAL_ERROR;
}

HAL_StatusTypeDef MPU6500_Read(Mpu6500 *imu, int16_t axes[6])
{
    uint8_t bytes[14];
    unsigned i, offset;
    HAL_StatusTypeDef result = HAL_I2C_Mem_Read(imu->i2c, imu->address, 0x3B,
        I2C_MEMADD_SIZE_8BIT, bytes, sizeof(bytes), I2C_TRANSFER_TIMEOUT_MS);
    if (result != HAL_OK) return result;
    for (i = 0; i < 6; ++i) {
        offset = 2U * i + (i >= 3 ? 2U : 0U);
        axes[i] = (int16_t)(((uint16_t)bytes[offset] << 8) | bytes[offset + 1]);
    }
    return HAL_OK;
}
