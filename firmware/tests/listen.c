#include <assert.h>
#include <stdio.h>
#include "listen_rhythm.h"

/* Match the real consumer: publish every window, sample on action boundaries. */
static void feed(int level, unsigned windows)
{
    int16_t samples[160];
    for (int i=0; i<160; ++i) samples[i]=(int16_t)level;
    const uint8_t *p=(const uint8_t*)samples;
    uint32_t id=listen_session();
    while (windows--) {
        listen_feed(id,p,37);
        listen_feed(id,p+37,283);
    }
}

static void expect_pose(listen_kind_t kind, unsigned bits)
{
    listen_move_t m=listen_take(false,bits);
    assert(m.kind==kind && m.blinks==0);
    unsigned base=kind==LN_HIGH ? 1900 : 900;
    assert(m.pulse==base+50*((bits>>1)%3));
    const unsigned normal[]={100,200,350}, high[]={100,180,300}, holds[]={500,1000,2000};
    assert(m.out==(kind==LN_HIGH ? high : normal)[bits/6%3]);
    assert(m.hold==holds[bits/18%3] && m.back==180 && m.open_hold==0);
    assert(!listen_take(false,bits).pulse);
}

int main(void)
{
    /* One full cycle for poses (54) and pause groups (12). */
    for (unsigned bits=0; bits<108; ++bits) {
        listen_vad(true);
        feed(0,200);
        assert(!listen_take(false,bits).pulse);
        feed(2200,18);
        assert(!listen_take(false,bits).pulse);
        feed(2200,1);
        expect_pose(LN_NORMAL,bits);
        feed(2200,120);
        expect_pose(LN_NORMAL,bits);
        feed(8500,30);
        expect_pose(LN_HIGH,bits);
        feed(8500,210);
        expect_pose(LN_HIGH,bits);
        feed(0,11);
        assert(!listen_take(false,bits).pulse);
        feed(0,1);
        listen_move_t blink=listen_take(false,bits);
        assert(blink.kind==LN_PAUSE && blink.blinks==1+(bits&1));
        assert(blink.pulse==600+25*((bits>>1)%3));
        unsigned ms=(blink.out+blink.hold+blink.back+blink.open_hold+20)*blink.blinks;
        bool slow=bits/6%2;
        assert(blink.out==(slow ? 500 : 120));
        assert(blink.hold==(slow ? 200 : 60));
        assert(blink.back==(slow ? 600 : 140));
        assert(blink.open_hold==(slow ? 180 : 100));
        assert(ms==(slow ? 1500 : 440)*blink.blinks);
        feed(0,400);
        assert(!listen_take(false,bits).pulse);
        feed(2400,45);
        feed(0,30);
        assert(listen_take(false,bits).kind==LN_PAUSE);
    }

    /* A loud first syllable must not lock into a normal hold at 30 ms. */
    listen_vad(true);
    feed(-32768,18);
    assert(!listen_take(false,0).pulse);
    feed(-32768,1);
    expect_pose(LN_HIGH,0);

    /* Relative accent below the absolute threshold, then multiple
     * changes while the servo is occupied. Obsolete cues must not queue. */
    listen_vad(true);
    feed(2000,50);
    feed(4500,10);
    expect_pose(LN_HIGH,1);
    feed(9000,40);
    feed(0,40);
    feed(2100,60);
    expect_pose(LN_NORMAL,0);
    feed(0,40);
    feed(2200,2);  /* speech resumed before dispatch; discard the old pause */
    assert(!listen_take(false,0).pulse);
    feed(2200,40);
    feed(0,30);
    uint32_t old=listen_session();
    listen_vad(false);
    assert(!listen_active() && !listen_take(false,0).pulse);
    feed(8500,100);
    assert(!listen_active());
    listen_vad(true);
    uint8_t buf[640]={0};
    listen_feed(old,buf,sizeof buf);
    assert(!listen_active() && !listen_take(false,0).pulse);
    /* Only a completed hold can take a confirmed final pause. A new VAD
     * or a VAD end with no actual pause must never synthesize a blink. */
    feed(2500,80);
    feed(0,15);
    listen_vad(false);
    assert(listen_take(true,1).blinks==2);
    assert(!listen_take(true,1).pulse);
    listen_vad(true);
    feed(2500,80);
    listen_vad(false);
    assert(!listen_take(true,1).pulse);
    listen_vad(true);
    feed(2500,80);
    feed(0,15);
    listen_vad(false);
    listen_vad(true);
    assert(!listen_take(true,1).pulse);
    puts("V5: 27 variants per pose, 12 blink groups, split PCM, onset, accent, latest only, pause dedup and VAD reset PASS");
}
