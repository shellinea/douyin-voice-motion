#include <assert.h>
#include <stdio.h>
#include "mouth_rhythm.h"

static long long now;
static bool jaw;
static int opens;
static void tick(int level) {
    int16_t pcm[320];
    for (int i=0;i<320;i++) pcm[i]=(i&1)?level:-level;
    const uint8_t *b=(const uint8_t *)pcm;
    mouth_rhythm_feed(b, 101, now);
    mouth_rhythm_feed(b+101, sizeof pcm-101, now);
    now+=20000;
    uint32_t rev;
    bool next, urgent;
    mouth_rhythm_target(now,&rev,&next,&urgent);
    if(next && !jaw) opens++;
    jaw=next;
}
static int run(int period) {
    mouth_rhythm_start();
    opens=0;
    for(int i=0;i<120;i++) tick(i%period < period/2 ? 6000 : 1800);
    for(int i=0;i<12;i++) tick(0);
    assert(!jaw);
    mouth_rhythm_finish();
    return opens;
}
int main(void) {
    int slow=run(24), fast=run(12), flat=run(300);
    printf("2.4s slow=%d fast=%d flat=%d\n",slow,fast,flat);
    assert(slow==5 && fast==10 && flat==1);
    mouth_rhythm_start();
    for(int i=0;i<12;i++) tick(4000);
    assert(jaw);
    for(int i=0;i<12;i++) tick(0);
    assert(!jaw);
    for(int i=0;i<12;i++) tick(4000);
    assert(jaw);
    mouth_rhythm_cancel();
    for(int i=0;i<20;i++) {tick(5000);assert(!jaw);}
    puts("pause/resume/cancel PASS");
}
