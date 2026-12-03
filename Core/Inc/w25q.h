#ifndef W25Q_H
#define W25Q_H

#include "stm32f1xx_hal.h"

#define W25Q_PAGE_SIZE 256U
#define W25Q_SECTOR_SIZE 4096U
#define W25Q80_CAPACITY (1024UL * 1024UL)

typedef enum {
    W25Q_OK = 0,
    W25Q_ARGUMENT,
    W25Q_UNSUPPORTED,
    W25Q_RANGE,
    W25Q_SPI_ERROR,
    W25Q_TIMEOUT,
    W25Q_WRITE_REJECTED,
    W25Q_VERIFY_FAILED,
    W25Q_NOT_BLANK
} W25Q_Result;

typedef struct {
    SPI_HandleTypeDef *spi;
    GPIO_TypeDef *cs_port;
    uint16_t cs_pin;
    uint8_t jedec[3];
    uint32_t capacity;
    void (*poll_delay)(void);
} W25Q;

/* Call from a single task. Serialize entire operations if ownership changes.
 * Program requires erased destinations. Failed mutations can be partial. */
W25Q_Result W25Q_Probe(W25Q *flash);
W25Q_Result W25Q_ReadStatus(W25Q *flash, uint8_t reg, uint8_t *value);
W25Q_Result W25Q_Read(W25Q *flash, uint32_t address, uint8_t *data, uint32_t length);
W25Q_Result W25Q_Program(W25Q *flash, uint32_t address, const uint8_t *data,
                        uint32_t length);
W25Q_Result W25Q_EraseSector(W25Q *flash, uint32_t address);

#endif
