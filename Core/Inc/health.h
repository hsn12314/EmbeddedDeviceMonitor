#ifndef HEALTH_H
#define HEALTH_H
#include <stdint.h>
enum { HEALTH_SENSOR = 0, HEALTH_STORAGE, HEALTH_UI, HEALTH_TASK_COUNT };
#define HEALTH_ALL ((1U << HEALTH_TASK_COUNT) - 1U)
uint8_t Health_AliveMask(uint32_t now, const volatile uint32_t *progress, uint8_t started);
#endif
