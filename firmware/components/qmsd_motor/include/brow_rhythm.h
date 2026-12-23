#ifndef BROW_RHYTHM_H
#define BROW_RHYTHM_H

#include <stdint.h>
#include <stdbool.h>

/* Channel 5 only. The input is one 10 ms window of mean square power.
 * A cue is not a servo command: choose one whole trajectory at dispatch. */
#define BR_VARIANTS 1
enum {
    BR_RECENT = 10, BR_REFERENCE = 20, BR_HISTORY = BR_RECENT + BR_REFERENCE,
    BR_VOICE_RMS = 1500, BR_QUIET_RMS = 800,
    BR_WARMUP = 40, BR_PAUSE = 12, BR_PEAK_WAIT = 4,
    BR_LATE_US = 100000, BR_QUEUE_SIZE = 8, BR_REST = 1500
};
typedef enum {
    BR_NONE, BR_MILD, BR_MEDIUM, BR_STRONG, BR_PAUSE_BLINK, BR_END_BLINK, BR_SOFT
} brow_kind_t;

typedef struct {
    uint32_t power[BR_HISTORY];
    uint8_t cursor, voiced, quiet, peak_wait, soft;
    brow_kind_t raise;
    int64_t accent_ready, soft_ready;
} brow_gate_t;

typedef struct { uint16_t pulse, out_ms, hold_ms, back_ms; } brow_move_t;

/* Keep the amplitude and timing ranges correlated with expression type.
 * Each 3-value column is sampled independently once, never per PWM tick.
 * Space fade choices by one PWM period (50 Hz). Neutral stays fixed. */
static inline brow_move_t brow_pick(brow_kind_t kind, uint32_t bits)
{
    typedef struct { uint16_t pulse[3], out[3], hold[3], back[3]; } profile_t;
    static const profile_t profiles[] = {
        {{1600,1650,1700}, {140,160,180}, {60,90,120},    {190,210,230}},
        {{1710,1750,1790}, {150,170,190}, {100,140,170},  {200,220,240}},
        {{1800,1850,1900}, {160,180,200}, {160,190,220},  {220,240,260}},
        {{700,750,800},    {100,120,140}, {20,30,40},     {160,180,200}},
        {{600,650,700},    {120,140,160}, {30,50,70},     {180,200,220}},
        {{1000,1050,1100}, {140,160,180}, {80,120,160},   {200,220,240}},
        {{850,900,950},    {100,120,140}, {10,20,30},     {160,180,200}}
    };
    if (kind < BR_MILD || kind > BR_SOFT) return (brow_move_t){0};
    unsigned row = (unsigned)kind - 1;
    if (kind == BR_SOFT) {
        unsigned choice = bits >> 28;
        if (choice >= 6) return (brow_move_t){0};  /* usually do nothing */
        if (choice >= 4) ++row;                   /* rare shallow blink */
    }
    const profile_t *p = &profiles[row];
    return (brow_move_t){p->pulse[bits % 3], p->out[(bits / 3) % 3],
                         p->hold[(bits / 9) % 3], p->back[(bits / 27) % 3]};
}

typedef struct {
    int64_t free_us, next_raise, next_blink, next_soft;
} brow_guard_t;

static inline bool brow_is_blink(brow_kind_t k)
{
    return k == BR_PAUSE_BLINK || k == BR_END_BLINK;
}

static inline bool brow_allowed(const brow_guard_t *g, brow_kind_t k, int64_t now)
{
    if (!k || now < g->free_us) return false;
    if (brow_is_blink(k)) return now >= g->next_blink;
    return now >= (k == BR_SOFT ? g->next_soft : g->next_raise);
}

