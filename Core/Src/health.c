#include "health.h"
#include "app_config.h"

uint8_t Health_AliveMask(uint32_t now, const volatile uint32_t *progress, uint8_t started)
{
    unsigned task;
    uint8_t alive = 0;
    for (task = 0; task < HEALTH_TASK_COUNT; ++task) {
        uint8_t bit = (uint8_t)(1U << task);
        if ((started & bit) && now - progress[task] <= HEALTH_DEADLINE_MS) alive |= bit;
    }
    return alive;
}
