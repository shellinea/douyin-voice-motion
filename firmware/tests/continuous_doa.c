#include "eye_gaze.h"
#include <assert.h>
#include <stdio.h>

// Use historical report latencies with a shorter gap between speakers.
static void replay(unsigned delay, int angle) {
    uint32_t start=UINT32_MAX-750;
    doa_gate_t gate={0};
    gaze_t gaze={0};
    doa_begin(&gate,start-500);
    doa_report(&gate,20,start);
    assert(doa_poll(&gate,start,false)==20);
    gaze_located(&gaze,20,start);
    uint32_t second=start+450;
    doa_begin(&gate,second);
    int turns=0;
    for(unsigned t=0;t<2150;t++) {
        uint32_t now=second+t;
        if(t==delay) doa_report(&gate,angle,now);
        bool blocked=gaze_protected(&gaze,now) && !doa_fresh_vad(&gate,now);
        int a=doa_poll(&gate,now,blocked);
        if(t==900 && delay>900) assert(!doa_waiting(&gate,now));
        if(a>=0) {
            assert(a==angle && t>=delay);
            gaze_located(&gaze,a,now);
            turns++;
            doa_report(&gate,40,now+1);
        }
    }
    assert(turns==1 && gaze.anchor==doa_pulse_us(angle));
}
int main(void) {
    replay(594,50);
    replay(1073,110);
    replay(1205,110);
    replay(1205,90);
    doa_gate_t gate={0};
    doa_begin(&gate,0);
    assert(!doa_waiting(&gate,900) && doa_fresh_vad(&gate,900));
    assert(!doa_fresh_vad(&gate,2000));
    doa_report(&gate,90,1999);
    assert(doa_fresh_vad(&gate,2034));
    assert(doa_poll(&gate,2034,false)==90);
    doa_begin(&gate,2100);
    doa_report(&gate,110,3200);
    assert(doa_poll(&gate,3200,true)==-1); // Motor lock cancels the report.
    assert(!doa_fresh_vad(&gate,3201));
    doa_begin(&gate,4000);
    assert(doa_poll(&gate,6000,false)==-1 && !gate.awaiting);
    puts("Continuous VAD during previous hold: early, late, centre, duplicate, wrap PASS");
}
