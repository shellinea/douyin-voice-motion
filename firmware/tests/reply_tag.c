#include "face_motion.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(!motion_pick("unknown",false,0).pending);
    assert(motion_pick("happy",false,0).pending);
    unsigned count = 0;
    for (unsigned i=0; i<sizeof(tag_profiles)/sizeof(tag_profiles[0]); i++) {
        const tag_profile_t *p = &tag_profiles[i];
        for (unsigned a=0; a<3; a++) {
            for (unsigned h=0; h<3; h++) for (unsigned t=0; t<3; t++) {
                tag_plan_t plan = motion_pick(p->name,false,t+90000*h+3*a+9*40*a);
                assert(plan.pending && plan.timing==t);
                if (i<9) {
                    assert(plan.strength==a && plan.hold==p->hold_ms[h]);
                    assert(plan.hold>=1000 && (!h || plan.hold>=p->hold_ms[h-1]+500));
                    assert(plan.duration==tag_entry_ms(plan.variant,plan.speed)+plan.hold);
                }
                assert(plan.variant>=p->first && plan.variant<p->first+p->count);
                uint32_t start=UINT32_MAX-100, end=start+plan.duration;
                assert(tag_allow_audio(&plan,start)==(t!=TAG_BEFORE));
                assert(tag_visible(plan,start)==(t!=TAG_AFTER));
                assert(!!tag_sample(&plan,0,start+179).pulse == (t!=TAG_WITH));
                assert((tag_sample(&plan,0,start+180).pulse==0)==(t==TAG_WITH));
                if (t==TAG_BEFORE) {
                    assert(!tag_allow_audio(&plan,end+plan.reset-1));
                    assert(tag_allow_audio(&plan,end+plan.reset));
                }
                assert(!tag_visible(plan,end));
                tag_idle(&plan,end+200);
                assert(!tag_visible(plan,end+200));
                plan.drained=true;
                tag_idle(&plan,end+300);
                assert(tag_visible(plan,end+300)==(t==TAG_AFTER));
                tag_idle(&plan,end+400);
                assert(!tag_visible(plan,end+300+plan.duration));
                plan=(tag_plan_t){0};
                tag_idle(&plan,end+500);
                assert(!tag_visible(plan,end+500) && tag_allow_audio(&plan,end+500));
                ++count;
            }
        }
    }
    printf("%u cases passed\n",count);
}