static inline void brow_commit(brow_guard_t *g, brow_kind_t k, int64_t now, brow_move_t mv)
{
    /* Include the ServoCtrl step boundary and a short rest. Do not let a
     * raise take the next pause's blink slot, even across audio segments. */
    g->free_us = now + (mv.out_ms + mv.hold_ms + mv.back_ms + 40) * 1000LL;
    int64_t quiet_until = now + (k == BR_SOFT ? 5000000 : 1800000);
    if (g->next_soft < quiet_until) g->next_soft = quiet_until;
    if (brow_is_blink(k)) {
        g->next_blink = now + 1700000;
        if (g->next_raise < now + 1000000) g->next_raise = now + 1000000;
    } else if (k != BR_SOFT) {
        g->next_raise = now + 3800000;
    } else if (mv.pulse < 1000) {
        g->next_blink = now + 1050000;
    }
}

/* Compare 100 ms against the previous 200 ms. A weak phrase needs
 * sustained audible energy, not an unvoiced valley between syllables. */
static inline brow_kind_t brow_level(const brow_gate_t *g)
{
    uint64_t recent = 0, reference = 0;
    unsigned strong = 0, elevated = 0, audible = 0;
    for (unsigned i = 0; i < BR_HISTORY; ++i) {
        uint32_t p = g->power[(g->cursor + i) % BR_HISTORY];
        if (i < BR_REFERENCE) {
            reference += p;
        } else {
            recent += p;
            if (p >= BR_VOICE_RMS * BR_VOICE_RMS) ++strong;
            if (p > BR_QUIET_RMS * BR_QUIET_RMS) ++audible;
            if ((uint64_t)p * BR_REFERENCE * 100 >= reference * 144) ++elevated;
        }
    }
    if (reference < BR_REFERENCE * BR_VOICE_RMS * BR_VOICE_RMS) return BR_NONE;
    uint64_t lhs = recent * BR_REFERENCE * 100;
    uint64_t rhs = reference * BR_RECENT;
    if (audible >= 9 && lhs >= 9 * rhs && lhs <= 42 * rhs) return BR_SOFT;
    if (strong < 7 || elevated < 4) return BR_NONE;
    if (lhs >= 400 * rhs) return BR_STRONG;
    if (lhs >= 289 * rhs) return BR_MEDIUM;
    if (lhs >= 196 * rhs) return BR_MILD;
    return BR_NONE;
}

static inline brow_kind_t brow_window(brow_gate_t *g, uint32_t power, int64_t due_us)
{
    g->power[g->cursor] = power;
    g->cursor = (g->cursor + 1) % BR_HISTORY;
    if (power >= BR_VOICE_RMS * BR_VOICE_RMS && g->voiced < BR_WARMUP)
        ++g->voiced;
    if (power <= BR_QUIET_RMS * BR_QUIET_RMS) {
        g->peak_wait = g->soft = 0;
        g->raise = BR_NONE;
        if (g->quiet >= BR_PAUSE || ++g->quiet < BR_PAUSE) return BR_NONE;
        bool spoken = g->voiced >= BR_WARMUP;
        g->voiced = 0; /* sustained silence and FINISH cannot repeat this blink */
        return spoken ? BR_PAUSE_BLINK : BR_NONE;
    }
    g->quiet = 0;
    if (g->voiced < BR_WARMUP) return BR_NONE;
    brow_kind_t level = brow_level(g);
    if (level == BR_SOFT) {
        if (due_us >= g->soft_ready && !g->raise && ++g->soft >= 5) {
            g->soft = 0;
            g->soft_ready = due_us + 3000000;
            return BR_SOFT;
        }
        level = BR_NONE;
    } else {
        g->soft = 0;
    }
    if (due_us < g->accent_ready) return BR_NONE;
    if (level > g->raise) g->raise = level;
    if (!g->raise || g->peak_wait++ < BR_PEAK_WAIT) return BR_NONE;
    brow_kind_t peak = g->raise;
    g->raise = BR_NONE;
    g->peak_wait = 0;
    g->accent_ready = due_us + 800000; /* collapse adjacent peaks only */
    return peak;
}

brow_kind_t brow_take(int64_t now_us);
bool brow_owns_tail(int64_t now_us);
#endif
