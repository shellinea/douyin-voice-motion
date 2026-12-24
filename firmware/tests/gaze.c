#include "eye_gaze.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    for (int angle = 0; angle <= 180; ++angle) {
        gaze_t g = {0};
        uint32_t t = UINT32_MAX - 1800;
        assert(!gaze_tick(&g, t, false).ms);
        gaze_phase(&g, GAZE_LISTEN, t);
        gaze_located(&g, angle, t);
        gaze_located(&g, -1, t);
        int x = doa_pulse_us(angle);
        assert(g.anchor == x);
        gaze_phase(&g, GAZE_WAIT, t + 100);
        assert(!gaze_tick(&g, t + 449, false).ms);
        assert(!gaze_tick(&g, t + 2000, true).ms);
        gaze_move_t m = gaze_tick(&g, t + 2180, false);
        assert(m.y >= 1700 && m.y <= 1745 && m.x >= 700 && m.x <= 2100);
        gaze_phase(&g, GAZE_SPEAK, t + 2200);
        m = gaze_tick(&g, t + 2200, false);
        assert(!m.ms); // Speech takes ownership, no timer-driven glances.
        gaze_phase(&g, GAZE_LISTEN, t + 2200);
        m = gaze_tick(&g, t + 2200, false);
        assert(m.x == x && m.y == 1500);
        t += 2200;
        for (int n = 0; n < 100; ++n) {
            assert(g.interval >= 2200 && g.interval <= 3300);
            t += g.interval;
            m = gaze_tick(&g, t, false);
            if (g.aside) {
                assert(g.listened_aside && m.y == 1500 && g.interval == 1080);
                t += g.interval;
                assert(gaze_tick(&g, t, false).x == x);
                t += g.interval;
                m = gaze_tick(&g, t, false);
            }
            assert(m.x >= 700 && m.x <= 2100 && m.x != x);
            assert(m.x >= x-130 && m.x <= x+130 && m.y >= 1585 && m.y <= 1595);
            t += g.interval;
            m = gaze_tick(&g, t, false);
            assert(m.x >= 700 && m.x <= 2100 && g.offset && !g.follow);
            t += g.interval;
            m = gaze_tick(&g, t, false);
            assert(m.x == x && m.y == 1500);
        }
        gaze_phase(&g, GAZE_LISTEN, t);
        gaze_phase(&g, GAZE_WAIT, t+10);
        gaze_tick(&g, t+20, false);
        gaze_phase(&g, GAZE_SPEAK, t+50);
        assert(!gaze_tick(&g, t+50, false).ms && !g.thought);
        gaze_phase(&g, GAZE_IDLE, t+100);
        gaze_expire(&g, t+30099);
        assert(g.anchor == x);
        gaze_phase(&g, GAZE_LISTEN, t+30100);
        assert(!g.anchor && gaze_tick(&g, t+30100, false).x == 1500);
    }
    gaze_t g = {0};
    gaze_phase(&g, GAZE_WAIT, 0);
    assert(gaze_tick(&g, 400, false).y == 1700);
    assert(!gaze_tick(&g, 1979, false).ms);
    assert(gaze_tick(&g, 1980, false).y == 1500);
    assert(gaze_tick(&g, 8000, false).ms && !g.thinking);
    gaze_phase(&g, GAZE_LISTEN, 8010);
    gaze_located(&g, 150, 8020);
    gaze_phase(&g, GAZE_WAIT, 8100);
    assert(!gaze_tick(&g, 8500, false).ms);
    assert(gaze_tick(&g, 10200, false).y >= 1700);
    gaze_phase(&g, GAZE_LISTEN, 10210);
    assert(gaze_tick(&g, 10210, false).x == 700);
    puts("Gaze: 181 angles, 18100 offsets, hold, thinking, return, interruption, expiry, wrap PASS");
}
