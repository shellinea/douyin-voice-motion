#include <assert.h>
#include <stdio.h>
#include "speech_face.h"
#include "sound_events.h"

static mr_pose_t jaw;
static face_audio_t poll(int ms)
{
    uint32_t rev;
    bool urgent;
    face_audio_t a;
    mouth_rhythm_poll((int64_t)ms * 1000, &rev, &jaw, &urgent, &a);
    return a;
}

static void feed(int t, int level)
{
    int16_t pcm[160];
    for (int i=0; i<160; ++i) pcm[i]=(i&1)?level:-level;
    mouth_rhythm_feed((const uint8_t *)pcm, 101, t*1000LL);
    mouth_rhythm_feed((const uint8_t *)pcm+101, 219, t*1000LL);
}

int main(void)
{
    mouth_rhythm_start();
    assert(mr_can_move(MR_OPEN,false,20,80));
    assert(!mr_can_move(MR_RELAX,false,20,80));
    assert(mr_can_move(MR_CLOSED,true,20,80));
    feed(0,1500);
    feed(10,1500);
    poll(19); assert(jaw==MR_CLOSED);
    feed(20,1500);
    poll(20); assert(jaw==MR_OPEN);
    mouth_rhythm_finish();
    poll(29); assert(jaw==MR_OPEN);
    poll(30); assert(jaw==MR_CLOSED);

    mouth_rhythm_start();
    for (int t=0; t<600; t+=10) feed(0,t<300 ? 0 : 1500);
    poll(279); assert(jaw==MR_CLOSED);
    poll(280); assert(jaw==MR_OPEN);
    mouth_rhythm_cancel();
    assert(poll(410).pose==MR_CLOSED && jaw==MR_CLOSED);

    mouth_rhythm_start();
    for (int t=0; t<300; t+=10) feed(0,1500);
    assert(poll(0).pose==MR_CLOSED && jaw==MR_OPEN);
    assert(poll(109).pose==MR_CLOSED && poll(110).pose==MR_OPEN);
    mouth_rhythm_finish();
    assert(poll(300).pose==MR_OPEN && jaw==MR_CLOSED);
    assert(poll(380).pose==MR_CLOSED);
    mouth_rhythm_start();
    int peaks=0, clusters=0;
    for(int t=0;t<2400;t+=10) {
        int level = (t>=600 && t<710) || (t>=1150 && t<1260) ? 8000 : 1500;
        feed(t,level);
        face_audio_t a=poll(t);
        if(a.event==SOUND_STRONG) {++peaks; assert(t>=700 && t<=720);}
        if(a.event==SOUND_CLUSTER) {++clusters; assert(t>=1250 && t<=1270);}
    }
    assert(peaks==1 && clusters==1);
    for(int t=2400;t<2460;t+=10) feed(t,10000);
    mouth_rhythm_cancel();
    assert(!poll(2600).event && jaw==MR_CLOSED && poll(2600).pose==MR_CLOSED);
    sound_detector_t d={0};
    for(int i=0;i<400;++i) {
        unsigned v=i<100?0:i<200?32768:i<220?0:1300;
        if(i==320)v=32768;
        assert(!sound_window(&d,v*v));
    }
    int fast=0, combo=0, doubles=0;
    for(unsigned seed=0;seed<1000;seed++) {
        view_history_t v={.roll=seed};
        speech_face_t s={0};
        face_input_t in={.smile={.allowed=true},.blink_ready=true};
        int anchor=seed%2?700:2100;
        speech_face_tick(&s,&in,MR_OPEN,anchor,true,false,&v);
        in.now=2900; in.event=SOUND_STRONG; in.cue=FACE_NONE;
        assert(!speech_face_tick(&s,&in,MR_OPEN,anchor,true,true,&v).ms);
        assert(!s.pending_turn && !in.cue);
        gaze_move_t m=speech_face_tick(&s,&in,MR_OPEN,anchor,true,false,&v);
        if(in.cue==FACE_COMBO) {
            combo++;
            speech_face_t canceled=s;
            face_input_t cut=in;
            cut.now+=65; cut.event=SOUND_NONE; cut.generation++; cut.cue=FACE_NONE;
            view_history_t history=v;
            assert(!speech_face_tick(&canceled,&cut,MR_OPEN,anchor,true,false,&history).ms);
            assert(!canceled.pending_turn);
            face_state_t f={.phase=GAZE_SPEAK};
            assert(!m.ms && face_tick(&f,in,true,false).brow==700);
            assert(f.close_ms==160 && f.hold_ms==130 && f.open_ms==210);
            face_input_t check=in;
            check.cue=FACE_NONE;
            check.now+=280;
            assert(!face_tick(&f,check,true,false).ms);
            check.now+=10;
            assert(face_tick(&f,check,true,false).ms==210);
            in.now+=50; in.event=SOUND_NONE; in.cue=FACE_NONE;
            assert(!speech_face_tick(&s,&in,MR_OPEN,anchor,true,false,&v).ms);
            in.now+=10;
            m=speech_face_tick(&s,&in,MR_OPEN,anchor,true,false,&v);
        } else if(in.cue==FACE_FAST) fast++;
        if(m.ms) {
            assert(m.ms==150 && m.x>=700 && m.x<=2100);
            in.event=SOUND_NONE; in.now+=960;
            assert(speech_face_tick(&s,&in,MR_OPEN,anchor,true,false,&v).x==anchor);
            assert(!view_ready(&v,in.now));
        }
        face_state_t f={.phase=GAZE_SPEAK,.voiced=true,.last_voice=2600,.seed=seed};
        in=(face_input_t){.now=2750,.smile={.phase=GAZE_SPEAK,.allowed=true}};
        assert(face_tick(&f,in,false,false).brow==700);
        if (!f.second_blink) {
            assert(f.close_ms==230 && f.hold_ms==180);
            in.now+=410;
            assert(face_tick(&f,in,false,false).ms==290);
            continue;
        }
        in.now+=180;
        assert(face_tick(&f,in,false,false).brow==1500);
        if(f.second_blink) {
            face_state_t resumed=f;
            face_input_t voice=in;
            voice.now+=100;
            face_tick(&resumed,voice,true,false);
            assert(!resumed.second_blink);
        }
        in.now+=210;
        if(face_tick(&f,in,false,false).brow==700) {
            doubles++;
            assert(f.had_double && !f.second_blink);
            in.now+=180;
            assert(face_tick(&f,in,false,false).brow==1500);
        }
    }
    assert(fast && combo && doubles>40 && doubles<120);
    face_input_t in={.smile={.allowed=true}};
    speech_face_t s={0}; view_history_t v={0};
    speech_face_tick(&s,&in,MR_OPEN,1500,true,false,&v);
    in.now=2000;in.event=SOUND_CLUSTER;
    speech_face_tick(&s,&in,MR_OPEN,1500,true,false,&v);
    assert(in.cue==FACE_LIFT);
    face_state_t f={.phase=GAZE_SPEAK}; smile_state_t smile={0};
    face_tick(&f,in,true,false);
    in.cue=FACE_NONE;in.now+=90;
    assert(face_tick(&f,in,true,false).brow==1810);
    in.now+=90;face_tick(&f,in,true,false);
    in.smile.jaw=MR_OPEN;
    assert(smile_tick(&smile,in.smile,false).pulse==1495);
    printf("-50/80 ms timelines, onset rejection, peaks, cancellation, independent brow and smile PASS; 1000 seeds: fast=%d combo=%d double=%d\n",fast,combo,doubles);
}
