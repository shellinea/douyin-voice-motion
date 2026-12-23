/* Host tests: feed actual 16 kHz PCM in uneven chunks, without hardware. */
#include <stdio.h>
#include <assert.h>
#include "mouth_rhythm.h"
#include "brow_rhythm.h"

static int64_t clock_us;
static void begin(void)
{
    mouth_rhythm_start();
    clock_us = 1000000;
}

static void feed(unsigned frames, int level)
{
    int16_t samples[160];
    for (int i = 0; i < 160; ++i) samples[i] = (int16_t)(i%2 ? level : -level);
    const uint8_t *data = (const uint8_t *)samples;
    while (frames--) {
        mouth_rhythm_feed(data, 37, clock_us);
        mouth_rhythm_feed(data + 37, 283, clock_us);
        clock_us += 10000;
    }
}

static unsigned accent(int level)
{
    begin();
    feed(55, 3000);
    feed(15, level);
    return brow_take(clock_us+80000);
}

int main(void)
{
    assert(!accent(3000));
    assert(!accent(4100));
    assert(accent(4400) == BR_MILD);
    assert(accent(5600) == BR_MEDIUM);
    assert(accent(7800) == BR_STRONG);
    begin(); feed(100, 0); feed(10, 8000); feed(20, 0);
    assert(!brow_take(clock_us+80000));
    begin(); feed(80, 2000); feed(1, 32767); feed(9, 2000);
    assert(!brow_take(clock_us+80000));
    begin(); feed(80, 2000); feed(11, 0);
    assert(!brow_take(clock_us+80000));
    feed(1, 0);
    assert(!brow_take(clock_us+79999));
    assert(brow_take(clock_us+80000) == BR_PAUSE_BLINK);
    feed(210,0); assert(!brow_take(clock_us+80000));
    begin(); feed(50, 2600); feed(12, 0); feed(55, 2600); feed(12, 0);
    mouth_rhythm_finish();
    assert(brow_take(1700000)==BR_PAUSE_BLINK);
    /* A second pause reaches ServoCtrl; the actual blink guard owns spacing. */
    assert(brow_take(clock_us+80000)==BR_PAUSE_BLINK);
    begin(); feed(50,3000); feed(12,0); mouth_rhythm_cancel();
    assert(!brow_take(clock_us+80000));
    begin(); feed(50,3000); feed(12,0); clock_us+=500000; feed(1,1000);
    assert(!brow_take(clock_us+80000));
    begin(); feed(50,3000); feed(12,0);
    assert(!brow_take(clock_us+180001));
    begin(); feed(100,-32768);
    assert(!brow_take(clock_us+80000));
    begin(); feed(60,3300); mouth_rhythm_finish(); mouth_rhythm_finish();
    assert(brow_owns_tail(clock_us+300000));
    assert(brow_take(clock_us+80000)==BR_END_BLINK);
    assert(!brow_take(clock_us+90000));
    assert(!brow_owns_tail(clock_us+880000));
    begin(); feed(50,3000); feed(12,0); mouth_rhythm_finish();
    assert(brow_take(clock_us+80000)==BR_PAUSE_BLINK);
    assert(!brow_take(clock_us+90000));
    begin(); feed(60,3000); mouth_rhythm_cancel(); mouth_rhythm_finish();
    assert(!brow_take(clock_us+80000) && !brow_owns_tail(clock_us));
    begin(); feed(60,5000); feed(15,2200);
    assert(brow_take(clock_us+80000)==BR_SOFT);
    brow_guard_t g={0};
    brow_move_t act=brow_pick(BR_STRONG,80);
    brow_commit(&g,BR_STRONG,1000000,act);
    assert(!brow_allowed(&g,BR_PAUSE_BLINK,1500000));
    assert(brow_allowed(&g,BR_PAUSE_BLINK,1800000));
    assert(!brow_allowed(&g,BR_STRONG,4799999));
    assert(brow_allowed(&g,BR_STRONG,4800000));
    brow_commit(&g,BR_PAUSE_BLINK,1800000,brow_pick(BR_PAUSE_BLINK,0));
    assert(!brow_allowed(&g,BR_END_BLINK,3499999));
    assert(brow_allowed(&g,BR_END_BLINK,3500000));
    assert(!brow_pick(BR_SOFT,0xffffffff).pulse);
    assert(brow_pick(BR_SOFT,0).pulse>=1000);
    assert(brow_pick(BR_SOFT,0x40000000).pulse<=950);
    brow_commit(&g,BR_SOFT,5000000,brow_pick(BR_SOFT,0));
    brow_commit(&g,BR_PAUSE_BLINK,6000000,brow_pick(BR_PAUSE_BLINK,0));
    assert(!brow_allowed(&g,BR_SOFT,9999999));
    assert(brow_allowed(&g,BR_SOFT,10000000));
    for(int k=BR_MILD;k<=BR_SOFT;k++){
        brow_move_t a=brow_pick((brow_kind_t)k,0), b=brow_pick((brow_kind_t)k,80);
        assert(a.pulse<b.pulse && a.out_ms<b.out_ms && a.hold_ms<b.hold_ms && a.back_ms<b.back_ms);
        for(unsigned i=0;i<81;i++){
            brow_move_t mv=brow_pick((brow_kind_t)k,i);
            assert(mv.pulse>=600 && mv.pulse<=1900 && mv.out_ms>=100);
            assert(mv.out_ms<mv.back_ms && mv.hold_ms<=220);
        }
    }
    for (unsigned i=0; i<81; ++i) {
        brow_move_t m=brow_pick(BR_SOFT,0x40000000u+i);
        assert(m.pulse>=850 && m.pulse<=950 && m.hold_ms<=30 && m.out_ms<m.back_ms);
    }
    puts("V4.1: accent, soft, pause, finish, dedup, cancel, rebase, clocks, cooldown and profiles PASS");
}
