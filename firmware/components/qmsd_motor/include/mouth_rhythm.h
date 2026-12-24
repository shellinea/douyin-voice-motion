#ifndef MOUTH_RHYTHM_H
#define MOUTH_RHYTHM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MOUTH_V2 1
typedef enum { MR_CLOSED = 0, MR_RELAX, MR_OPEN } mr_pose_t;

typedef enum { SOUND_NONE, SOUND_RISE, SOUND_STRONG, SOUND_CLUSTER } sound_event_t;
typedef struct {
    mr_pose_t pose;
    sound_event_t event;
    uint32_t generation;
} face_audio_t;

bool mouth_rhythm_poll(int64_t now_us, uint32_t *revision, mr_pose_t *pose, bool *urgent,
                       face_audio_t *face);

/* A new onset can interrupt a closing fade, including a previous stream's stop. */
static inline bool mr_can_move(mr_pose_t pose, bool urgent, int64_t now, int64_t ready)
{
    return urgent || pose == MR_OPEN || now >= ready;
}
static inline int mr_move_ms(mr_pose_t pose)
{
    return pose == MR_CLOSED ? 80 : 70;
}

/* Producer: audio_hardware_task only. Consumer: ServoCtrl only. */
void mouth_rhythm_start(void);
void mouth_rhythm_feed(const uint8_t *pcm, size_t bytes, int64_t enqueue_us);
void mouth_rhythm_finish(void);
void mouth_rhythm_cancel(void);
bool mouth_rhythm_target(int64_t now_us, uint32_t *revision, mr_pose_t *pose, bool *urgent);
uint16_t mouth_rhythm_pulse(mr_pose_t pose);

#endif
