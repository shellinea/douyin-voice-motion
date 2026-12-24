#include "dialogue_smile.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    smile_state_t s = {0};
    smile_input_t in = {.allowed = true};
    assert(!smile_tick(&s, in, false).ms);  // shared player alone
    in.phase = GAZE_LISTEN;
    assert(smile_tick(&s, in, false).pulse == 1290);
    assert(!smile_tick(&s, in, false).ms);
    in.phase = GAZE_WAIT;
    assert(smile_tick(&s, in, false).pulse == 1100);
    in.phase = GAZE_SPEAK;
    in.jaw = MR_OPEN;
    assert(smile_tick(&s, in, false).pulse == 1495);
    in.now = 150; in.jaw = MR_RELAX;
    assert(!smile_tick(&s, in, false).ms);
    in.now = 300; in.jaw = MR_OPEN;
    assert(smile_tick(&s, in, false).pulse == 1550);
    in.now = 420; in.jaw = MR_CLOSED;
    assert(!smile_tick(&s, in, false).ms);
    in.now = 520; in.jaw = MR_OPEN;
    assert(!smile_tick(&s, in, false).ms);
    in.now = 750;
    assert(!smile_tick(&s, in, false).ms);
    in.now = 980;
    assert(smile_tick(&s, in, false).pulse == 1370);
    in.now = 1260; in.jaw = MR_CLOSED;
    assert(smile_tick(&s, in, false).pulse == 1220);
    in.now = 1330; in.jaw = MR_OPEN;
    assert(smile_tick(&s, in, false).pulse == 1440);
    in.generation++; in.jaw = MR_CLOSED;
    assert(smile_tick(&s, in, false).pulse == 1220);
    in.jaw = MR_OPEN;
    in.phase = GAZE_LISTEN;
    assert(smile_tick(&s, in, false).pulse == 1290);
    in.phase = GAZE_IDLE;
    assert(smile_tick(&s, in, false).pulse == 1100);
    assert(!s.target && !smile_tick(&s, in, false).ms);
    in.phase = GAZE_SPEAK;
    in.elapsed = 0;
    in.allowed = false;
    assert(!smile_tick(&s, in, false).ms);
    in.allowed = true;
    assert(!smile_tick(&s, in, true).ms);
    s.stopped = true;
    assert(!smile_tick(&s, in, false).ms);
    in.phase = GAZE_IDLE;
    assert(!smile_tick(&s, in, false).ms && !s.stopped);
    in.phase = GAZE_SPEAK;
    assert(smile_tick(&s, in, false).pulse == 1495);
    in.phase = GAZE_IDLE;
    assert(smile_tick(&s, in, false).pulse == 1100);
    const unsigned widths[] = {1600,1550,1510}, holds[] = {860,680,490};
    for(unsigned k=0;k<3;k++) {
        s=(smile_state_t){0};
        in=(smile_input_t){.allowed=true,.phase=GAZE_SPEAK,.jaw=MR_OPEN};
        for(unsigned t=0;t<=1550;t+=10) {
            in.now=t;
            in.jaw=t>500 && t<650+k*130 ? MR_RELAX : MR_OPEN;
            smile_tick(&s,in,false);
            if(t==650+k*130) assert(s.target==widths[k] && s.peak_ms==holds[k]);
            if(t==650+k*130+holds[k]-10) assert(s.target==widths[k]);
            if(t==650+k*130+holds[k]) assert(s.target==1370);
        }
    }
    puts("Smile: idle, listen, wait, short/long reply, interruption, priority, stop PASS");
}
