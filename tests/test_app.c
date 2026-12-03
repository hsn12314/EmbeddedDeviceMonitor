#include "flash_log.h"
#include "health.h"
#include "protocol.h"
#include "capture.h"
#include "../Core/Src/edm_selftest.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t nor[W25Q80_CAPACITY];
static unsigned program_calls, erase_calls, interrupt_program, interrupt_erase;
static FaultEvent event;

W25Q_Result W25Q_Read(W25Q *flash, uint32_t address, uint8_t *data, uint32_t length)
{
    assert(address <= flash->capacity && length <= flash->capacity - address);
    memcpy(data, nor + address, length);
    return W25Q_OK;
}

W25Q_Result W25Q_Program(W25Q *flash, uint32_t address, const uint8_t *data, uint32_t length)
{
    uint32_t i;
    assert(address <= flash->capacity && length <= flash->capacity - address);
    if (++program_calls == interrupt_program) {
        for (i = 0; i < length / 2U; ++i) nor[address + i] &= data[i];
        return W25Q_TIMEOUT;
    }
    for (i = 0; i < length; ++i) nor[address + i] &= data[i];
    return W25Q_OK;
}

W25Q_Result W25Q_EraseSector(W25Q *flash, uint32_t address)
{
    assert(address % W25Q_SECTOR_SIZE == 0);
    assert(address < flash->capacity && W25Q_SECTOR_SIZE <= flash->capacity - address);
    ++erase_calls;
    if (interrupt_erase) {
        memset(nor + address, 0xFF, W25Q_SECTOR_SIZE / 2);
        return W25Q_TIMEOUT;
    }
    memset(nor + address, 0xFF, W25Q_SECTOR_SIZE);
    return W25Q_OK;
}

static void reset_nor(void)
{
    memset(nor, 0xFF, sizeof(nor));
    program_calls = erase_calls = interrupt_program = interrupt_erase = 0;
}

static void log_tests(void)
{
    W25Q flash = {0};
    FlashLog log = {0};
    Sample sample;
    uint32_t address, i;
    flash.capacity = sizeof(nor);
    log.flash = &flash;
    event.trigger_ms = 500;
    event.synthetic = 1;
    event.samples[42].time_ms = 48;
    event.samples[42].axes[5] = -123;

    reset_nor();
    address = EVENT_FIRST_ADDRESS;
    nor[address + 3150] = 0x12;
    assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[0].state == SLOT_UNKNOWN);
    assert(program_calls == 0 && erase_calls == 0);
    assert(FlashLog_Append(&log, &event) == W25Q_OK && log.slots[1].state == SLOT_VALID);
    assert(FlashLog_Read(&log, 0, 42, &sample) == W25Q_OK);
    assert(sample.axes[5] == -123 && sample.time_ms == 48);
    assert(FlashLog_Read(&log, 0, EVENT_SAMPLE_COUNT, &sample) == W25Q_RANGE);
    assert(FlashLog_Scan(&log) == W25Q_OK && log.next_sequence == 1);
    assert(log.slots[1].synthetic);
    {
        uint8_t *legacy = nor + address + W25Q_SECTOR_SIZE;
        uint32_t crc;
        Wire_Put16(legacy + 4, 1);
        Wire_Put16(legacy + 16, EVENT_SAMPLE_COUNT);
        crc = CRC32_Update(0xFFFFFFFFUL, legacy, 20);
        Wire_Put32(legacy + 20, ~CRC32_Update(crc, legacy + 24, sizeof(event.samples)));
        assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[1].state == SLOT_VALID);
        assert(!log.slots[1].synthetic);
    }
    nor[address + W25Q_SECTOR_SIZE + 18] = 0xFF;
    assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[1].state == SLOT_INVALID);
    assert(nor[address + 3150] == 0x12 && erase_calls == 0);

    for (i = 1; i <= 3; ++i) {
        reset_nor();
        assert(FlashLog_Scan(&log) == W25Q_OK);
        interrupt_program = i;
        assert(FlashLog_Append(&log, &event) == W25Q_TIMEOUT);
        assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[0].state != SLOT_VALID);
        assert(FlashLog_Read(&log, 0, 0, &sample) == W25Q_RANGE);
        assert(FlashLog_Append(&log, &event) == W25Q_OK && log.slots[1].state == SLOT_VALID);
    }

    reset_nor();
    assert(FlashLog_Scan(&log) == W25Q_OK);
    assert(FlashLog_Append(&log, &event) == W25Q_OK);
    assert(FlashLog_Verify(&log, 0) == W25Q_OK);
    assert(FlashLog_Verify(&log, 999) == W25Q_RANGE);
    nor[address + 48] ^= 1;
    assert(FlashLog_Verify(&log, 0) == W25Q_VERIFY_FAILED);
    assert(FlashLog_Read(&log, 0, 0, &sample) == W25Q_RANGE);
    assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[0].state == SLOT_INVALID);

    reset_nor();
    assert(FlashLog_Scan(&log) == W25Q_OK);
    log.next_sequence = UINT32_MAX - 2U;
    for (i = 0; i < EVENT_SLOT_COUNT; ++i) assert(FlashLog_Append(&log, &event) == W25Q_OK);
    assert(erase_calls == 0);
    assert(FlashLog_Scan(&log) == W25Q_OK && log.next_sequence == EVENT_SLOT_COUNT - 3U);
    assert(FlashLog_Append(&log, &event) == W25Q_OK && erase_calls == 1);
    assert(FlashLog_Read(&log, UINT32_MAX - 2U, 42, &sample) == W25Q_RANGE);
    interrupt_erase = 1;
    assert(FlashLog_Append(&log, &event) == W25Q_TIMEOUT && erase_calls == 2);
    assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[1].state == SLOT_UNKNOWN);
    interrupt_erase = 0;
    assert(FlashLog_Append(&log, &event) == W25Q_OK && erase_calls == 3);
    assert(log.slots[1].state == SLOT_UNKNOWN);
    assert(FlashLog_Scan(&log) == W25Q_OK && log.slots[0].state == SLOT_VALID);

    reset_nor();
    for (i = 0; i < EVENT_SLOT_COUNT; ++i) nor[address + i * W25Q_SECTOR_SIZE] = 0x42;
    assert(FlashLog_Scan(&log) == W25Q_OK);
    assert(FlashLog_Append(&log, &event) == W25Q_NOT_BLANK);
    assert(program_calls == 0 && erase_calls == 0);
}

