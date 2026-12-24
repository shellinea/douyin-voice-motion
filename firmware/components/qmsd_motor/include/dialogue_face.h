#pragma once
#include "dialogue_smile.h"
#include "mouth_rhythm.h"

typedef enum { FACE_NONE, FACE_ORIENT, FACE_UP, FACE_DOWN, FACE_THINK, FACE_RETURN, FACE_PAUSE, FACE_RESUME, FACE_ASIDE, FACE_SOFT, FACE_LOOK_UP, FACE_FAST, FACE_COMBO, FACE_LIFT } face_cue_t;
static inline face_cue_t face_cue(const gaze_t *g, bool located, bool moved)
{
    if (located) return FACE_ORIENT;
    if (!moved || !g->offset) return FACE_NONE;
    if (g->thinking) return FACE_THINK;
    if (g->aside) return FACE_ASIDE;
    // Quiet horizontal glances need no extra reaction.
    if (g->pattern == 0) return FACE_NONE;
    return g->pattern == 1 ? FACE_DOWN : FACE_UP;
}

typedef struct {
    smile_input_t smile;
    uint32_t now;
    face_cue_t cue;
    bool expression, protected_eyes, blink_ready;
    sound_event_t event;
    uint32_t generation;
} face_input_t;

typedef struct {
    gaze_phase_t phase;
    uint32_t cue_at, last_blink, blink_gap, last_voice, seed;
    face_cue_t cue;
    uint16_t brow, close_ms, hold_ms, open_ms;
    bool voiced, stopped, second_blink, had_double, had_blink;
    uint32_t last_double, generation;
} face_state_t;

typedef struct { uint16_t brow, ms; } face_move_t;

enum { BLINK_MIN_MS = 2600, SPEECH_BLINK_MS = 5700 };

static inline uint16_t face_blink_gap(face_state_t *f)
{
    f->seed = f->seed * 1664525u + 1013904223u;
    return 3400 + (f->seed >> 8) % 2401;
}

// Called only by ServoCtrl. The eyes lead. Brow follows after a short lag,
// a blink owns the shared lid/brow axis.
static inline face_move_t face_tick(face_state_t *f, face_input_t in, bool voiced,
                                    bool explicit_brow)
{
    uint32_t now = in.now;
    gaze_phase_t phase = in.smile.phase;
    face_move_t out = {0};
    if (phase == GAZE_IDLE) f->stopped = false;
    if (in.generation != f->generation) {
        f->generation = in.generation;
        f->hold_ms = f->close_ms = 0;
        f->voiced = false;
        f->cue = FACE_NONE;
        f->second_blink = false;
    }
    if (phase != f->phase || explicit_brow || in.protected_eyes ||
        !in.smile.allowed || f->stopped || voiced) f->second_blink = false;
    if (!in.smile.allowed || f->stopped) {
        // Never strand the lid closed if an unrelated expression takes over.
        if (f->brow == 700 && !explicit_brow && !f->stopped && in.expression) {
            out.brow = f->brow = 1500;
            out.ms = 170;
        }
        f->cue = FACE_NONE;
        f->voiced = false;
        return out;
    }
    if (phase != f->phase) {
        f->hold_ms = f->close_ms = 0;
        if (f->phase == GAZE_IDLE) {
            f->last_blink = now;
            f->blink_gap = phase == GAZE_SPEAK ? SPEECH_BLINK_MS : face_blink_gap(f);
        }
        f->phase = phase;
        f->voiced = false;
        f->cue = phase == GAZE_SPEAK ? FACE_RETURN : FACE_NONE;
        f->cue_at = now;
    }
    if (in.cue != FACE_NONE && phase != GAZE_IDLE) {
        f->cue = in.cue;
        f->cue_at = now;
    }
    uint32_t age = now - f->cue_at;
    uint16_t brow = 1500, ms = 240;
    if (phase != GAZE_IDLE) {
        if (phase == GAZE_SPEAK && voiced) {
            f->voiced = true;
            f->last_voice = now;
        }
        bool pause = f->voiced && now - f->last_voice >= 150;
        uint32_t gap = now - f->last_blink;
        bool blink = gap >= (phase == GAZE_SPEAK ? SPEECH_BLINK_MS : f->blink_gap) ||
                     (gap >= (f->had_blink ? 3600u : BLINK_MIN_MS) && (pause || in.cue == FACE_THINK || in.cue == FACE_ASIDE));
        bool second = f->second_blink && gap >= 390 && gap <= 480;
        if (gap > 480) f->second_blink = false;
        if (in.cue == FACE_COMBO || second) blink = true;
        if ((f->cue == FACE_LIFT || f->cue == FACE_FAST) && age < 540) blink = false;
        if (blink && !explicit_brow) {
            f->had_blink = true;
            f->second_blink = false;
            if (!second && pause && !in.protected_eyes &&
                (!f->had_double || now - f->last_double >= 15000)) {
                f->seed = f->seed * 1664525u + 1013904223u;
                f->second_blink = (f->seed >> 8) % 100 < 6;
                if (f->second_blink) {
                    f->had_double = true;
                    f->last_double = now;
                }
            }
            f->last_blink = now;
            f->blink_gap = phase == GAZE_SPEAK ? SPEECH_BLINK_MS : face_blink_gap(f);
            f->voiced = false;
            // Short doubles, visible turns, unhurried pauses and thoughts.
            bool quick = second || f->second_blink;
            bool slow = !quick && !in.protected_eyes && in.cue != FACE_COMBO &&
                        (pause || in.cue == FACE_THINK || phase == GAZE_WAIT);
            f->close_ms = quick ? 120 : slow ? 230 : 160;
            f->hold_ms = quick ? 60 : slow ? 180 : in.cue == FACE_COMBO ? 130 : 90;
            f->open_ms = quick ? 160 : slow ? 290 : 210;
            gap = 0;
        }
        if (age >= 90 && age < 540) {
            switch (f->cue) {
            case FACE_LIFT: brow = 1810; break;
            case FACE_COMBO:
            case FACE_FAST: brow = 1660; break;
            case FACE_ORIENT: brow = 1680; break;
            case FACE_UP: brow = 1630; break;
            case FACE_DOWN: brow = 1390; break;
            case FACE_LOOK_UP: brow = 1680; break;
            case FACE_THINK: brow = 1720; break;
            case FACE_ASIDE: brow = 1590; break;
            case FACE_SOFT: brow = 1370; break;
            case FACE_RETURN: brow = 1660; break;
            case FACE_PAUSE: brow = 1430; break;
            case FACE_RESUME: brow = 1690; break;
            default: break;
            }
            ms = 180;
        }
        if ((blink && !explicit_brow) ||
            (f->brow == 700 && gap < f->close_ms + f->hold_ms)) {
            brow = 700;
            ms = f->close_ms;
        } else if (f->brow == 700) {
            ms = f->open_ms;
        }
    } else if (!f->brow) return out;

    if (explicit_brow) {
        f->brow = 0;
    } else if (brow != f->brow) {
        out.brow = brow;
        out.ms = ms;
        f->brow = brow;
    }
    if (phase == GAZE_IDLE) f->brow = 0;
    return out;
}
