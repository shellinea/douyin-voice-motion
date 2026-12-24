#include "speech_face.h"
#include "mouth_rhythm_core.h"
#include <assert.h>
#include <stdio.h>

static unsigned simulate(unsigned seed, unsigned anchor, bool flat, unsigned hold_ms)
{
    mr_gate_t gate = {0};
    view_history_t views = {0};
    speech_face_t speech = {0};
    face_state_t f = {.seed = seed};
    smile_state_t s = {0};
    unsigned hash = 13, accents = 0, pauses = 0, resumes = 0;
    for (unsigned t = 0; t < 10000; t += 10) {
        unsigned sample = flat ? 2000 : t % 3200 >= 2600 ? 0 : t % 300 < 150 ? 2000 : 550;
        mr_pose_t next;
        if (mr_window(&gate, (uint64_t)sample * sample * MR_WINDOW_SAMPLES, &next))
            gate.pose = next;
        face_input_t in = {.now = UINT32_MAX - 2000 + t,
            .smile = {.allowed = true, .phase = GAZE_SPEAK, .elapsed = t}};
        gaze_move_t eyes = speech_face_tick(&speech, &in, gate.pose, anchor, true, t < hold_ms, &views);
        if (t < hold_ms) assert(!eyes.ms);
        if (eyes.ms) assert(eyes.x >= 700 && eyes.x <= 2100);
        if (in.cue == FACE_UP) ++accents;
        if (in.cue == FACE_PAUSE) ++pauses;
        if (in.cue == FACE_RESUME) {
            ++resumes;
            assert(eyes.x == anchor && eyes.y == 1500);
        }
        face_move_t brow = face_tick(&f, in, gate.pose != MR_CLOSED, false);
        in.smile.now = in.now; in.smile.jaw = gate.pose;
        smile_move_t corner = smile_tick(&s, in.smile, false);
        hash = hash * 31 + eyes.x + 3 * eyes.y + 7 * brow.brow + 11 * corner.pulse;
    }
    if (flat) assert(!accents && !pauses && !resumes);
    else assert(accents >= 1 && accents <= 2 && pauses == 3 && resumes == 3);
    return hash;
}

int main(void)
{
    // A phrase restart returns to a gentle smile.
    view_history_t views = {0};
    speech_face_t speech = {0};
    face_state_t face = {0};
    smile_state_t smile = {0};
    for (unsigned t = 0; t <= 780; t += 10) {
        face_input_t in = {.now = t, .smile = {.allowed = true}};
        bool voiced = t < 300 || t >= 600;
        speech_face_tick(&speech, &in, voiced ? MR_OPEN : MR_CLOSED, 1500, true, true, &views);
        face_tick(&face, in, voiced, false);
        in.smile.now = t; in.smile.jaw = voiced ? MR_OPEN : MR_CLOSED;
        smile_tick(&smile, in.smile, false);
        assert(smile.target <= 1600);
    }
    assert(smile.target == 1440);
    for (unsigned a = 0; a <= 180; ++a) {
        unsigned x = doa_pulse_us(a);
        unsigned timed = simulate(1, x, false, 2180);
        assert(timed == simulate(98123, x, false, 2180));
        assert(timed != simulate(1, x, true, 2180));
    }
    puts("Speech: PCM envelope, 2180 ms guard, pauses, return, flat tone, seed independence PASS");
}
