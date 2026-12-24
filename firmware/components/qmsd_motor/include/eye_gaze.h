#pragma once
#include "doa_focus.h"

// All times are monotonic milliseconds. Only ServoCtrl issues movements.
typedef enum { GAZE_IDLE, GAZE_LISTEN, GAZE_WAIT, GAZE_SPEAK } gaze_phase_t;
// Clockwise, with positive horizontal pulses pointing to the robot's right.
typedef enum { VIEW_UP, VIEW_NE, VIEW_RIGHT, VIEW_SE, VIEW_DOWN, VIEW_SW,
               VIEW_LEFT, VIEW_NW, VIEW_NONE } view_t;
typedef struct {
    uint32_t started, cooldown;
    uint32_t last_combo, last_lift, roll;
    bool had_combo, had_lift;
    uint8_t cursor, thought, last, previous;
} view_history_t;

typedef struct {
    gaze_phase_t phase;
    uint32_t idle_since, since, last_move, interval, seed;
    uint16_t anchor;
    bool armed, aim, offset, thought, protecting, thinking;
    uint32_t located_at;
    uint8_t pattern, follow;
    view_history_t views;
    bool aside, listened_aside;
} gaze_t;
typedef struct { uint16_t x, y, ms; } gaze_move_t;

void gaze_listen(void);
void gaze_request(void);
void gaze_reply_ready(void);
void gaze_audio_start(void);
void gaze_end(void);

static inline void gaze_expire(gaze_t *g, uint32_t now)
{
    if (g->phase == GAZE_IDLE && now - g->idle_since >= 30000)
        g->anchor = 0;
}

static inline void gaze_phase(gaze_t *g, gaze_phase_t phase, uint32_t now)
{
    gaze_expire(g, now);
    if (phase == g->phase) return;
    g->since = now;
    if (phase == GAZE_LISTEN) g->listened_aside = false;
    g->armed = false;
    g->follow = 0;
    if (phase == GAZE_IDLE) {
        g->idle_since = now;
        g->aim = g->offset;
    } else if (phase == GAZE_WAIT) {
        g->thought = false;
        if (g->offset) g->aim = true;
    } else {
        g->aim = true;
    }
    g->phase = phase;
}

static inline uint32_t gaze_random(gaze_t *g)
{
    g->seed = g->seed * 1664525u + 1013904223u;
    return g->seed >> 8;
}

static inline void gaze_settled(gaze_t *g, uint32_t now)
{
    g->aim = g->offset = g->thinking = g->aside = false;
    g->follow = 0;
    g->last_move = now;
    g->interval = (g->phase == GAZE_LISTEN ? 2200 : 2300) + gaze_random(g) % 1101;
}

static inline void gaze_located(gaze_t *g, int angle, uint32_t now)
{
    uint16_t pulse = doa_pulse_us(angle);
    if (!pulse) return;
    g->anchor = pulse;
    g->protecting = true;
    g->located_at = now;
    if (g->phase == GAZE_IDLE) g->idle_since = now;
    gaze_settled(g, now);
    g->interval = 2350 + gaze_random(g) % 591;
}

// Preserve the full turn and steady fixation before any local eye gesture.
static inline bool gaze_protected(gaze_t *g, uint32_t now)
{
    if (now - g->located_at >= DOA_MOVE_MS + DOA_HOLD_MS) g->protecting = false;
    return g->protecting;
}

// Virtual facial landmarks relative to the current speaker, not camera data.
// At either mechanical limit put both eye targets inside the usable arc.
typedef enum { LOOK_LEFT, LOOK_RIGHT, LOOK_MOUTH, LOOK_ACCENT } look_t;

static inline gaze_move_t gaze_landmark(int x, look_t point, bool right)
{
    int sign = (x >= 1900 || (x > 950 && !right)) ? -1 : 1;
    switch (point) {
    case LOOK_LEFT:  return (gaze_move_t){x <= 830 ? x + 30 : x - 130, 1585, 200};
    case LOOK_RIGHT: return (gaze_move_t){x >= 1970 ? x - 30 : x + 130, 1595, 210};
    case LOOK_MOUTH: return (gaze_move_t){x + sign * 45, 1360, 230};
    default:         return (gaze_move_t){x + sign * 80, 1560, 140};
    }
}

static inline bool view_ready(const view_history_t *v, uint32_t now)
{
    return now - v->started >= v->cooldown;
}

