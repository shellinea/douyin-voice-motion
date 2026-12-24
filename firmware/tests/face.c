#include "speech_face.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    for (int a = 0; a <= 180; ++a) {
        speech_face_t speech = {0};
        gaze_t g = {.seed = a};
        face_state_t f = {.seed = a};
        smile_state_t s = {0};
        uint32_t start = UINT32_MAX - 1240;
        unsigned glances = 0, blinks = 0, thoughts = 0;
        for (unsigned t = 0; t <= 20000; t += 10) {
            uint32_t now = start + t;
            gaze_phase_t phase = t < 4000 ? GAZE_LISTEN : t < 7800 ? GAZE_WAIT :
                                 t < 18000 ? GAZE_SPEAK : t < 19500 ? GAZE_LISTEN : GAZE_IDLE;
            gaze_phase(&g, phase, now);
            bool locate = t == 0 || t == 18000;
            if (locate) gaze_located(&g, t ? 180-a : a, now);
            bool guard = gaze_protected(&g, now);
            if (t < 18000) assert(guard == (t < 2180));
            gaze_move_t m = gaze_tick(&g, now, t < 180 || (t >= 18000 && t < 18180));
            face_input_t in = {.now = now, .cue = face_cue(&g, locate, m.ms != 0),
                .smile = {.allowed = true, .phase = phase, .elapsed = now - g.since}};
            mr_pose_t pose = t % 2300 >= 1900 ? MR_CLOSED : t % 280 < 150 ? MR_OPEN : MR_RELAX;
            if (phase == GAZE_SPEAK)
                m = speech_face_tick(&speech, &in, pose, g.anchor, true, guard, &g.views);
            face_move_t fm = face_tick(&f, in, pose != MR_CLOSED, false);
            in.smile.now = now; in.smile.jaw = pose;
            smile_move_t sm = smile_tick(&s, in.smile, false);
            if (sm.ms) assert(sm.pulse >= 1100 && sm.pulse <= 1600);
            if (fm.ms) assert(fm.brow >= 700 && fm.brow <= 1720);
            if (m.ms) assert(m.x >= 700 && m.x <= 2100 && m.y >= 1290 && m.y <= 1745);
            if (guard) assert(!m.ms);
            if (m.ms && g.offset && t >= 2180 && t < 4000) ++glances;
            if (in.cue == FACE_THINK) ++thoughts;
            if (fm.brow == 700) ++blinks;
            if (t == 90) assert(fm.brow == 1680);
            if (t == 180) assert(!sm.ms && s.target == 1290);
            if (t == 7800) assert(m.x == doa_pulse_us(a) && m.y == 1500);
            if (t == 18000) assert(g.anchor == doa_pulse_us(180-a));
            if (t >= 19500) assert(!s.target && !f.brow);
        }
        assert(glances && thoughts == 1 && blinks >= 4 && blinks <= 10);
    }
    face_state_t f = {0};
    face_input_t in = {.smile = {.allowed = true, .phase = GAZE_SPEAK}};
    face_tick(&f, in, true, false);
    in.now = 2600;
    face_tick(&f, in, true, false);
    in.now = 2750;
    assert(face_tick(&f, in, false, false).brow == 700);
    assert(f.close_ms == 230 && f.hold_ms == 180);
    in.now += 400;
    assert(!face_tick(&f, in, false, false).ms);
    in.now += 10;
    assert(face_tick(&f, in, false, false).brow == 1500);
    in.now += 5000;
    assert(!face_tick(&f, in, false, true).ms);
    f.stopped = true;
    assert(!face_tick(&f, in, false, false).ms);
    puts("Face: 181 simulated conversations, gaze guard, lag, pause blink, interruption, release PASS");
}
