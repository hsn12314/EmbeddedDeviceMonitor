#include "flash_log.h"
#include "protocol.h"
#include <string.h>

#define LOG_MAGIC 0x314D4445UL
#define LOG_VERSION 2U
#define LOG_SYNTHETIC_FLAG 0x8000U
#define LOG_COMMIT 0x5AA53CC3UL
#define HEADER_BYTES 24U
#define COMMIT_OFFSET (W25Q_SECTOR_SIZE - 4U)
#define PAYLOAD_BYTES (EVENT_SAMPLE_COUNT * sizeof(Sample))

typedef char SampleLayoutCheck[sizeof(Sample) == 16 ? 1 : -1];
typedef char SectorFitCheck[HEADER_BYTES + PAYLOAD_BYTES <= COMMIT_OFFSET ? 1 : -1];
typedef char PartitionFitCheck[(EVENT_FIRST_ADDRESS % W25Q_SECTOR_SIZE == 0 &&
    EVENT_FIRST_ADDRESS + EVENT_SLOT_COUNT * W25Q_SECTOR_SIZE <=
    W25Q80_CAPACITY - W25Q_SECTOR_SIZE) ? 1 : -1];

static uint32_t slot_address(unsigned slot)
{
    return EVENT_FIRST_ADDRESS + slot * W25Q_SECTOR_SIZE;
}

static int newer(uint32_t a, uint32_t b)
{
    return a != b && a - b < 0x80000000UL;
}

static int blank_bytes(const uint8_t *bytes, unsigned length)
{
    unsigned i;
    for (i = 0; i < length; ++i) if (bytes[i] != 0xFFU) return 0;
    return 1;
}

static W25Q_Result inspect(FlashLog *log, unsigned slot)
{
    uint8_t header[HEADER_BYTES], bytes[128];
    uint32_t offset, crc, base = slot_address(slot);
    uint16_t version, count;
    W25Q_Result result;
    LogSlot *entry = &log->slots[slot];

    entry->state = SLOT_UNKNOWN;
    result = W25Q_Read(log->flash, base, header, sizeof(header));
    if (result != W25Q_OK) return result;
    if (blank_bytes(header, sizeof(header))) {
        for (offset = 0; offset < W25Q_SECTOR_SIZE; offset += sizeof(bytes)) {
            result = W25Q_Read(log->flash, base + offset, bytes, sizeof(bytes));
            if (result != W25Q_OK || !blank_bytes(bytes, sizeof(bytes))) return result;
            if ((offset + sizeof(bytes)) % 512U == 0U && log->flash->poll_delay != NULL)
                log->flash->poll_delay();
        }
        entry->state = SLOT_BLANK;
        return W25Q_OK;
    }
    version = Wire_Get16(header + 4);
    if (Wire_Get32(header) != LOG_MAGIC || (version != 1U && version != LOG_VERSION))
        return W25Q_OK;
    entry->state = SLOT_INVALID;
    count = Wire_Get16(header + 16);
    if (Wire_Get16(header + 6) != HEADER_BYTES ||
        (version == 1U ? count : count & ~LOG_SYNTHETIC_FLAG) != EVENT_SAMPLE_COUNT ||
        Wire_Get16(header + 18) != PAYLOAD_BYTES) return W25Q_OK;
    result = W25Q_Read(log->flash, base + COMMIT_OFFSET, bytes, 4);
    if (result != W25Q_OK || Wire_Get32(bytes) != LOG_COMMIT) return result;

    crc = CRC32_Update(0xFFFFFFFFUL, header, 20);
    for (offset = 0; offset < PAYLOAD_BYTES;) {
        unsigned count = PAYLOAD_BYTES - offset;
        if (count > sizeof(bytes)) count = sizeof(bytes);
        result = W25Q_Read(log->flash, base + HEADER_BYTES + offset, bytes, count);
        if (result != W25Q_OK) return result;
        crc = CRC32_Update(crc, bytes, count);
        offset += count;
        if (offset % 512U == 0U && log->flash->poll_delay != NULL)
            log->flash->poll_delay();
    }
    if (~crc == Wire_Get32(header + 20)) {
        entry->sequence = Wire_Get32(header + 8);
        entry->trigger_ms = Wire_Get32(header + 12);
        entry->synthetic = (count & LOG_SYNTHETIC_FLAG) != 0;
        entry->state = SLOT_VALID;
    }
    return W25Q_OK;
}

W25Q_Result FlashLog_Scan(FlashLog *log)
{
    unsigned slot;
    int latest = -1;
    W25Q_Result result;
    log->ready = 0;
    for (slot = 0; slot < EVENT_SLOT_COUNT; ++slot) {
        result = inspect(log, slot);
        if (result != W25Q_OK) return result;
        if (log->slots[slot].state == SLOT_VALID &&
            (latest < 0 || newer(log->slots[slot].sequence, log->slots[latest].sequence)))
            latest = (int)slot;
        if (log->flash->poll_delay != NULL) log->flash->poll_delay();
    }
    log->next_sequence = latest < 0 ? 0U : log->slots[latest].sequence + 1U;
    log->ready = 1;
    return W25Q_OK;
}

