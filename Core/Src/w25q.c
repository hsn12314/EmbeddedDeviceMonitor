#include "w25q.h"
#include <string.h>

/* Allow one bounded I2C timeout in the higher-priority sampling task. */
#define SPI_TIMEOUT_MS 60U
#define PAGE_TIMEOUT_MS 10U
#define SECTOR_TIMEOUT_MS 1000U
#define STATUS_BUSY 0x01U
#define STATUS_WEL 0x02U

/* SWD diagnosis of the latest timeout: top byte is 1 TX, 2 RX, 3 BUSY. */
static volatile uint32_t w25q_timeout_detail;

static W25Q_Result spi_result(HAL_StatusTypeDef status)
{
    if (status == HAL_OK) return W25Q_OK;
    if (status == HAL_TIMEOUT) return W25Q_TIMEOUT;
    return W25Q_SPI_ERROR;
}

/* Keep CS low across the command header and its payload. For reads, use
 * independent dummy TX bytes to generate clocks in full-duplex master mode. */
static W25Q_Result transaction(W25Q *flash, uint8_t *header, uint16_t header_len,
                              const uint8_t *tx, uint8_t *rx, uint16_t length)
{
    uint8_t dummy[32] = {0};
    uint16_t chunk;
    HAL_StatusTypeDef status;

    HAL_GPIO_WritePin(flash->cs_port, flash->cs_pin, GPIO_PIN_RESET);
    status = HAL_SPI_Transmit(flash->spi, header, header_len, SPI_TIMEOUT_MS);
    if (status == HAL_OK && tx != NULL)
        status = HAL_SPI_Transmit(flash->spi, tx, length, SPI_TIMEOUT_MS);
    while (status == HAL_OK && rx != NULL && length != 0U) {
        chunk = length > sizeof(dummy) ? sizeof(dummy) : length;
        status = HAL_SPI_TransmitReceive(flash->spi, dummy, rx, chunk, SPI_TIMEOUT_MS);
        rx += chunk;
        length -= chunk;
    }
    HAL_GPIO_WritePin(flash->cs_port, flash->cs_pin, GPIO_PIN_SET);
    if (status == HAL_TIMEOUT)
        w25q_timeout_detail = ((rx == NULL ? 1UL : 2UL) << 24) | header[0];
    return spi_result(status);
}

static void address_header(uint8_t header[4], uint8_t command, uint32_t address)
{
    header[0] = command;
    header[1] = (uint8_t)(address >> 16);
    header[2] = (uint8_t)(address >> 8);
    header[3] = (uint8_t)address;
}

W25Q_Result W25Q_ReadStatus(W25Q *flash, uint8_t reg, uint8_t *value)
{
    uint8_t command;
    if (flash == NULL || flash->spi == NULL || flash->cs_port == NULL ||
        value == NULL || reg < 1U || reg > 2U)
        return W25Q_ARGUMENT;
    command = reg == 1U ? 0x05U : 0x35U;
    return transaction(flash, &command, 1, NULL, value, 1);
}

static W25Q_Result wait_ready(W25Q *flash, uint32_t timeout, uint8_t *status)
{
    uint32_t start = HAL_GetTick();
    W25Q_Result result;
    for (;;) {
        result = W25Q_ReadStatus(flash, 1, status);
        if (result != W25Q_OK || (*status & STATUS_BUSY) == 0U)
            return result;
        if ((uint32_t)(HAL_GetTick() - start) >= timeout) break;
        if (flash->poll_delay != NULL) flash->poll_delay();
    }
    w25q_timeout_detail = (3UL << 24) | (timeout << 8) | *status;
    return W25Q_TIMEOUT;
}

