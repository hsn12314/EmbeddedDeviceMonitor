#include "edm_selftest.h"

/* Reserve the entire final sector for this test and exclude it from logs. */
#define EDM_FLASH_TEST_BASE (W25Q80_CAPACITY - W25Q_SECTOR_SIZE)
#define EDM_FLASH_TEST_OFFSET (W25Q_PAGE_SIZE - 16U)
#define EDM_FLASH_TEST_LENGTH 64U
#define EDM_FLASH_TEST_MAGIC 0x57323551UL
#define EDM_FLASH_INSPECT_MAGIC 0x52454144UL
#define EDM_FLASH_RECOVER_MAGIC 0x52454331UL

/* Read through SWD. Inspection values: 0 blank, 1 first page, 2 full test
 * pattern, 3 unrecognized, or 0x100 plus a W25Q error. */
static volatile uint32_t edm_flash_inspection = 0xFFFFFFFFUL;
static volatile uint32_t edm_flash_test_stage;

/* Set to EDM_FLASH_TEST_MAGIC via debugger after Flash is detected. */
static volatile uint32_t edm_flash_test_request;
static uint8_t edm_flash_test_used;

static uint8_t EDM_FlashPattern(uint32_t index)
{
    return (uint8_t)(0xA5U ^ index);
}

static W25Q_Result EDM_FlashCheckSector(W25Q *flash, uint8_t expect_pattern)
{
    uint8_t bytes[32], expected;
    uint32_t offset, i, index;
    W25Q_Result result;
    for (offset = 0; offset < W25Q_SECTOR_SIZE; offset += sizeof(bytes)) {
        result = W25Q_Read(flash, EDM_FLASH_TEST_BASE + offset,
                           bytes, sizeof(bytes));
        if (result != W25Q_OK) return result;
        for (i = 0; i < sizeof(bytes); ++i) {
            index = offset + i;
            expected = 0xFFU;
            if (expect_pattern && index >= EDM_FLASH_TEST_OFFSET &&
                index < EDM_FLASH_TEST_OFFSET + EDM_FLASH_TEST_LENGTH)
                expected = EDM_FlashPattern(index - EDM_FLASH_TEST_OFFSET);
            if (bytes[i] != expected) return W25Q_VERIFY_FAILED;
        }
    }
    return W25Q_OK;
}

static uint32_t EDM_FlashInspect(W25Q *flash)
{
    uint8_t bytes[64];
    uint32_t offset, i, index;
    unsigned blank = 1, first_page = 1, full = 1;
    W25Q_Result result;
    for (offset = 0; offset < W25Q_SECTOR_SIZE; offset += sizeof(bytes)) {
        result = W25Q_Read(flash, EDM_FLASH_TEST_BASE + offset, bytes, sizeof(bytes));
        if (result != W25Q_OK) return 0x100U + result;
        for (i = 0; i < sizeof(bytes); ++i) {
            uint8_t value = bytes[i], expected = 0xFFU;
            index = offset + i;
            if (index >= EDM_FLASH_TEST_OFFSET && index < EDM_FLASH_TEST_OFFSET + EDM_FLASH_TEST_LENGTH)
                expected = EDM_FlashPattern(index - EDM_FLASH_TEST_OFFSET);
            if (value != 0xFFU) blank = 0;
            if (value != expected) full = 0;
            if (index >= EDM_FLASH_TEST_OFFSET + 16U) expected = 0xFFU;
            if (value != expected) first_page = 0;
        }
    }
    if (blank) return 0;
    if (first_page) return 1;
    if (full) return 2;
    return 3;
}

static W25Q_Result EDM_FlashWriteTest(W25Q *flash)
{
    uint8_t pattern[EDM_FLASH_TEST_LENGTH];
    uint32_t i;
    W25Q_Result result;
    if (flash->capacity != W25Q80_CAPACITY) return W25Q_UNSUPPORTED;

    edm_flash_test_stage = 1;
    result = EDM_FlashCheckSector(flash, 0);
    if (result == W25Q_VERIFY_FAILED) return W25Q_NOT_BLANK;
    if (result != W25Q_OK) return result;

    for (i = 0; i < sizeof(pattern); ++i) pattern[i] = EDM_FlashPattern(i);
    edm_flash_test_stage = 2;
    result = W25Q_Program(flash, EDM_FLASH_TEST_BASE + EDM_FLASH_TEST_OFFSET,
                          pattern, sizeof(pattern));
    if (result != W25Q_OK) return result;
    edm_flash_test_stage = 3;
    result = EDM_FlashCheckSector(flash, 1);
    if (result != W25Q_OK) return result;

    edm_flash_test_stage = 4;
    result = W25Q_EraseSector(flash, EDM_FLASH_TEST_BASE);
    if (result != W25Q_OK) return result;
    edm_flash_test_stage = 5;
    return EDM_FlashCheckSector(flash, 0);
}

/* Polled only by StorageTask. Returns 1 when a request has been consumed. */
int EDM_FlashPollTestRequest(W25Q *flash, W25Q_Result *result)
{
    uint32_t request = edm_flash_test_request;
    uint32_t inspection;
    if (request == EDM_FLASH_INSPECT_MAGIC) {
        edm_flash_test_request = 0;
        edm_flash_inspection = EDM_FlashInspect(flash);
        return 0;
    }
    if (request != EDM_FLASH_TEST_MAGIC && request != EDM_FLASH_RECOVER_MAGIC) return 0;
    edm_flash_test_request = 0;
    if (edm_flash_test_used) return 0;
    edm_flash_test_used = 1;
    if (request == EDM_FLASH_RECOVER_MAGIC) {
        inspection = EDM_FlashInspect(flash);
        edm_flash_inspection = inspection;
        if (inspection != 1U && inspection != 2U) {
            *result = inspection >= 0x100U ? (W25Q_Result)(inspection - 0x100U) : W25Q_NOT_BLANK;
            return 1;
        }
        edm_flash_test_stage = 4;
        *result = W25Q_EraseSector(flash, EDM_FLASH_TEST_BASE);
        if (*result == W25Q_OK) {
            edm_flash_test_stage = 5;
            *result = EDM_FlashCheckSector(flash, 0);
        }
    } else {
        *result = EDM_FlashWriteTest(flash);
    }
    return 1;
}
