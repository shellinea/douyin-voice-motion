#include "speech_face.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    for (int a = 0; a <= 180; ++a) {
        unsigned x = doa_pulse_us(a);
        view_history_t views = {0};
        speech_face_t s = {0};
        unsigned mask = 0, departures = 0, began = 0, returned = 0;
        unsigned previous = 0, side = 0;
        bool looking_away = false;
        unsigned counts[4] = {0}, transitions = 0, last = 0;
        for (unsigned t = 0; t <= 90000; t += 10) {
            face_input_t in = {.now = UINT32_MAX - 3600 + t, .smile = {.allowed = true}};
            mr_pose_t pose = t % 300 < 170 ? MR_OPEN : MR_RELAX;
            gaze_move_t m = speech_face_tick(&s, &in, pose, x, true, t < 2180, &views);
            if (t < 2180) assert(!m.ms);
            if (!m.ms) continue;
            assert(m.x >= 700 && m.x <= 2100 && m.y >= 1290 && m.y <= 1745);
            assert(t-last >= 500);
            last = t;
            if (s.focus == ASIDE) {
                assert(views.last >= 1 && views.last <= 8);
                assert(views.last != previous);
                previous = views.last;
                mask |= 1u << (views.last - 1);
                if (!looking_away) {
                    if (departures) assert(t-returned >= 3000);
                    ++departures;
                    began = t;
                    side = m.x > x ? 1 : m.x < x ? 2 : 0;
                } else {
                    assert(side == (m.x > x ? 1u : 2u));
                }
                looking_away = true;
                if (m.x != x) {
                    unsigned dx = m.x > x ? m.x-x : x-m.x;
                    assert(dx >= 300 && dx <= 550);
                }
            } else if (looking_away) {
                assert(t-began >= 800 && t-began <= 2000);
                assert(m.x == x && m.y == 1500);
                returned = t;
                looking_away = false;
            }
            if (s.focus == TRIANGLE && !s.follow) ++transitions;
            ++counts[s.focus];
        }
        assert(s.spent[CONTACT] >= 51000 && s.spent[CONTACT] <= 57000);
        assert(transitions > 5 && counts[ASIDE] > 4 && counts[EMPHASIS] > 4);
        if (x == 1500) assert(mask == 255);
        if (a == 90) printf("90s speech (ms): contact %u triangle %u aside %u emphasis %u\n",
            s.spent[0],s.spent[1],s.spent[2],s.spent[3]);
    }
    // A new phrase cancels a pending second step immediately.
    view_history_t views = {0};
    speech_face_t s = {0};
    for (unsigned t = 0; t <= 12000; t += 10) {
        face_input_t in = {.now = t};
        speech_face_tick(&s, &in, t%300 < 170 ? MR_OPEN : MR_RELAX, 1500, true, false, &views);
        if (s.focus != ASIDE) continue;
        assert(s.second != VIEW_NONE);
        in.now += 160;
        speech_face_tick(&s, &in, MR_CLOSED, 1500, true, false, &views);
        in.now += 100;
        gaze_move_t m = speech_face_tick(&s, &in, MR_OPEN, 1500, true, false, &views);
        assert(in.cue == FACE_RESUME && m.x == 1500 && m.y == 1500);
        assert(!s.away && s.second == VIEW_NONE);
        assert(!view_ready(&views, in.now));
        break;
    }
    assert(views.last != 0);
    puts("Natural gaze: 181 angles, direct transitions, timing, travel, wrap PASS");
}