static inline int view_side(view_t d)
{
    return d >= VIEW_NE && d <= VIEW_SE ? 1 : d >= VIEW_SW && d <= VIEW_NW ? -1 : 0;
}

static inline gaze_move_t view_target(int anchor, view_t d, bool slow)
{
    static const int16_t dy[] = {245, 200, 0, -165, -210, -165, 0, 200};
    int dx = d == VIEW_LEFT || d == VIEW_RIGHT ? 465 : slow ? 365 : 390;
    int x = anchor + view_side(d) * dx;
    if (x < 700) x = 700;
    if (x > 2100) x = 2100;
    return (gaze_move_t){x, 1500 + dy[d], slow ? 380 : 260};
}

// History survives short utterances, expressions and changes of phase.
// Never choose an outward move with less than 300 us of available travel.
static inline view_t view_begin(view_history_t *v, uint32_t now, int anchor,
                                gaze_phase_t phase, unsigned duration)
{
    static const view_t talk[] = {VIEW_NW, VIEW_RIGHT, VIEW_SE, VIEW_UP,
                                  VIEW_LEFT, VIEW_NE, VIEW_DOWN, VIEW_SW};
    static const view_t think[] = {VIEW_NE, VIEW_NW, VIEW_UP};
    if (!view_ready(v, now)) return VIEW_NONE;
    for (int n = 0; n < 8; ++n) {
        view_t d;
        if (phase == GAZE_WAIT) {
            d = think[v->thought];
            v->thought = (v->thought + 1) % 3;
        } else {
            d = talk[v->cursor++ % 8];
            if (phase == GAZE_LISTEN && d != VIEW_LEFT && d != VIEW_RIGHT) continue;
        }
        if ((view_side(d) > 0 && anchor > 1800) ||
            (view_side(d) < 0 && anchor < 1000)) continue;
        if (v->last == d + 1 || (n < 4 && v->previous == d + 1)) continue;
        v->previous = v->last;
        v->last = d + 1;
        v->started = now;
        v->cooldown = duration + 3000;
        return d;
    }
    return VIEW_NONE;
}

static inline gaze_move_t gaze_tick(gaze_t *g, uint32_t now, bool reserved)
{
    gaze_expire(g, now);
    const gaze_move_t none = {0};
    if (reserved || gaze_protected(g, now) || g->phase == GAZE_SPEAK) return none;
    int x = g->anchor ? g->anchor : 1500;
    bool due = now - g->last_move >= g->interval;
    if (!g->aim && g->offset && due && g->follow) {
        // Move directly between two points before re-establishing contact.
        look_t next = (look_t)(g->follow - 1);
        g->follow = 0;
        g->pattern = next == LOOK_MOUTH ? 1 : 0;
        g->last_move = now;
        g->interval = 890;
        return gaze_landmark(x, next, false);
    }
    if (g->aim || (g->offset && due)) {
        gaze_settled(g, now);
        return (gaze_move_t){x, 1500, 200};
    }
    if (g->offset || g->phase == GAZE_IDLE) return none;
    bool think = g->phase == GAZE_WAIT && !g->thought;
    if (think) {
        if (now - g->since < 350) return none;
        g->thought = true;
    } else if (!due) return none;

    bool long_listen = g->phase == GAZE_LISTEN && !g->listened_aside &&
                       now - g->since >= 6500;
    if (think || long_listen) {
        uint32_t duration = think ? 1580 : 1080;
        view_t d = view_begin(&g->views, now, x, g->phase, duration);
        if (d != VIEW_NONE) {
            g->listened_aside |= long_listen;
            g->thinking = think;
            g->aside = g->offset = true;
            g->last_move = now;
            g->interval = duration;
            return view_target(x, d, think);
        }
        // If a glance just ended, keep the thought local.
        if (think) {
            g->offset = g->thinking = true;
            g->last_move = now;
            g->interval = 850;
            return (gaze_move_t){x, 1620, 300};
        }
    }
    bool right = (gaze_random(g) & 1) != 0;
    g->thinking = think;
    g->offset = true;
    g->last_move = now;
    g->interval = 920 + gaze_random(g) % 241;
    g->pattern = 0;
    if (g->phase == GAZE_LISTEN) {
        g->follow = 1 + ((gaze_random(g) & 1) ? LOOK_MOUTH : (right ? LOOK_LEFT : LOOK_RIGHT));
    }
    return gaze_landmark(x, right ? LOOK_RIGHT : LOOK_LEFT, right);
}
