#ifndef MOUTH_RHYTHM_H
#define MOUTH_RHYTHM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Producer: audio_hardware_task only. Consumer: ServoCtrl only. */
void mouth_rhythm_start(void);
void mouth_rhythm_feed(const uint8_t *pcm, size_t bytes, int64_t enqueue_us);
void mouth_rhythm_finish(void);
void mouth_rhythm_cancel(void);
bool mouth_rhythm_target(int64_t now_us, uint32_t *revision, bool *open, bool *urgent);
uint16_t mouth_rhythm_pulse(bool open);

#endif
