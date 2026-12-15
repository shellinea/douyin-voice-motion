#ifndef MOUTH_RHYTHM_H
#define MOUTH_RHYTHM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MOUTH_V2 1
typedef enum { MR_CLOSED = 0, MR_RELAX, MR_OPEN } mr_pose_t;

/* Do not schedule another regular fade before the previous one can finish. */
static inline int mr_move_ms(mr_pose_t pose)
{
    return pose == MR_OPEN ? 110 : pose == MR_RELAX ? 100 : 120;
}

/* Producer: audio_hardware_task only. Consumer: ServoCtrl only. */
void mouth_rhythm_start(void);
void mouth_rhythm_feed(const uint8_t *pcm, size_t bytes, int64_t enqueue_us);
void mouth_rhythm_finish(void);
void mouth_rhythm_cancel(void);
bool mouth_rhythm_target(int64_t now_us, uint32_t *revision, mr_pose_t *pose, bool *urgent);
uint16_t mouth_rhythm_pulse(mr_pose_t pose);

#endif
