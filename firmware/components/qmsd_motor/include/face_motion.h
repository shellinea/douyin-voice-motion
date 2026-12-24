#pragma once
#include "reply_tag.h"
#include "reference_tracks.h"

static inline uint16_t tag_speed(unsigned variant, unsigned r)
{
    switch (variant) {
    case 2: return r < 25 ? 200 : r < 50 ? 400 : r < 75 ? 700 : 1000;
    case 6: return r < 50 ? 200 : r < 80 ? 400 : 600;
    case 7: return r < 50 ? 1500 : 1000;
    case 13: return r < 33 ? 200 : r < 66 ? 300 : 400;
    case 14: return r < 50 ? 200 : 300;
    case 16: case 17: return r < 33 ? 200 : r < 66 ? 400 : 600;
    default: return r < 33 ? 400 : r < 66 ? 700 : 1000;
    }
}

// Let the defining movement finish before the dwell clock starts.
// Repeating motions continue at the reference tempo during the dwell.
static inline unsigned tag_entry_ms(unsigned v, unsigned speed)
{
    switch (v) {
    case 8: return 1500;                     // sleepy eyelids
    case 9: case 10: return 2300;            // disdain: four lid steps
    case 11: return 500;
    case 12: return 180;
    case 14: return 7 * speed;              // three blinks then open
    case 15: return 1600;                   // second jaw step
    default: return speed;
    }
}

// Offset only active features. Natural uses the original targets verbatim.
// Each row is jaw, corner, horizontal, vertical and eyelid in microseconds.
static inline uint16_t tag_amplitude(unsigned variant, unsigned strength,
                                     unsigned channel, uint16_t pulse)
{
    static const uint8_t delta[][5] = {
        {50,50,0,0,50}, {100,50,0,0,50},  // Happy
        {80,0,0,0,60}, {80,50,0,0,60},    // Surprised
        {30,0,50,40,50}, {30,40,0,0,50},  // Angry
        {40,0,0,50,50},                   // Aggrieved
        {80,50,0,0,50}, {80,0,0,0,50},    // Sleepy
        {40,0,50,40,50}, {40,40,50,40,50},// Disdain
        {30,40,0,0,50}, {0,40,0,0,50}, {70,0,0,0,50}, // Cute
        {0,0,50,40,50}, {80,40,0,0,50},   // Quirky
        {30,40,0,0,50}, {30,40,0,40,50}   // Confident
    };
    static const int low[] = {500,800,700,1000,500};
    static const int high[] = {2100,1750,2100,2000,2000};
    static const int rest[] = {1100,1100,1500,1500,1500};
    if (strength == 1 || variant >= 18 || pulse == rest[channel]) return pulse;
    int direction = pulse > rest[channel] ? 1 : -1;
    // Smirk opens from the closed jaw, even though it is below reset.
    if (variant == 0 && channel == 0) direction = 1;
    int adjusted = pulse + ((int)strength - 1) * direction * delta[variant][channel];
    return adjusted < low[channel] ? low[channel] :
           adjusted > high[channel] ? high[channel] : adjusted;
}

// Separate digits of the same draw select phase, amplitude, variant, speed and dwell.
static inline tag_plan_t motion_pick(const char *name, bool standalone, uint32_t draw)
{
    for (unsigned i=0; name && i<sizeof(tag_profiles)/sizeof(*tag_profiles); ++i) {
        const tag_profile_t *p = &tag_profiles[i];
        if (strcasecmp(name,p->name)) continue;
        unsigned r = draw / 9 % 100;
        unsigned v = p->first;
        if (p->count == 2) v += r >= 50;
        if (p->count == 3) v += r < 33 ? 0 : r < 66 ? 1 : 2;
        uint16_t speed = tag_speed(v, draw / 900 % 100);
        unsigned hold = p->hold_ms[draw / 90000 % 3];
        unsigned strength = v < 18 ? draw / 3 % 3 : 1;
        unsigned duration = v < 18 ? tag_entry_ms(v, speed) + hold :
                            v == 18 ? 4250 : 5500;
        unsigned reset = speed;
        if (v == 8) reset = 200;
        if (v == 9 || v == 10 || v >= 18) reset = 400;
        if (v == 11 || v == 12) reset = 180;
        if (v == 15) reset = 300;
        return (tag_plan_t){.variant=v, .speed=speed, .duration=duration, .reset=reset,
            .strength=strength, .hold=hold,
            .timing=standalone ? TAG_BEFORE : draw % 3, .pending=true};
    }
    return (tag_plan_t){0};
}

// Sample by wall time so a protected gaze or an interruption never queues
// stale steps. Unspecified channels return to neutral instead of inheriting
// an unrelated pose from the previous response.
static inline tag_step_t tag_sample(const tag_plan_t *plan, unsigned channel, uint32_t now)
{
    static const uint16_t neutral[] = {1100,1100,1500,1500,1500};
    uint32_t age = now - plan->start;
    const tag_step_t *step = reference_variants[plan->variant].channel[channel];
    // 同步说话全程由 PCM 控制嘴部，不采样任何表情嘴部轨迹。
    if (!channel && plan->timing == TAG_WITH)
        return (tag_step_t){0};
    if (!step) return (tag_step_t){neutral[channel],180,0};
    // Keep the two-step blink and jaw loops moving throughout long draws.
    if (plan->variant == 12 && (channel == 1 || channel == 4)) age %= 360;
    if (plan->variant == 6 && channel == 0) age %= 2 * plan->speed;
    while (step[1].pulse) {
        // A held peak followed by a return uses the selected dwell instead
        // of the old fixed hold. Preserve the two staged eye-only actions.
        if (plan->variant < 18 && step->hold && step->pulse != neutral[channel]) break;
        unsigned span = (step->move ? step->move : plan->speed) + step->hold;
        if (age < span) break;
        age -= span;
        ++step;
    }
    tag_step_t out = *step;
    out.pulse = tag_amplitude(plan->variant, plan->strength, channel, out.pulse);
    if (!out.move) out.move = plan->speed;
    return out;
}
