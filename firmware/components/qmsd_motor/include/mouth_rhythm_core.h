#ifndef MOUTH_RHYTHM_CORE_H
#define MOUTH_RHYTHM_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { MR_WINDOW_SAMPLES = 320, MR_OPEN_WINDOWS = 2, MR_CLOSE_WINDOWS = 3,
       MR_EVENT_CAPACITY = 32 };

/* Approx. -32 / -38 dBFS RMS at signed 16-bit full scale. Compare squared
 * magnitudes to avoid sqrt/log, and preserve partial samples across chunks. */
#define MR_OPEN_RMS 823u
#define MR_CLOSE_RMS 413u

typedef struct {
    uint64_t energy, peak, floor_energy;
    bool valley;
    uint16_t samples;
    uint8_t low_byte, consecutive;
    bool half_sample, open;
} mr_gate_t;

static inline bool mr_gate_push(mr_gate_t *g, uint8_t byte, bool *open)
{
    if (!g->half_sample) {
        g->low_byte = byte;
        g->half_sample = true;
        return false;
    }
    g->half_sample = false;
    int32_t s = g->low_byte | ((uint16_t)byte << 8);
    if (s >= 32768) s -= 65536;
    g->energy += (uint32_t)(s * s);
    if (++g->samples != MR_WINDOW_SAMPLES) return false;

    /* Power ratios, not amplitude. Decay the peak to follow quieter speech.
     * Require a rebound after a voiced dip: flat vowels must not oscillate. */
    const uint64_t e = g->energy;
    const uint64_t quiet = (uint64_t)MR_CLOSE_RMS * MR_CLOSE_RMS * MR_WINDOW_SAMPLES;
    if (g->open) {
        g->peak -= g->peak / 32;
        if (e > g->peak) g->peak = e;
    } else if (g->valley && e < g->floor_energy) {
        g->floor_energy = e;
    }
    const bool rebound = !g->valley || e >= 2 * g->floor_energy;
    const bool hit = g->open
        ? (e <= quiet || 4 * e <= g->peak)
        : rebound && g->energy >= (uint64_t)MR_OPEN_RMS * MR_OPEN_RMS * MR_WINDOW_SAMPLES;
    g->consecutive = hit ? g->consecutive + 1 : 0;
    g->energy = 0;
    g->samples = 0;
    if (g->consecutive < (g->open ? MR_CLOSE_WINDOWS : MR_OPEN_WINDOWS))
        return false;
    g->consecutive = 0;
    g->open = !g->open;
    g->valley = !g->open && e > quiet;
    g->floor_energy = e;
    g->peak = g->open ? e : 0;
    *open = g->open;
    return true;
}

typedef struct {
    int64_t due_us;
    bool open;
} mr_event_t;

typedef struct {
    mr_event_t events[MR_EVENT_CAPACITY];
    uint8_t head, count;
    uint32_t revision;
    bool open, urgent_close;
} mr_track_t;

static inline void mr_track_cancel(mr_track_t *q)
{
    q->head = q->count = 0;
    q->open = false;
    q->urgent_close = true;
    ++q->revision;
}

static inline bool mr_track_push(mr_track_t *q, int64_t due_us, bool open)
{
    if (q->count == MR_EVENT_CAPACITY) {
        mr_track_cancel(q);
        return false;
    }
    q->events[(q->head + q->count) % MR_EVENT_CAPACITY] =
        (mr_event_t){due_us, open};
    ++q->count;
    return true;
}

static inline void mr_track_poll(mr_track_t *q, int64_t now_us)
{
    /* Discard stale intermediate motion, not the latest due target. */
    bool desired = q->open;
    while (q->count && q->events[q->head].due_us <= now_us) {
        desired = q->events[q->head].open;
        q->head = (q->head + 1) % MR_EVENT_CAPACITY;
        --q->count;
    }
    if (q->open != desired) {
        q->open = desired;
        q->urgent_close = false;
        ++q->revision;
    }
}

#endif
