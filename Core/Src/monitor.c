#include "monitor.h"

uint16_t Monitor_Threshold(uint16_t pot)
{
    if (pot > 4095U) pot = 4095U;
    return (uint16_t)(ALARM_MIN_THRESHOLD +
        (ALARM_MAX_THRESHOLD - ALARM_MIN_THRESHOLD) * (uint32_t)pot / 4095U);
}

/* Track gravity/orientation slowly and smooth the absolute dynamic component. */
int Monitor_Update(Monitor *monitor, const Sample *sample, uint16_t threshold)
{
    unsigned i;
    uint32_t magnitude = 0;
    int32_t delta, raw;
    if (!monitor->initialized) {
        for (i = 0; i < 3; ++i) monitor->baseline[i] = (int32_t)sample->axes[i] * 256;
        monitor->initialized = 1;
        return 0;
    }
    for (i = 0; i < 3; ++i) {
        raw = (int32_t)sample->axes[i] * 256;
        delta = raw - monitor->baseline[i];
        monitor->baseline[i] += delta / 64;
        magnitude += (uint32_t)(delta < 0 ? -delta : delta) / 256U;
    }
    monitor->filtered = (3U * monitor->filtered + magnitude) / 4U;
    if (!monitor->active) {
        if (monitor->filtered < threshold) {
            monitor->consecutive = 0;
        } else if (++monitor->consecutive >= ALARM_ASSERT_SAMPLES) {
            monitor->active = 1;
            monitor->consecutive = 0;
            return 1;
        }
    } else if (monitor->filtered > (uint32_t)(threshold - ALARM_HYSTERESIS)) {
        monitor->consecutive = 0;
    } else if (++monitor->consecutive >= ALARM_CLEAR_SAMPLES) {
        monitor->active = 0;
        monitor->consecutive = 0;
    }
    return 0;
}

void Monitor_Gap(Monitor *monitor)
{
    monitor->consecutive = 0;
}
