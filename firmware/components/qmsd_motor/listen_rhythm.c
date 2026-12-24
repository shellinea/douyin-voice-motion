#include "listen_rhythm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "esp_random.h"
static uint32_t clock_ms(void) { return (uint32_t)(esp_timer_get_time()/1000); }
#else
static uint32_t clock_ms(void) { return 0; }
#endif

/* Private features of the existing RMS detector. */
enum {
    LN_VOICE=1, LN_RISE=2, LN_ACCENT=4, LN_STRONG=8,
    LN_FALL=16, LN_SOFT=32, LN_SHORT=64, LN_LONG=128
};

/* One producer (raw2aac); only the mailbox crosses task boundaries.
 * An odd generation denotes active VAD. Never retain the task's PCM pointer. */
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t generation, stamp, cue_stamp;
static listen_kind_t pending;
static bool fresh, pause_taken;

void listen_vad(bool active)
{
    uint32_t now = clock_ms();
    portENTER_CRITICAL(&mux);
    /* VAD end is not itself a pause. Only a confirmed, unused pause
     * may finish a pose already in progress. A new VAD always clears it. */
    bool finish = !active && fresh && pending == LN_PAUSE &&
                  !pause_taken && now-cue_stamp <= 120;
    generation = (generation & ~1u) + 2u + active;
    pending = finish ? LN_PAUSE : LN_NONE;
    fresh = pause_taken = false;
    portEXIT_CRITICAL(&mux);
}

uint32_t listen_session(void)
{
    portENTER_CRITICAL(&mux);
    uint32_t s = generation;
    portEXIT_CRITICAL(&mux);
    return s;
}

bool listen_active(void)
{
    uint32_t now = clock_ms();
    portENTER_CRITICAL(&mux);
    bool ok = fresh && (uint32_t)(now-stamp) < 350;
    portEXIT_CRITICAL(&mux);
    return ok;
}

typedef struct {
    uint64_t sum;
    uint32_t id, power[30];
    uint16_t samples, voiced, quiet, age;
    uint8_t low, cursor, runs[6];
    bool half, greeted;
    uint8_t decay;
    /* Presentation state, independent of the feature counters above. */
    uint8_t onset, high_left;
    bool paused;
} detector_t;
static detector_t det;

static bool edge(uint8_t *run, bool match, unsigned need)
{
    if (!match) { *run=0; return false; }
    return *run < need && ++*run == need;
}

/* 10 ms mean-square. Compare squared amplitudes, no float or sqrt. */
static unsigned window(detector_t *d, uint32_t power)
{
    d->power[d->cursor] = power;
    d->cursor = (d->cursor+1)%30;
    if (d->age<30) ++d->age;
    if (power>=1500u*1500 && d->voiced<40) ++d->voiced;
    if (power<=800u*800) {
        if (d->quiet<31) ++d->quiet;
    } else d->quiet=0;
    unsigned flags=0;
    if (d->voiced>=30 && d->quiet==12) flags |= LN_SHORT;
    if (d->quiet==30) {
        if (d->voiced>=30) flags |= LN_LONG;
        d->voiced=0;
    }
    uint64_t ref=0, prev=0, cur=0;
    unsigned audible=0;
    for (int i=0;i<30;i++) {
        uint32_t p=d->power[(d->cursor+i)%30];
        if (i<20) ref+=p;
        else {
            if (i<25) prev+=p; else cur+=p;
            audible+=p>800u*800;
        }
    }
    uint64_t recent=prev+cur;
    bool valid=d->age>=30 && ref>=20ULL*1500*1500;
    /* sqrt(a)-sqrt(b)>=3000 iff a-b-9e6 >= 6000*sqrt(b). */
    uint64_t a=cur/5, b=prev/5, diff=a>b?a-b:b-a;
    uint64_t gap=diff>9000000?diff-9000000:0;
    bool fast=d->age>=10 && diff>=9000000 && gap*gap>=36000000ULL*(a>b?b:a);
    if (edge(&d->runs[0],power>=1500u*1500,3) && !d->greeted) {
        flags|=LN_VOICE;
        d->greeted=true;
    }
    if (edge(&d->runs[1],fast && a>b,2)) flags|=LN_RISE;
    if (edge(&d->runs[2],valid && recent*200>=ref*196 && audible>=7,3)) flags|=LN_ACCENT;
    if (edge(&d->runs[3],d->age>=10 && recent>=10ULL*6000*6000 && audible>=7,10)) flags|=LN_STRONG;
    if (d->decay) --d->decay;
    if (edge(&d->runs[4],fast && a<b,2)) d->decay=20;
    /* A recent drop increases the chance of a short-pause blink. */
    if (d->decay && (flags&LN_SHORT)) flags|=LN_FALL;
    if (edge(&d->runs[5],valid && audible>=9 && recent*200>=ref*9 && recent*200<=ref*42,5))
        flags|=LN_SOFT;
    return flags;
}