W25Q_Result FlashLog_Append(FlashLog *log, const FaultEvent *event)
{
    uint8_t header[HEADER_BYTES], marker[4], verified[128];
    uint32_t base, crc, offset, previous_sequence;
    SlotState previous_state;
    unsigned slot;
    int target = -1;
    W25Q_Result result;
    if (!log->ready) return W25Q_UNSUPPORTED;

    for (slot = 0; slot < EVENT_SLOT_COUNT; ++slot) {
        if (log->slots[slot].state == SLOT_BLANK) {
            target = (int)slot;
            break;
        }
        if (log->slots[slot].state == SLOT_VALID &&
            (target < 0 || newer(log->slots[target].sequence, log->slots[slot].sequence)))
            target = (int)slot;
    }
    if (target < 0) return W25Q_NOT_BLANK;
    base = slot_address((unsigned)target);
    previous_state = log->slots[target].state;
    previous_sequence = log->slots[target].sequence;
    result = inspect(log, (unsigned)target);
    if (result != W25Q_OK) return result;
    if (log->slots[target].state != previous_state ||
        (previous_state == SLOT_VALID && log->slots[target].sequence != previous_sequence))
        return W25Q_VERIFY_FAILED;
    if (previous_state == SLOT_VALID) {
        log->slots[target].state = SLOT_INVALID;
        result = W25Q_EraseSector(log->flash, base);
        if (result != W25Q_OK) return result;
        result = inspect(log, (unsigned)target);
        if (result != W25Q_OK) return result;
        if (log->slots[target].state != SLOT_BLANK) return W25Q_VERIFY_FAILED;
    }
    log->slots[target].state = SLOT_INVALID;
    Wire_Put32(header, LOG_MAGIC);
    Wire_Put16(header + 4, LOG_VERSION);
    Wire_Put16(header + 6, HEADER_BYTES);
    Wire_Put32(header + 8, log->next_sequence++);
    Wire_Put32(header + 12, event->trigger_ms);
    Wire_Put16(header + 16, EVENT_SAMPLE_COUNT | (event->synthetic ? LOG_SYNTHETIC_FLAG : 0U));
    Wire_Put16(header + 18, PAYLOAD_BYTES);
    crc = CRC32_Update(0xFFFFFFFFUL, header, 20);
    Wire_Put32(header + 20, ~CRC32_Update(crc, event->samples, PAYLOAD_BYTES));
    result = W25Q_Program(log->flash, base, header, sizeof(header));
    if (result != W25Q_OK) return result;
    result = W25Q_Program(log->flash, base + HEADER_BYTES,
                          (const uint8_t *)event->samples, PAYLOAD_BYTES);
    if (result != W25Q_OK) return result;

    result = W25Q_Read(log->flash, base, verified, sizeof(header));
    if (result != W25Q_OK) return result;
    if (memcmp(header, verified, sizeof(header)) != 0) return W25Q_VERIFY_FAILED;
    for (offset = 0; offset < PAYLOAD_BYTES;) {
        unsigned count = PAYLOAD_BYTES - offset;
        if (count > sizeof(verified)) count = sizeof(verified);
        result = W25Q_Read(log->flash, base + HEADER_BYTES + offset, verified, count);
        if (result != W25Q_OK) return result;
        if (memcmp((const uint8_t *)event->samples + offset, verified, count) != 0)
            return W25Q_VERIFY_FAILED;
        offset += count;
    }
    Wire_Put32(marker, LOG_COMMIT);
    result = W25Q_Program(log->flash, base + COMMIT_OFFSET, marker, sizeof(marker));
    if (result != W25Q_OK) return result;
    result = inspect(log, (unsigned)target);
    if (result != W25Q_OK) return result;
    return log->slots[target].state == SLOT_VALID ? W25Q_OK : W25Q_VERIFY_FAILED;
}

W25Q_Result FlashLog_Verify(FlashLog *log, uint32_t sequence)
{
    unsigned slot;
    W25Q_Result result;
    LogSlot previous;
    if (!log->ready) return W25Q_UNSUPPORTED;
    for (slot = 0; slot < EVENT_SLOT_COUNT; ++slot) {
        previous = log->slots[slot];
        if (previous.state != SLOT_VALID || previous.sequence != sequence) continue;
        result = inspect(log, slot);
        if (result != W25Q_OK) {
            /* A transport timeout is not evidence that the record is corrupt. */
            log->slots[slot] = previous;
            return result;
        }
        if (log->slots[slot].state != SLOT_VALID || log->slots[slot].sequence != sequence)
            return W25Q_VERIFY_FAILED;
        return W25Q_OK;
    }
    return W25Q_RANGE;
}

W25Q_Result FlashLog_Read(FlashLog *log, uint32_t sequence, uint16_t index, Sample *sample)
{
    unsigned slot;
    if (!log->ready) return W25Q_UNSUPPORTED;
    if (index >= EVENT_SAMPLE_COUNT) return W25Q_RANGE;
    for (slot = 0; slot < EVENT_SLOT_COUNT; ++slot)
        if (log->slots[slot].state == SLOT_VALID && log->slots[slot].sequence == sequence)
            return W25Q_Read(log->flash, slot_address(slot) + HEADER_BYTES +
                             index * sizeof(Sample), (uint8_t *)sample, sizeof(*sample));
    return W25Q_RANGE;
}
