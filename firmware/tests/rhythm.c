#include <assert.h>
#include <stdio.h>
#include "mouth_rhythm_core.h"

static int64_t now;
static mr_pose_t jaw;
static int opens, dips, closes;
static void tick(int level)
{
    int16_t pcm[160];
    for (int i=0; i<160; ++i) pcm[i]=(i&1)?level:-level;
    const uint8_t *b=(const uint8_t *)pcm;
    mouth_rhythm_feed(b, 101, now);
    mouth_rhythm_feed(b+101, sizeof pcm-101, now);
    now+=10000;
    uint32_t rev;
    bool urgent;
    mr_pose_t next;
    mouth_rhythm_target(now,&rev,&next,&urgent);
    if (next!=jaw) {
        opens += next==MR_OPEN;
        dips += next==MR_RELAX;
        closes += next==MR_CLOSED;
        jaw=next;
    }
}
static void repeat(int n, int level) { while (n--) tick(level); }

static int run(int period, int valley)
{
    mouth_rhythm_start();
    opens=dips=closes=0;
    for(int i=0;i<240;i++) tick((i%period) < period-valley ? 6000 : 1800);
    repeat(32,0);
    assert(jaw==MR_CLOSED);
    assert(closes==1);
    mouth_rhythm_finish();
    return opens;
}
int main(void)
{
    int slow=run(48,24), fast=run(24,12), flat=run(300,0);
    printf("2.4s slow=%d fast=%d flat=%d\n",slow,fast,flat);
    assert(slow==5 && fast==10 && flat==1);
    for(int gap=1;gap<=4;gap++) {
        // Short dips occur after 140 ms of voicing, every 240 ms.
        mouth_rhythm_start();
        opens=dips=closes=0;
        for(int i=0;i<240;i++) tick(i%24>=14 && i%24<14+gap ? 1800 : 6000);
        repeat(30,0);
        printf("%dms dips: opens=%d relax=%d closed=%d\n",gap*10,opens,dips,closes);
        assert(closes==1 && (gap==1 ? opens==1 : opens==10));
    }
    mouth_rhythm_start();
    repeat(30,0); repeat(2,5000); repeat(30,0);
    assert(jaw==MR_CLOSED);
    repeat(35,4000); assert(jaw==MR_OPEN);
    repeat(30,0); assert(jaw==MR_CLOSED);
    repeat(35,4000); assert(jaw==MR_OPEN);
    mouth_rhythm_cancel();
    repeat(40,5000); assert(jaw==MR_CLOSED);
    mouth_rhythm_start();
    repeat(30,4000);
    mouth_rhythm_finish();
    repeat(25,4000); assert(jaw==MR_CLOSED);
    mr_track_t q={0};
    for (int i=0;i<MR_EVENT_CAPACITY;i++) assert(mr_track_push(&q,i,MR_OPEN));
    assert(!mr_track_push(&q,99,MR_OPEN) && q.urgent_close && !q.count);
    mr_track_poll(&q,100); assert(q.pose==MR_CLOSED);
    puts("pause/resume/short burst/cancel/finish/overflow PASS");
}
