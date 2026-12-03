#ifndef CAPTURE_H
#define CAPTURE_H
#include "ring_buffer.h"

enum { CAPTURE_DROPPED = 1, CAPTURE_READY = 2 };
typedef struct {
    SampleRing history;
    FaultEvent event;
    uint16_t post_count;
    uint8_t active;
} Capture;

/* Storage owns event while in_use is set. Only the sampler calls these functions. */
unsigned Capture_Push(Capture *capture, const Sample *sample, int trigger, int in_use, int synthetic);
int Capture_Gap(Capture *capture);
#endif