/* Collapse the existing 10 ms features into one current pose. No event FIFO.
 * Form the first normal pose only after the strong detector has had its
 * 100 ms analysis window + 9 confirmations, not at the 30 ms voice edge. */
static listen_kind_t classify(detector_t *d, unsigned flags)
{
    if (flags & (LN_SHORT | LN_LONG)) d->paused = true;
    if (d->quiet >= 12) {
        d->onset = d->high_left = 0;
    }
    if (d->runs[0] >= 3) d->paused = false;  /* confirmed speech re-arms pause */
    if (d->paused) return d->quiet ? LN_PAUSE : LN_NONE;
    if (!d->onset && d->runs[0] < 3) return LN_NONE;
    if (d->onset < 17) ++d->onset;

    /* Edge flags last one window. Keep a sustained accent/strong signal
     * high, with 150 ms release to bridge brief inter-syllable dips. */
    if (d->runs[2] >= 3 || d->runs[3] >= 10) d->high_left = 16;
    else if (d->high_left) --d->high_left;
    if (d->quiet) return LN_NONE;  /* don't start a long pose inside a gap */
    if (d->high_left) return LN_HIGH;
    return d->onset >= 17 ? LN_NORMAL : LN_NONE;
}

void listen_feed(uint32_t id, const uint8_t *pcm, size_t bytes)
{
    if (!(id&1) || !bytes || id!=listen_session()) return;
    if (det.id!=id) det=(detector_t){.id=id};
    listen_kind_t kind = LN_NONE;
    bool complete = false;
    while (bytes--) {
        uint8_t byte=*pcm++;
        if (!det.half) { det.low=byte; det.half=true; continue; }
        det.half=false;
        int32_t sample=(int16_t)(det.low | ((uint16_t)byte<<8));
        det.sum+=(uint32_t)(sample*sample);
        if (++det.samples==160) {
            unsigned flags = window(&det,(uint32_t)(det.sum/160));
            kind = classify(&det, flags);
            complete = true;
            det.samples=0;
            det.sum=0;
        }
    }
    uint32_t now=clock_ms();
    portENTER_CRITICAL(&mux);
    if (generation==id) {
        if (complete) {
            if (!det.paused) pause_taken = false;
            pending = kind;
            cue_stamp = now;
        }
        fresh=true;
        stamp=now;
    }
    portEXIT_CRITICAL(&mux);
}

/* 倾听时 5 号舵机的时间档位（毫秒），依次为快/中/慢或短/中/长。 */
static const uint16_t normal_ms[] = {100, 200, 350};
static const uint16_t high_ms[] = {100, 180, 300};
static const uint16_t hold_ms[] = {500, 1000, 2000};

/* 停顿时整组只选一次速度，闭眼和睁眼同档，避免混成中速。
 * 每眨两步，含约 2 × 10 ms 调度时间，快眨约 440 ms，很慢眨约 1500 ms。 */
static const struct {
    uint16_t close, closed_hold, open;
    uint8_t open_hold;
} blink_ms[] = {
    /* 闭眼、闭眼保持、睁眼、睁眼保持（毫秒） */
    {120,  60, 140, 100},  /* 快眨 */
    {500, 200, 600, 180},  /* 很慢眨 */
};

listen_move_t listen_take(bool completed_hold, uint32_t bits)
{
    uint32_t time = clock_ms();
    portENTER_CRITICAL(&mux);
    /* Allow at most one remaining 2 s hold plus its approach. Only
     * ServoCtrl at the hold boundary can use the final pause. */
    bool tail = completed_hold && !(generation & 1u) &&
                pending == LN_PAUSE && time-cue_stamp <= 2200;
    listen_kind_t kind = (tail || (fresh && time-cue_stamp <= 120)) ? pending : LN_NONE;
    pending = LN_NONE;
    if (kind == LN_PAUSE) {
        if (pause_taken) kind = LN_NONE;
        pause_taken = true;
    }
    portEXIT_CRITICAL(&mux);
    if (kind == LN_NONE) return (listen_move_t){0};
#ifdef ESP_PLATFORM
    bits = esp_random();
#endif
    /* 最低位选单眨/双眨。其余先取三档幅度，再独立选快慢或普通表情时长。 */
    unsigned digits = bits >> 1;
    unsigned index = digits % 3;
    if (kind == LN_PAUSE) {
        unsigned speed = (digits / 3) % 2;
        return (listen_move_t){
            .kind=kind, .pulse=600+25*index, .blinks=1+(bits & 1u),
            .out=blink_ms[speed].close, .hold=blink_ms[speed].closed_hold,
            .back=blink_ms[speed].open, .open_hold=blink_ms[speed].open_hold
        };
    }
    unsigned out = digits / 3 % 3;
    unsigned hold = digits / 9 % 3;
    bool high = kind == LN_HIGH;
    return (listen_move_t){
        .kind=kind, .pulse=(high ? 1900 : 900)+50*index,
        .out=high ? high_ms[out] : normal_ms[out], .hold=hold_ms[hold], .back=180
    };
}
