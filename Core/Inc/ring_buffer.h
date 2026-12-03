#ifndef RING_BUFFER_H
#define RING_BUFFER_H
#include "monitor.h"
typedef struct {
    Sample samples[PRE_SAMPLE_COUNT];
    uint16_t next, count;
} SampleRing;
void Ring_Push(SampleRing *ring, const Sample *sample);
void Ring_Copy(const SampleRing *ring, Sample *destination);
#endif
