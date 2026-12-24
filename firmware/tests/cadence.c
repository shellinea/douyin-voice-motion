#include "speech_face.h"
#include <stdio.h>
#include <assert.h>
int main(void) {
    for (int scenario=0; scenario<3; scenario++) {
        speech_face_t s={0};
        face_state_t f={0};
        gaze_t g={0};
        gaze_phase(&g,scenario ? GAZE_SPEAK : GAZE_LISTEN,0);
        gaze_located(&g,90,0);
        int moves=0, blinks=0, x=1500,y=1500;
        for(unsigned t=0;t<90000;t+=10) {
            bool hold=gaze_protected(&g,t);
            face_input_t in={.now=t,.smile={.phase=g.phase,.allowed=true},
                .protected_eyes=hold,.blink_ready=!f.second_blink && t-f.last_blink>=BLINK_MIN_MS};
            mr_pose_t pose=scenario==2 && t%3200>=2600 ? MR_CLOSED : t%300<170 ? MR_OPEN : MR_RELAX;
            if(scenario==2 && t%1700==0) in.event=SOUND_STRONG;
            gaze_move_t m=scenario ? speech_face_tick(&s,&in,pose,1500,true,hold,&g.views) : gaze_tick(&g,t,false);
            if(!scenario) in.cue=face_cue(&g,t==0,m.ms!=0);
            if(m.ms && (m.x!=x || m.y!=y)) {moves++;x=m.x;y=m.y;}
            if(face_tick(&f,in,scenario && pose!=MR_CLOSED,false).brow==700) blinks++;
        }
        const int prior_moves[] = {71,91,71}, prior_blinks[] = {23,22,30};
        assert(moves > 30 && moves*100 < prior_moves[scenario]*85);
        assert(blinks > 10 && blinks*100 < prior_blinks[scenario]*90);
        printf("90s scenario %d moves=%d blinks=%d\n",scenario,moves,blinks);
    }
}
