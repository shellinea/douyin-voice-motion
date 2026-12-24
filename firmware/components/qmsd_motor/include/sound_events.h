#pragma once
#include "mouth_rhythm.h"

// Mean square per 10 ms. Keep the short, local and long sums in 64 bits.
typedef struct {
    uint32_t power[100];
    uint64_t short_sum, local_sum, long_sum;
    uint8_t pos, fill, quiet, warmup, since_peak, above;
    bool armed, prior_peak;
} sound_detector_t;

static inline sound_event_t sound_window(sound_detector_t *d, uint32_t power)
{
    unsigned i = d->pos;
    d->short_sum -= d->power[(i + 97) % 100];
    d->local_sum -= d->power[(i + 80) % 100];
    d->long_sum -= d->power[i];
    d->power[i] = power;
    d->short_sum += power;
    d->local_sum += power;
    d->long_sum += power;
    d->pos = (i+1) % 100;
    if (d->fill < 100) ++d->fill;
    if (d->since_peak < 255) ++d->since_peak;
    if (power < 413u*413u) {
        d->above = 0;
        if (d->quiet < 8) ++d->quiet;
        if (d->quiet == 8) {
            d->warmup = d->above = 0;
            d->armed = d->prior_peak = false;
        }
        return SOUND_NONE;
    }
    d->quiet = 0;
    if (d->warmup < 20) { ++d->warmup; return SOUND_NONE; }
    uint64_t recent = d->short_sum / 3;
    uint64_t local = d->local_sum / 20;
    uint64_t baseline = d->long_sum / d->fill;
    if (recent * 10 < local * 15) d->armed = true;
    // Require two consecutive strong windows, not a single sample spike.
    if (power < 823u*823u || 2ULL * power < 3 * local || recent * 10 < local * 22 || recent < baseline * 2) {
        d->above = 0;
        return SOUND_NONE;
    }
    if (!d->armed || (d->prior_peak && d->since_peak < 24)) return SOUND_NONE;
    if (++d->above < 2) return SOUND_NONE;
    bool cluster = d->prior_peak && d->since_peak <= 110;
    d->armed = false;
    d->prior_peak = true;
    d->above = d->since_peak = 0;
    return cluster ? SOUND_CLUSTER : recent * 10 >= local * 35 ? SOUND_STRONG : SOUND_RISE;
}
