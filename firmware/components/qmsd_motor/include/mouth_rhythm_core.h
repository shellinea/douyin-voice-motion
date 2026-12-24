#ifndef MOUTH_RHYTHM_CORE_H
#define MOUTH_RHYTHM_CORE_H

#include "mouth_rhythm.h"

/* 16 kHz S16LE. A window is 10 ms. Ratios refer to power, not RMS.
 * Quiet pauses and relative dips serve different purposes. */
enum { MR_WINDOW_SAMPLES = 160, MR_ATTACK = 3, MR_PAUSE = 8,
       MR_DIP = 2, MR_RISE = 2, MR_LONG_OPEN = 32, MR_EVENT_CAPACITY = 64,
       MR_MIN_OPEN_MS = 110, MR_MIN_RELAX_MS = 100 };
#define MR_OPEN_RMS 823u
#define MR_CLOSE_RMS 413u

typedef struct {
    uint64_t energy, peak, floor_energy;
    uint32_t window_power;
    uint16_t samples;
    uint8_t low_byte, quiet, consecutive, age;
    bool half_sample;
    mr_pose_t pose;
} mr_gate_t;

static inline bool mr_window(mr_gate_t *g, uint64_t e, mr_pose_t *next)
{
    const uint64_t quiet = (uint64_t)MR_CLOSE_RMS * MR_CLOSE_RMS * MR_WINDOW_SAMPLES;
    const uint64_t voiced = (uint64_t)MR_OPEN_RMS * MR_OPEN_RMS * MR_WINDOW_SAMPLES;
    if (g->age < 255) ++g->age;
    g->quiet = e > quiet ? 0 : (g->quiet < MR_PAUSE ? g->quiet + 1 : MR_PAUSE);
    if (g->pose != MR_CLOSED && g->quiet >= MR_PAUSE) {
        *next = MR_CLOSED;
    } else if (g->pose == MR_OPEN) {
        // A slowly decaying reference follows volume changes. A sustained
        // vowel never causes a timer-driven closure, even after 320 ms.
        g->peak -= g->peak / 48;
        if (e > g->peak) g->peak = e;
        const unsigned ratio = g->age >= MR_LONG_OPEN ? 60 : 45;
        if (100 * e <= ratio * g->peak) {
            if (g->consecutive < MR_DIP) ++g->consecutive;
        } else g->consecutive = 0;
        if (g->consecutive < MR_DIP || g->age * 10 < MR_MIN_OPEN_MS) return false;
        *next = MR_RELAX;
    } else {
        if (e < g->floor_energy) g->floor_energy = e;
        const bool rising = g->pose == MR_CLOSED || 2 * e >= 3 * g->floor_energy;
        const int required = g->pose == MR_CLOSED ? MR_ATTACK : MR_RISE;
        if (e >= voiced && rising) {
            if (g->consecutive < required) ++g->consecutive;
        } else g->consecutive = 0;
        if (g->consecutive < required ||
            (g->pose == MR_RELAX && g->age * 10 < MR_MIN_RELAX_MS)) return false;
        *next = MR_OPEN;
    }
    g->age = g->consecutive = 0;
    g->peak = g->floor_energy = e;
    g->pose = *next;
    return true;
}

static inline bool mr_gate_push(mr_gate_t *g, uint8_t byte, mr_pose_t *next)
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
    const uint64_t e = g->energy;
    g->window_power = (uint32_t)(e / MR_WINDOW_SAMPLES);
    g->energy = 0;
    g->samples = 0;
    return mr_window(g, e, next);
}

typedef struct {
    int64_t due_us;
    mr_pose_t pose;
} mr_event_t;

typedef struct {
    mr_event_t events[MR_EVENT_CAPACITY];
    uint8_t head, count;
    uint32_t revision;
    mr_pose_t pose;
    bool urgent_close;
} mr_track_t;

static inline void mr_track_cancel(mr_track_t *q)
{
    q->head = q->count = 0;
    q->pose = MR_CLOSED;
    q->urgent_close = true;
    ++q->revision;
}

static inline bool mr_track_push(mr_track_t *q, int64_t due_us, mr_pose_t pose)
{
    if (q->count == MR_EVENT_CAPACITY) {
        mr_track_cancel(q);
        return false;
    }
    q->events[(q->head + q->count) % MR_EVENT_CAPACITY] =
        (mr_event_t){due_us, pose};
    ++q->count;
    return true;
}

static inline void mr_track_poll(mr_track_t *q, int64_t now_us)
{
    /* Discard stale intermediate motion, not the latest due target. */
    mr_pose_t desired = q->pose;
    while (q->count && q->events[q->head].due_us <= now_us) {
        desired = q->events[q->head].pose;
        q->head = (q->head + 1) % MR_EVENT_CAPACITY;
        --q->count;
    }
    if (q->pose != desired) {
        q->pose = desired;
        q->urgent_close = false;
        ++q->revision;
    }
}

#endif
