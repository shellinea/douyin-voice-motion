#include "face_motion.h"
#include <assert.h>
#include <stdio.h>

typedef struct { unsigned pulse, move, hold; const char *name; } Step_t;
static uint16_t expression_transition_time;
static unsigned draws[2], consumed, mask;
static tag_plan_t plan;

// Replay the actual legacy function and compare each step with the new track.
static void start_servo_sequence(int servo, const Step_t *steps, int count,
                                 int index, bool reverse, int loops)
{
    const tag_step_t *track=reference_variants[plan.variant].channel[servo-1];
    assert(track);
    mask |= 1u << (servo-1);
    int direction=1;
    for (;;) {
        assert(track->pulse==steps[index].pulse);
        assert((track->move ? track->move : plan.speed)==steps[index].move);
        assert(track->hold==steps[index].hold);
        ++track;
        if (index+direction >= count || index+direction < 0) {
            if (!reverse || (direction<0 && --loops==0)) break;
            direction=-direction;
        }
        index+=direction;
    }
    assert(!track->pulse);
}

#define rand() draws[consumed++]
#include "reference_moves.inc"
#undef rand

int main(void)
{
    void (*legacy[])(void)={servo_Happy_sequence,servo_surprised_sequence,
        servo_Embarrassed_sequence,servo_Frustrated_sequence,servo_Tired_action,
        servo_Disdainful_sequence,servo_Cute_action,servo_Quirky_action,servo_Confident_action};
    static const unsigned happy[2][3][3]={
        {{850,1650,1350},{900,1700,1300},{950,1750,1250}},
        {{1300,1600,1250},{1400,1650,1200},{1500,1700,1150}}
    };
    unsigned combinations=0;
    for (unsigned i=0;i<9;i++) {
        const tag_profile_t *p=&tag_profiles[i];
        for (unsigned b=0;b<p->count;b++) for (unsigned h=0;h<3;h++) {
            for (unsigned a=0;a<3;a++) for (unsigned t=0;t<3;t++) {
                unsigned draw=t+3*a+9*(p->count==2 ? b*50 : b*33)+90000*h;
                tag_plan_t solo=motion_pick(p->name,true,draw);
                tag_plan_t spoken=motion_pick(p->name,false,draw);
                assert(solo.variant==p->first+b && spoken.variant==solo.variant);
                assert(solo.strength==a && spoken.strength==a);
                assert(solo.hold==p->hold_ms[h] && spoken.hold==solo.hold);
                assert(solo.duration==spoken.duration && solo.duration<6000);
                assert(spoken.timing==t && solo.timing==TAG_BEFORE);
                if (i==0) {
                    assert(tag_sample(&solo,0,0).pulse==happy[b][a][0]);
                    assert(tag_sample(&solo,1,0).pulse==happy[b][a][1]);
                    assert(tag_sample(&solo,4,0).pulse==happy[b][a][2]);
                }
                bool changed=false;
                for (unsigned ms=0;ms<solo.duration;ms+=10) for (unsigned c=0;c<5;c++) {
                    tag_step_t x=tag_sample(&solo,c,ms);
                    assert(x.pulse>=500 && x.pulse<=2100 && x.move>0);
                    tag_plan_t natural=solo; natural.strength=1;
                    if (x.pulse!=tag_sample(&natural,c,ms).pulse) changed=true;
                }
                assert(changed==(a!=1));
                combinations++;
            }
        }
    }
    assert(combinations==486);
    puts("486 variant/strength/dwell/phase combinations PASS");
    unsigned seen=0;
    for (unsigned i=0;i<11;++i) {
        const tag_profile_t *profile=&tag_profiles[i];
        for (unsigned branch=0;branch<100;++branch) for (unsigned speed=0;speed<100;++speed) {
            uint32_t draw=900*speed+9*branch+3*(speed%3)+TAG_WITH;
            plan=motion_pick(profile->name,true,draw);
            assert(plan.pending && plan.timing==TAG_BEFORE);
            if (i>=9) assert(plan.duration==(i==9 ? 4250 : 5500));
            else assert(plan.duration==tag_entry_ms(plan.variant,plan.speed)+profile->hold_ms[0]);
            if (i<9) {
                consumed=mask=0;
                draws[0]=(i==3 || i==5) ? speed : branch;
                draws[1]=i==5 ? branch : speed;
                legacy[i]();
                for (unsigned c=0;c<5;++c)
                    assert(!!(mask & (1u<<c)) == !!reference_variants[plan.variant].channel[c]);
            }
            if (seen & (1u<<plan.variant)) continue;
            seen |= 1u<<plan.variant;
            for (unsigned t=0;t<tag_duration_ms(plan);t+=10) {
                for (unsigned c=0;c<5;++c) {
                    tag_step_t step=tag_sample(&plan,c,t);
                    assert(step.move && step.pulse>=500 && step.pulse<=2100);

                }
            }
            plan=motion_pick(profile->name,false,draw);
            assert(tag_allow_audio(&plan,100));
            plan.drained=true;
            tag_idle(&plan,200);
            assert(tag_visible(plan,200) && !tag_sample(&plan,0,280).pulse);
            assert(!tag_visible(plan,100+tag_duration_ms(plan)));
        }
    }
    plan=motion_pick("Sleepy",true,3);
    assert(tag_sample(&plan,0,0).pulse==2100);
    plan=motion_pick("Angry",true,3);
    assert(tag_sample(&plan,3,0).pulse==2000);
    assert(seen==(1u<<21)-1);
    plan=motion_pick("GradualOpenEyes",true,0);
    assert(tag_sample(&plan,4,0).pulse==900 && tag_sample(&plan,4,1000).pulse==1200);
    assert(tag_sample(&plan,4,2700).pulse==1500);
    for (unsigned b=0;b<2;b++) {
        plan=motion_pick("Peek",true,b*450);
        assert(tag_sample(&plan,2,500).pulse==(b?2100:700));
        assert(tag_sample(&plan,2,2200).pulse==(b?700:2100));
        assert(tag_sample(&plan,4,1400).pulse==500 && tag_sample(&plan,4,3000).pulse==1500);
    }
    puts("90000 legacy comparisons, all 21 variants and staged eye poses PASS");
}