static void selftest_tests(void)
{
    W25Q flash = {0};
    W25Q_Result result;
    flash.capacity = sizeof(nor);
    reset_nor();
    assert(!EDM_FlashPollTestRequest(&flash, &result));
    assert(program_calls == 0 && erase_calls == 0);
    nor[EDM_FLASH_TEST_BASE + 4000] = 0;
    edm_flash_test_request = EDM_FLASH_TEST_MAGIC;
    assert(EDM_FlashPollTestRequest(&flash, &result) && result == W25Q_NOT_BLANK);
    assert(program_calls == 0 && erase_calls == 0);
    edm_flash_test_used = 0;
    reset_nor();
    edm_flash_test_request = EDM_FLASH_TEST_MAGIC;
    assert(EDM_FlashPollTestRequest(&flash, &result) && result == W25Q_OK);
    assert(program_calls == 1 && erase_calls == 1);
    edm_flash_test_request = EDM_FLASH_TEST_MAGIC;
    assert(!EDM_FlashPollTestRequest(&flash, &result));
    assert(program_calls == 1 && erase_calls == 1);

    edm_flash_test_used = 0;
    nor[EDM_FLASH_TEST_BASE + 200] = 0x00;
    edm_flash_test_request = EDM_FLASH_INSPECT_MAGIC;
    assert(!EDM_FlashPollTestRequest(&flash, &result) && edm_flash_inspection == 3);
    edm_flash_test_request = EDM_FLASH_RECOVER_MAGIC;
    assert(EDM_FlashPollTestRequest(&flash, &result) && result == W25Q_NOT_BLANK);
    assert(erase_calls == 1);

    edm_flash_test_used = 0;
    reset_nor();
    for (unsigned i = 0; i < 16; ++i)
        nor[EDM_FLASH_TEST_BASE + EDM_FLASH_TEST_OFFSET + i] = EDM_FlashPattern(i);
    edm_flash_test_request = EDM_FLASH_INSPECT_MAGIC;
    assert(!EDM_FlashPollTestRequest(&flash, &result) && edm_flash_inspection == 1);
    edm_flash_test_request = EDM_FLASH_RECOVER_MAGIC;
    assert(EDM_FlashPollTestRequest(&flash, &result) && result == W25Q_OK);
    assert(erase_calls == 1 && program_calls == 0);
}

static void monitor_tests(void)
{
    SampleRing ring = {0};
    Sample copy[PRE_SAMPLE_COUNT], sample = {0};
    Monitor monitor = {0};
    unsigned i, triggers = 0;
    for (i = 0; i < PRE_SAMPLE_COUNT + 17U; ++i) {
        sample.time_ms = i * SAMPLE_PERIOD_MS;
        Ring_Push(&ring, &sample);
    }
    Ring_Copy(&ring, copy);
    for (i = 0; i < PRE_SAMPLE_COUNT; ++i) assert(copy[i].time_ms == (i + 17U) * SAMPLE_PERIOD_MS);
    assert(Monitor_Threshold(0) == ALARM_MIN_THRESHOLD);
    assert(Monitor_Threshold(4095) == ALARM_MAX_THRESHOLD);
    assert(!Monitor_Update(&monitor, &sample, ALARM_MIN_THRESHOLD));
    for (i = 0; i < ALARM_ASSERT_SAMPLES - 1; ++i) {
        sample.axes[0] = i % 2 ? -7000 : 7000;
        assert(!Monitor_Update(&monitor, &sample, ALARM_MIN_THRESHOLD));
    }
    Monitor_Gap(&monitor);
    for (i = 0; i < 80; ++i) {
        sample.axes[0] = i % 2 ? -7000 : 7000;
        triggers += Monitor_Update(&monitor, &sample, ALARM_MIN_THRESHOLD);
    }
    assert(triggers == 1 && monitor.active);
    for (i = 0; i < 80; ++i) {
        sample.axes[0] = 0;
        assert(!Monitor_Update(&monitor, &sample, ALARM_MIN_THRESHOLD));
    }
    assert(!monitor.active);
}