W25Q_Result W25Q_Probe(W25Q *flash)
{
    uint8_t command = 0x9FU;
    uint8_t status;
    W25Q_Result result;
    if (flash == NULL) return W25Q_ARGUMENT;
    flash->capacity = 0;
    memset(flash->jedec, 0, sizeof(flash->jedec));
    result = wait_ready(flash, SECTOR_TIMEOUT_MS, &status);
    if (result != W25Q_OK) return result;
    result = transaction(flash, &command, 1, NULL, flash->jedec, 3);
    if (result != W25Q_OK) return result;
    if (flash->jedec[0] != 0xEFU || flash->jedec[1] != 0x40U ||
        flash->jedec[2] != 0x14U)
        return W25Q_UNSUPPORTED;
    flash->capacity = W25Q80_CAPACITY;
    return W25Q_OK;
}

static W25Q_Result check_range(W25Q *flash, uint32_t address, uint32_t length)
{
    if (flash == NULL) return W25Q_ARGUMENT;
    if (flash->capacity == 0U) return W25Q_UNSUPPORTED;
    if (address > flash->capacity || length > flash->capacity - address)
        return W25Q_RANGE;
    return W25Q_OK;
}

W25Q_Result W25Q_Read(W25Q *flash, uint32_t address, uint8_t *data, uint32_t length)
{
    uint8_t header[4], status;
    uint16_t chunk;
    W25Q_Result result = check_range(flash, address, length);
    if (result != W25Q_OK || length == 0U) return result;
    if (data == NULL) return W25Q_ARGUMENT;
    result = wait_ready(flash, SECTOR_TIMEOUT_MS, &status);
    while (result == W25Q_OK && length != 0U) {
        chunk = length > W25Q_SECTOR_SIZE ? W25Q_SECTOR_SIZE : (uint16_t)length;
        address_header(header, 0x03U, address);
        result = transaction(flash, header, sizeof(header), NULL, data, chunk);
        address += chunk;
        data += chunk;
        length -= chunk;
    }
    return result;
}

static W25Q_Result mutate(W25Q *flash, uint8_t header[4], const uint8_t *data,
                         uint16_t length, uint32_t timeout)
{
    uint8_t command = 0x06U;
    uint8_t status;
    W25Q_Result result = wait_ready(flash, SECTOR_TIMEOUT_MS, &status);
    if (result != W25Q_OK) return result;

    result = transaction(flash, &command, 1, NULL, NULL, 0);
    if (result != W25Q_OK) return result;
    result = W25Q_ReadStatus(flash, 1, &status);
    if (result != W25Q_OK) return result;
    if ((status & (STATUS_WEL | STATUS_BUSY)) != STATUS_WEL)
        return W25Q_WRITE_REJECTED;

    result = transaction(flash, header, 4, data, NULL, length);
    if (result != W25Q_OK) return result;
    result = wait_ready(flash, timeout, &status);
    if (result != W25Q_OK) return result;
    return (status & STATUS_WEL) != 0U ? W25Q_WRITE_REJECTED : W25Q_OK;
}

W25Q_Result W25Q_Program(W25Q *flash, uint32_t address, const uint8_t *data,
                        uint32_t length)
{
    uint8_t header[4];
    uint16_t chunk;
    W25Q_Result result = check_range(flash, address, length);
    if (result != W25Q_OK || length == 0U) return result;
    if (data == NULL) return W25Q_ARGUMENT;
    while (length != 0U) {
        chunk = (uint16_t)(W25Q_PAGE_SIZE - address % W25Q_PAGE_SIZE);
        if (length < chunk) chunk = (uint16_t)length;
        address_header(header, 0x02U, address);
        result = mutate(flash, header, data, chunk, PAGE_TIMEOUT_MS);
        if (result != W25Q_OK) return result;
        address += chunk;
        data += chunk;
        length -= chunk;
    }
    return W25Q_OK;
}

W25Q_Result W25Q_EraseSector(W25Q *flash, uint32_t address)
{
    uint8_t header[4];
    W25Q_Result result = check_range(flash, address, W25Q_SECTOR_SIZE);
    if (result != W25Q_OK) return result;
    if (address % W25Q_SECTOR_SIZE != 0U) return W25Q_ARGUMENT;
    address_header(header, 0x20U, address);
    return mutate(flash, header, NULL, 0, SECTOR_TIMEOUT_MS);
}
