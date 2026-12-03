#include "ring_buffer.h"
#include <string.h>

void Ring_Push(SampleRing *ring, const Sample *sample)
{
    ring->samples[ring->next] = *sample;
    if (++ring->next == PRE_SAMPLE_COUNT) ring->next = 0;
    if (ring->count < PRE_SAMPLE_COUNT) ++ring->count;
}

void Ring_Copy(const SampleRing *ring, Sample *destination)
{
    uint16_t start = ring->count == PRE_SAMPLE_COUNT ? ring->next : 0;
    uint16_t tail = PRE_SAMPLE_COUNT - start;
    if (tail > ring->count) tail = ring->count;
    memcpy(destination, &ring->samples[start], tail * sizeof(Sample));
    memcpy(destination + tail, ring->samples, (ring->count - tail) * sizeof(Sample));
}