static void capture_tests(void)
{
    static Capture capture;
    Sample sample = {0};
    unsigned i;
    assert(Capture_Push(&capture, &sample, 1, 0, 1) == CAPTURE_DROPPED);
    for (i = 1; i < PRE_SAMPLE_COUNT; ++i) {
        sample.time_ms = i;
        assert(Capture_Push(&capture, &sample, 0, 0, 1) == 0);
    }
    for (i = PRE_SAMPLE_COUNT; i < EVENT_SAMPLE_COUNT; ++i) {
        unsigned result;
        sample.time_ms = i;
        result = Capture_Push(&capture, &sample, i == PRE_SAMPLE_COUNT, 0, 1);
        assert(result == (i + 1U == EVENT_SAMPLE_COUNT ? CAPTURE_READY : 0));
    }
    assert(capture.event.trigger_ms == PRE_SAMPLE_COUNT && capture.event.synthetic);
    for (i = 0; i < EVENT_SAMPLE_COUNT; ++i) assert(capture.event.samples[i].time_ms == i);
    sample.time_ms = EVENT_SAMPLE_COUNT;
    assert(Capture_Push(&capture, &sample, 1, 1, 1) == CAPTURE_DROPPED);
    for (i = 0; i < EVENT_SAMPLE_COUNT; ++i) assert(capture.event.samples[i].time_ms == i);
    assert(Capture_Push(&capture, &sample, 1, 0, 1) == 0);
    assert(Capture_Gap(&capture));
    assert(!Capture_Gap(&capture));
    assert(Capture_Push(&capture, &sample, 1, 0, 1) == CAPTURE_DROPPED);
}

static void frame_tests(void)
{
    uint8_t bytes[PROTOCOL_MAX_FRAME], bad[PROTOCOL_MAX_FRAME];
    Message message = {CMD_READ, 19, 6, {0xA5, 0x5A, 1, 2, 3, 4}}, reply;
    FrameParser parser = {0};
    unsigned i, length = Protocol_Encode(&message, bytes);
    assert((uint32_t)~CRC32_Update(0xFFFFFFFFUL, "123456789", 9) == 0xCBF43926UL);
    for (i = 0; i + 1 < length; ++i) assert(!Protocol_Feed(&parser, bytes[i], i, &reply));
    assert(Protocol_Feed(&parser, bytes[i], i, &reply) == 1);
    assert(reply.id == 19 && memcmp(message.payload, reply.payload, 6) == 0);
    memcpy(bad, bytes, length);
    bad[length - 1] ^= 1;
    for (i = 0; i + 1 < length; ++i) assert(!Protocol_Feed(&parser, bad[i], 30+i, &reply));
    assert(Protocol_Feed(&parser, bad[i], 30+i, &reply) == -1);
    memcpy(bad, bytes, length);
    bad[5] = 0xFF;
    for (i = 0; i < 6; ++i) assert(!Protocol_Feed(&parser, bad[i], 60+i, &reply));
    assert(Protocol_Feed(&parser, bad[6], 66, &reply) == -1);
    for (i = 0; i < 8; ++i) assert(!Protocol_Feed(&parser, bytes[i], 70+i, &reply));
    for (i = 0; i + 1 < length; ++i) assert(!Protocol_Feed(&parser, bytes[i], 200+i, &reply));
    assert(Protocol_Feed(&parser, bytes[i], 200+i, &reply) == 1);
}

static void health_tests(void)
{
    uint32_t ticks[HEALTH_TASK_COUNT] = {1200, 1250, 1299};
    assert(Health_AliveMask(1300, ticks, HEALTH_ALL) == HEALTH_ALL);
    assert(Health_AliveMask(1300, ticks, 1U) == 1U);
    assert(Health_AliveMask(1201U + HEALTH_DEADLINE_MS, ticks, HEALTH_ALL) == 6U);
    ticks[0] = UINT32_MAX - 5U;
    assert(Health_AliveMask(7, ticks, 1U) == 1U);
}

int main(void)
{
    health_tests();
    puts("PASS: watchdog health gating, startup, missed heartbeat and tick wrap");
    monitor_tests();
    puts("PASS: ring chronology, threshold, trigger and hysteresis");
    capture_tests();
    puts("PASS: pre/post capture, gap, and storage buffer ownership");
    frame_tests();
    puts("PASS: CRC32 vector, fragmented frame, bad length/CRC and inter-byte timeout");
    log_tests();
    puts("PASS: NOR recovery, partial header/payload/commit/erase, CRC/length, rollover and quarantine");
    selftest_tests();
    puts("PASS: Flash diagnostics disabled by default, dirty sector refused, one-shot blank test");
    return 0;
}
