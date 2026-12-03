#ifndef MPU6500_H
#define MPU6500_H
#include "stm32f1xx_hal.h"
#define MPU6500_ACCEL_LSB_PER_G 16384U
#define MPU6500_GYRO_LSB_PER_DPS 131U

typedef struct {
    I2C_HandleTypeDef *i2c;
    uint16_t address;
} Mpu6500;
HAL_StatusTypeDef MPU6500_Init(Mpu6500 *imu);
HAL_StatusTypeDef MPU6500_Read(Mpu6500 *imu, int16_t axes[6]);
#endif
