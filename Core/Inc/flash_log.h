#ifndef FLASH_LOG_H
#define FLASH_LOG_H
#include "monitor.h"
#include "w25q.h"

typedef enum { SLOT_BLANK, SLOT_VALID, SLOT_INVALID, SLOT_UNKNOWN } SlotState;
typedef struct {
    uint32_t sequence, trigger_ms;
    SlotState state;
    uint8_t synthetic;
} LogSlot;
typedef struct {
    W25Q *flash;
    LogSlot slots[EVENT_SLOT_COUNT];
    uint32_t next_sequence;
    uint8_t ready;
} FlashLog;

W25Q_Result FlashLog_Scan(FlashLog *log);
W25Q_Result FlashLog_Append(FlashLog *log, const FaultEvent *event);
W25Q_Result FlashLog_Verify(FlashLog *log, uint32_t sequence);
W25Q_Result FlashLog_Read(FlashLog *log, uint32_t sequence, uint16_t index, Sample *sample);
#endif
