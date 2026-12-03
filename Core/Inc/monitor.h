#ifndef MONITOR_H
#define MONITOR_H
#include <stdint.h>
#include "app_config.h"

typedef struct {
    uint32_t time_ms;
    int16_t axes[6];
} Sample;

typedef struct {
    uint32_t trigger_ms;
    uint8_t synthetic;
    Sample samples[EVENT_SAMPLE_COUNT];
} FaultEvent;

typedef struct {
    int32_t baseline[3];
    uint32_t filtered;
    uint16_t consecutive;
    uint8_t initialized, active;
} Monitor;

uint16_t Monitor_Threshold(uint16_t pot);
int Monitor_Update(Monitor *monitor, const Sample *sample, uint16_t threshold);
void Monitor_Gap(Monitor *monitor);
#endif
