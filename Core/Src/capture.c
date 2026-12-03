#include "capture.h"

unsigned Capture_Push(Capture *capture, const Sample *sample, int trigger, int in_use, int synthetic)
{
    unsigned result = 0;
    if (trigger) {
        if (in_use || capture->active || capture->history.count != PRE_SAMPLE_COUNT) {
            result = CAPTURE_DROPPED;
        } else {
            Ring_Copy(&capture->history, capture->event.samples);
            capture->event.trigger_ms = sample->time_ms;
            capture->event.synthetic = synthetic != 0;
            capture->post_count = 0;
            capture->active = 1;
        }
    }
    Ring_Push(&capture->history, sample);
    if (capture->active) {
        capture->event.samples[PRE_SAMPLE_COUNT + capture->post_count++] = *sample;
        if (capture->post_count == POST_SAMPLE_COUNT) {
            capture->active = 0;
            result |= CAPTURE_READY;
        }
    }
    return result;
}

int Capture_Gap(Capture *capture)
{
    int interrupted = capture->active;
    capture->history.count = 0;
    capture->history.next = 0;
    capture->active = 0;
    return interrupted;
}
