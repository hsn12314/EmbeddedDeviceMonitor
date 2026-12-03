#include "w25q.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t memory[W25Q80_CAPACITY];
static uint8_t id = 0x14;
static unsigned selected, command, programs, erases, enables;
static unsigned busy_reads, force_busy, reject_wren, reject_erase, fail_rx;
static uint32_t address, tick;

uint32_t HAL_GetTick(void)
{
    return tick++;
}

void HAL_GPIO_WritePin(GPIO_TypeDef *gpio, uint16_t pin, GPIO_PinState value)
{
    (void)gpio;
    (void)pin;
    if (value == GPIO_PIN_RESET) {
        assert(!selected);
        selected = 1;
        command = 0;
    } else {
        assert(selected);
        selected = 0;
    }
}

static unsigned wel;

HAL_StatusTypeDef HAL_SPI_Transmit(SPI_HandleTypeDef *spi, const uint8_t *data,
                                  uint16_t size, uint32_t timeout)
{
    unsigned i;
    (void)spi;
    assert(selected && timeout != 0);
    if (command == 0) {
        command = data[0];
        if (command == 0x03 || command == 0x02 || command == 0x20) {
            assert(size == 4);
            address = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];
            assert(address < sizeof(memory));
        } else {
            assert(size == 1);
        }
        if (command == 0x06) {
            ++enables;
            wel = !reject_wren;
        }
        if (command == 0x20 && !reject_erase) {
            assert(wel && address % W25Q_SECTOR_SIZE == 0);
            memset(memory + address, 0xff, W25Q_SECTOR_SIZE);
            ++erases;
            wel = 0;
            busy_reads = 2;
        }
    } else {
        assert(command == 0x02 && wel);
        assert(size <= W25Q_PAGE_SIZE - address % W25Q_PAGE_SIZE);
        for (i = 0; i < size; ++i) memory[address + i] &= data[i];
        ++programs;
        wel = 0;
        busy_reads = 2;
    }
    return HAL_OK;
}

HAL_StatusTypeDef HAL_SPI_TransmitReceive(SPI_HandleTypeDef *spi, const uint8_t *tx,
                                         uint8_t *rx, uint16_t size, uint32_t timeout)
{
    (void)spi;
    assert(selected && timeout != 0 && tx != rx);
    if (fail_rx) return fail_rx == 1 ? HAL_TIMEOUT : HAL_ERROR;
    switch (command) {
    case 0x05:
        assert(size == 1);
        rx[0] = (uint8_t)((force_busy || busy_reads != 0) | (wel << 1));
        if (busy_reads) --busy_reads;
        break;
    case 0x35:
        assert(size == 1);
        rx[0] = 0x20;
        break;
    case 0x9f:
        assert(size == 3);
        rx[0] = 0xef;
        rx[1] = 0x40;
        rx[2] = id;
        break;
    case 0x03:
        assert(size <= sizeof(memory) - address);
        memcpy(rx, memory + address, size);
        address += size;
        break;
    default:
        assert(0);
    }
    return HAL_OK;
}

int main(void)
{
    SPI_HandleTypeDef spi;
    GPIO_TypeDef gpio;
    W25Q flash = {&spi, &gpio, 1, {0}, 0, NULL};
    uint8_t pattern[600], output[W25Q_SECTOR_SIZE + 1U], status;
    uint32_t i, base = W25Q80_CAPACITY - W25Q_SECTOR_SIZE;

    memset(memory, 0xff, sizeof(memory));
    memset(pattern, 0x5a, sizeof(pattern));
    assert(W25Q_Read(&flash, 0, output, 1) == W25Q_UNSUPPORTED);
    id = 0x17;
    assert(W25Q_Probe(&flash) == W25Q_UNSUPPORTED && flash.capacity == 0);
    id = 0x14;
    assert(W25Q_Probe(&flash) == W25Q_OK && flash.capacity == sizeof(memory));
    assert(W25Q_ReadStatus(&flash, 2, &status) == W25Q_OK && status == 0x20);
    assert(W25Q_ReadStatus(&flash, 3, &status) == W25Q_ARGUMENT);
    assert(W25Q_Read(&flash, flash.capacity - 1, output, 1) == W25Q_OK);
    assert(W25Q_Read(&flash, flash.capacity, NULL, 0) == W25Q_OK);
    assert(W25Q_Read(&flash, flash.capacity, output, 1) == W25Q_RANGE);
    assert(W25Q_Read(&flash, 1, output, UINT32_MAX) == W25Q_RANGE);
    assert(W25Q_Program(&flash, flash.capacity - 1, pattern, 2) == W25Q_RANGE);
    assert(W25Q_EraseSector(&flash, base - 1) == W25Q_ARGUMENT);
    assert(enables == 0);
    assert(W25Q_Program(&flash, base + 240, pattern, sizeof(pattern)) == W25Q_OK);
    assert(programs == 4 && enables == 4);
    assert(W25Q_Read(&flash, base - 1, output, sizeof(output)) == W25Q_OK);
    assert(output[240] == 0xff && output[841] == 0xff);
    assert(memcmp(output + 241, pattern, sizeof(pattern)) == 0);
    assert(W25Q_EraseSector(&flash, base) == W25Q_OK && erases == 1);
    assert(W25Q_Read(&flash, base, output, W25Q_SECTOR_SIZE) == W25Q_OK);
    for (i = 0; i < W25Q_SECTOR_SIZE; ++i) assert(output[i] == 0xff);

    reject_wren = 1;
    assert(W25Q_Program(&flash, base, pattern, 1) == W25Q_WRITE_REJECTED);
    assert(programs == 4);
    reject_wren = 0;
    reject_erase = 1;
    assert(W25Q_EraseSector(&flash, base) == W25Q_WRITE_REJECTED && erases == 1);
    force_busy = 1;
    tick = UINT32_MAX - 4U;
    assert(W25Q_Read(&flash, base, output, 1) == W25Q_TIMEOUT && tick < 1100U);
    force_busy = 0;
    fail_rx = 1;
    assert(W25Q_ReadStatus(&flash, 1, &status) == W25Q_TIMEOUT && !selected);
    fail_rx = 2;
    assert(W25Q_ReadStatus(&flash, 1, &status) == W25Q_SPI_ERROR && !selected);
    puts("PASS: W25Q80 ID, bounds, status, cross-page program, erase, rejection and timeouts");
    return 0;
}
