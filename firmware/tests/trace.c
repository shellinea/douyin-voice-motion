/* Host trace: feed 10 ms in playback time. Same test harness for V1 and V2.
 * Counts software targets, NOT motion measured at the physical servo. */
#include <stdio.h>
#include <assert.h>
#include "mouth_rhythm.h"
#ifndef MOUTH_V2
typedef bool mr_pose_t;
#define MR_OPEN true
#define MR_CLOSED false
#endif

int main(int argc,char **argv) {
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb");
    assert(f);
    int t=0, start=0, longest=0, holds=0, opens=0, shut=0, soft=0;
    int busy=0, tail=0, duration=0;
    uint32_t revision=0, applied=0;
    mr_pose_t prev=MR_CLOSED;
    mouth_rhythm_start();
    for (;;) {
        uint8_t buf[320];
        size_t n=fread(buf,1,sizeof buf,f);
        if(n) {
            mouth_rhythm_feed(buf,n,t*1000LL);
            duration=t+10;
        } else {
            if(!tail++) mouth_rhythm_finish();
            if(tail>50) break;
        }
        t+=10;
        bool urgent;
        mr_pose_t pose;
        if(!mouth_rhythm_target(t*1000LL,&revision,&pose,&urgent)
           || revision==applied) continue;
#ifdef MOUTH_V2
        if(!mr_can_move(pose,urgent,t,busy)) continue;
#else
        if(!urgent && t<busy) continue;
#endif
        applied=revision;
        if(pose==prev) continue;
        if(prev==MR_OPEN) {
            if(t-start>longest) longest=t-start;
            if(t-start>=1000) holds++;
        }
        if(pose==MR_OPEN) {opens++;start=t;}
        else if(pose==MR_CLOSED) shut++;
        else soft++;
        prev=pose;
#ifdef MOUTH_V2
        busy=t+mr_move_ms(pose);
#else
        busy=t+100;
#endif
    }
    assert(!ferror(f) && duration && prev==MR_CLOSED);
    fclose(f);
    printf("%d,%d,%d,%d,%d,%d\n",duration,opens,soft,shut,longest,holds);
    return 0;
}
