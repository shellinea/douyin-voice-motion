#pragma once
#include "eye_gaze.h"
#include "mouth_rhythm.h"

enum { DIALOGUE_SMILE_MAX_US = 1600 };

typedef struct {
    gaze_phase_t phase;
    uint32_t elapsed;
    bool allowed;
    mr_pose_t jaw;
    uint32_t now, generation;
} smile_input_t;

typedef struct {
    uint16_t target;  // Zero means ordinary motor sequences own the corner.
    bool stopped, speaking, peak;
    bool has_open;
    uint16_t peak_us, peak_ms, onset_us, onset_ms;
    mr_pose_t previous;
    uint32_t generation, onset, last_voice, last_open, peak_at;
} smile_state_t;

typedef struct { uint16_t pulse, ms; } smile_move_t;

// Servo 2 rests at 1100 us. Existing full smiles use 1650-1700 us.
// Follow phrases on the applied jaw timeline, filtering short syllable gaps.
static inline smile_move_t smile_tick(smile_state_t *s, smile_input_t in, bool explicit_action)
{
    const smile_move_t none = {0};
    if (in.phase == GAZE_IDLE) s->stopped = false;
    if (!in.allowed || explicit_action || s->stopped || s->generation != in.generation ||
        in.phase != GAZE_SPEAK) {
        s->speaking = s->peak = s->has_open = false;
        s->previous = MR_CLOSED;
        s->generation = in.generation;
    }
    if (!in.allowed || explicit_action || s->stopped) return none;

    smile_move_t m;
    switch (in.phase) {
    case GAZE_LISTEN: m = (smile_move_t){1290, 360}; break;
    case GAZE_WAIT:   m = (smile_move_t){1100, 320}; break;
    case GAZE_SPEAK: {
        uint32_t now = in.now;
        if (in.jaw != MR_CLOSED) {
            if (!s->speaking || now - s->last_voice >= 280) {
                bool resume = s->speaking && now - s->last_voice < 950;
                s->onset_us = resume ? 1440 : 1495;
                s->onset_ms = resume ? 540 : 760;
                s->has_open = false;
                s->onset = now;
                s->peak = false;
            } else if (in.jaw == MR_OPEN && s->previous != MR_OPEN &&
                       s->has_open && now - s->last_open <= 520 && now - s->onset >= 240 &&
                       (!s->peak || now - s->peak_at >= 1800)) {
                // Time since the last open pose measures the intervening gap.
                uint32_t gap = now - s->last_open;
                s->peak_us = gap <= 170 ? DIALOGUE_SMILE_MAX_US : gap <= 310 ? 1550 : 1510;
                s->peak_ms = gap <= 170 ? 860 : gap <= 310 ? 680 : 490;
                s->peak = true;
                s->peak_at = now;
            }
            s->speaking = true;
            s->last_voice = now;
            if (in.jaw == MR_OPEN) { s->last_open = now; s->has_open = true; }
        }
        s->previous = in.jaw;
        if (!s->speaking || now - s->last_voice >= 280)
            m = (smile_move_t){1220, 350};
        else if (s->peak && now - s->peak_at < s->peak_ms)
            m = (smile_move_t){s->peak_us, 230};
        else if (now - s->onset < s->onset_ms)
            m = (smile_move_t){s->onset_us, 280};
        else
            m = (smile_move_t){1370, 400};
        break;
    }
    default:
        if (!s->target) return none;
        if (s->target == 1100) {
            s->target = 0;
            return none;
        }
        s->target = 0;
        return (smile_move_t){1100, 450};
    }
    if (s->target == m.pulse) return none;
    s->target = m.pulse;
    return m;
}
